#include "Network.hpp"
#include <future>
#include <mutex>
#include <thread>
#include <type_traits>

namespace SlicerKlein::App::Lan {
namespace {
using namespace std::chrono_literals;
using Task         = std::function<void()>;
using Cancellation = std::shared_ptr<GCancellable>;

// Always enqueue, even if the context happens to be unowned during startup.
// In particular, never dispatch GTK work inline from a transport callback.
void post(GMainContext* context, Task task)
{
    g_autoptr(GSource) source = g_idle_source_new();
    g_source_set_priority(source, G_PRIORITY_DEFAULT);
    g_source_set_callback(
        source,
        [](gpointer data) -> gboolean {
            (*static_cast<Task*>(data))();
            return G_SOURCE_REMOVE;
        },
        new Task(std::move(task)), [](gpointer data) { delete static_cast<Task*>(data); });
    g_source_attach(source, context);
}

struct Watch
{
    Update update;
    Task   disconnected;
};

// Main-context callbacks only hold weak references to the view they target.
// Destroying the service, closing a dialog or replacing the camera invalidates
// queued updates before any widget or window pointers can be dereferenced.
class Service final : public PrinterService
{
    using Context = std::unique_ptr<GMainContext, decltype(&g_main_context_unref)>;
    Context                                             owner{g_main_context_ref_thread_default(), g_main_context_unref};
    Context                                             worker{g_main_context_new(), g_main_context_unref};
    std::shared_ptr<Watch>                              observer;
    std::shared_ptr<Frame>                              feed;
    Cancellation                                        operation;
    bool                                                timed_out = false;
    std::unique_ptr<GSource, decltype(&g_source_unref)> timer{nullptr, g_source_unref};

    // Everything below is confined to the worker, including session destruction.
    std::unique_ptr<GSource, decltype(&g_source_unref)> ticker{nullptr, g_source_unref};
    Candidates                                          candidates_for;
    std::map<std::string, std::unique_ptr<Session>>     sessions;
    std::optional<Device>                               watched;
    std::weak_ptr<Watch>                                listener;
    std::unique_ptr<Camera>                             video;
    Frame                                               deliver;
    struct LightChange
    {
        bool               on;
        unsigned           readings, refusals;
        Clock::time_point  deadline;
        Completion<Report> done;
        bool               sent = false;
    };
    std::optional<LightChange> light;
    Clock::time_point          next;
    std::optional<unsigned>    pending;
    bool                       quit = false;
    std::thread                thread;

    void run()
    {
        g_autoptr(GMainContextPusher) push = g_main_context_pusher_new(worker.get());
        while (!quit)
            g_main_context_iteration(worker.get(), true);
        clear();
    }

    void clear()
    {
        if (ticker)
            g_source_destroy(ticker.get());
        ticker.reset();
        stop_camera();
        light.reset();
        watched.reset();
        sessions.clear();
    }

    void stop_camera()
    {
        if (video && watched) {
            auto it = sessions.find(watched->address);
            if (it != sessions.end()) {
                try {
                    video->stop(*it->second);
                } catch (...) {}
            }
        }
        video.reset();
        deliver = {};
    }

    void monitor_camera(Session& session)
    {
        if (!video)
            return;
        auto error = session.state().validate(*watched).camera == CameraAvailability::Missing ? std::optional{CameraError::Missing} :
                                                                                                video->poll(session);
        if (error) {
            auto notify = deliver;
            stop_camera();
            notify(*error);
        }
    }

    // A light command has its own lifecycle, independent of printing and
    // decoding. Require a fresh type-3 reading before and after the write.
    void monitor_light(Session& session)
    {
        if (!light)
            return;
        auto& state  = session.state();
        auto  report = state.validate(*watched);
        auto& change = *light;
        if (change.sent && state.light_refusals != change.refusals)
            return finish_light(Problem{Error::Refused});
        if (Clock::now() >= change.deadline)
            return finish_light(Problem{change.sent ? Error::Uncertain : Error::Unavailable});
        if (change.readings == state.light_count || !report.camera_light)
            return;
        if (report.camera_light == change.on)
            return finish_light(report);
        if (!change.sent) {
            change.sent     = true;
            change.readings = state.light_count;
            change.refusals = state.light_refusals;
            change.deadline = Clock::now() + 4s;
            session.command("light", "control", {{"type", 3}, {"status", change.on ? 1 : 0}, {"brightness", change.on ? 100 : 0}});
            session.query("light");
        }
    }

    void finish_light(std::variant<Report, Problem> result)
    {
        auto done = std::move(light->done);
        light.reset();
        post(owner.get(), [weak = listener, done = std::move(done), result = std::move(result)] {
            if (weak.lock())
                done(result);
        });
    }

    void notify_report(const Report& report)
    {
        post(owner.get(), [weak = listener, report] {
            if (auto view = weak.lock())
                view->update(report);
        });
    }

    void tick()
    {
        for (auto it = sessions.begin(); it != sessions.end();) {
            bool  selected = watched && watched->address == it->first;
            auto& session  = *it->second;
            try {
                const auto& state    = session.state();
                auto        readings = state.light_count, peripherals = state.peripheral_count;
                session.poll(0);
                if (selected) {
                    monitor_camera(session);
                    monitor_light(session);
                    bool refreshed = pending && *pending != state.info_count;
                    if (refreshed || readings != state.light_count || peripherals != state.peripheral_count)
                        notify_report(state.validate(*watched));
                    if (refreshed) {
                        pending.reset();
                        next = Clock::now() + 5s;
                    } else if (Clock::now() >= next) {
                        require(!pending);
                        pending = state.info_count;
                        for (auto kind : {"info", "tempature", "multiColorBox", "light", "peripherie"})
                            session.query(kind);
                        next = Clock::now() + 3s;
                    }
                }
                ++it;
            } catch (...) {
                it = sessions.erase(it);
                if (selected)
                    lost();
            }
        }
    }

    void lost()
    {
        light.reset();
        video.reset();
        deliver = {};
        watched.reset();
        post(owner.get(), [weak = listener] {
            if (auto view = weak.lock())
                view->disconnected();
        });
    }

    Reports connect(const std::optional<std::string>& hosts, GCancellable* stop)
    {
        clear();
        auto candidates = candidates_for(hosts, stop);
        check_cancelled(stop);
        std::vector<std::future<std::unique_ptr<Session>>> probes;
        for (auto& host : candidates) {
            check_cancelled(stop);
            probes.push_back(std::async(std::launch::async, [host, stop] { return std::make_unique<Session>(host, stop); }));
        }
        Reports results;
        for (size_t i = 0; i < probes.size(); ++i) {
            Report report;
            report.device.address = candidates[i];
            try {
                auto printer = probes[i].get();
                report       = printer->state().report();
                sessions.emplace(candidates[i], std::move(printer));
            } catch (const Problem& error) {
                if (error.reason == Error::Cloud)
                    report.status = Status::Cloud;
            } catch (...) {}
            check_cancelled(stop);
            if (hosts || report.status != Status::Unavailable)
                results.push_back(std::move(report));
        }
        if (!sessions.empty()) {
            ticker.reset(g_timeout_source_new(150));
            auto source = ticker.get();
            g_source_set_callback(
                source,
                [](gpointer data) -> gboolean {
                    auto& self = *static_cast<Service*>(data);
                    self.tick();
                    return !self.sessions.empty();
                },
                this, nullptr);
            g_source_attach(source, worker.get());
        }
        return results;
    }

    Session& selected(const Device& device)
    {
        auto it = sessions.find(device.address);
        require(it != sessions.end(), Error::Changed);
        it->second->state().validate(device);
        return *it->second;
    }

    template<class T, class Work> void submit(unsigned seconds, Completion<T> done, Work work, bool keep_monitor = false)
    {
        if (operation) {
            done(Problem{Error::Busy});
            return;
        }
        if (!keep_monitor)
            unwatch();
        operation = Cancellation(g_cancellable_new(), g_object_unref);
        timed_out = false;
        timer.reset(g_timeout_source_new_seconds(seconds));
        g_source_set_callback(
            timer.get(),
            [](gpointer data) -> gboolean {
                auto self       = static_cast<Service*>(data);
                self->timed_out = true;
                self->cancel();
                return G_SOURCE_REMOVE;
            },
            this, nullptr);
        g_source_attach(timer.get(), owner.get());
        post(worker.get(), [this, stop = operation, done = std::move(done), work = std::move(work)] {
            std::variant<T, Problem> result = Problem{};
            try {
                check_cancelled(stop.get());
                result = work(stop);
            } catch (const Problem& e) {
                result = e;
            } catch (...) {}
            if (std::holds_alternative<Problem>(result))
                clear();
            post(owner.get(), [this, weak = std::weak_ptr<GCancellable>(stop), done, result = std::move(result)]() mutable {
                if (weak.expired())
                    return;
                g_source_destroy(timer.get());
                timer.reset();
                // Cancel also wins the race with a queued search result. Never
                // hide the real outcome of a possibly published command.
                if constexpr (std::is_same_v<T, Reports>) {
                    if (g_cancellable_is_cancelled(operation.get())) {
                        result = Problem{timed_out ? Error::Unavailable : Error::Cancelled};
                        release();
                    }
                }
                operation.reset();
                done(std::move(result));
            });
        });
    }

public:
    explicit Service(Candidates candidates) : candidates_for(candidates), thread([this] { run(); }) {}
    ~Service() override
    {
        if (timer)
            g_source_destroy(timer.get());
        cancel();
        post(worker.get(), [this] { quit = true; });
        thread.join();
    }

    void cancel() override
    {
        if (operation)
            g_cancellable_cancel(operation.get());
    }

    void check(std::optional<std::string> hosts, Completion<Reports> done) override
    {
        submit<Reports>(40, std::move(done),
                        [this, hosts = std::move(hosts)](const Cancellation& stop) { return connect(hosts, stop.get()); });
    }

    void select(const Device& device) override
    {
        post(worker.get(), [this, device] {
            for (auto it = sessions.begin(); it != sessions.end();)
                if (it->first != device.address)
                    it = sessions.erase(it);
                else
                    ++it;
        });
    }

    void execute(Command command, Progress progress, Completion<Report> done) override
    {
        bool keep_monitor = std::holds_alternative<Control>(command);
        submit<Report>(
            150, std::move(done),
            [this, command = std::move(command), progress = std::move(progress)](const Cancellation& stop) {
                if (auto print = std::get_if<PrintRequest>(&command)) {
                    auto notify = [this, weak = std::weak_ptr<GCancellable>(stop), progress](int percent) {
                        if (progress)
                            post(owner.get(), [weak, progress, percent] {
                                if (!weak.expired())
                                    progress(percent);
                            });
                    };
                    return start(selected(print->device), *print, stop.get(), notify);
                }
                auto& request = std::get<Control>(command);
                return control(selected(request.device), request, stop.get());
            },
            keep_monitor);
    }

    void watch(Device device, Update update, Task disconnected) override
    {
        if (observer)
            unwatch();
        observer = std::make_shared<Watch>(Watch{std::move(update), std::move(disconnected)});
        post(worker.get(), [this, device, weak = std::weak_ptr<Watch>(observer)] {
            listener = weak;
            try {
                selected(device);
                watched = device;
                pending.reset();
                next = Clock::now();
            } catch (...) {
                lost();
            }
        });
    }

    void set_light(Device device, bool on, Completion<Report> done) override
    {
        if (operation || !observer)
            return done(Problem{Error::Busy});
        post(worker.get(), [this, device, on, done = std::move(done), weak = std::weak_ptr<Watch>(observer)] {
            if (weak.expired())
                return;
            try {
                require(!light && watched && watched->address == device.address, Error::Busy);
                auto& session  = selected(device);
                auto& state    = session.state();
                auto  readings = state.light_count, peripherals = state.peripheral_count;
                session.poll(0);
                auto report = state.validate(device);
                if (readings != state.light_count || peripherals != state.peripheral_count)
                    notify_report(report);
                require(report.camera_light.has_value());
                session.query("light");
                light = LightChange{on, state.light_count, state.light_refusals, Clock::now() + 3s, done};
            } catch (...) {
                post(owner.get(), [weak, done] {
                    if (weak.lock())
                        done(Problem{Error::Unavailable});
                });
            }
        });
    }

    void camera(Frame show) override
    {
        feed = show ? std::make_shared<Frame>(std::move(show)) : nullptr;
        post(worker.get(), [this, weak = std::weak_ptr<Frame>(feed)] {
            stop_camera();
            if (weak.expired())
                return;
            deliver = camera_delivery(owner.get(), weak);
            try {
                require(watched.has_value());
                auto& session      = selected(*watched);
                auto  availability = session.state().validate(*watched).camera;
                if (availability != CameraAvailability::Present)
                    return deliver(availability == CameraAvailability::Missing ? CameraError::Missing : CameraError::Stream);
                video = open_camera(session, deliver);
            } catch (...) {
                deliver(CameraError::Connection);
            }
        });
    }

    void unwatch() override
    {
        observer.reset();
        feed.reset();
        post(worker.get(), [this] {
            stop_camera();
            light.reset();
            watched.reset();
        });
    }
    void release() override
    {
        unwatch();
        post(worker.get(), [this] { clear(); });
    }
};
} // namespace

Frame camera_delivery(GMainContext* owner, std::weak_ptr<Frame> viewer)
{
    struct Pending
    {
        std::mutex           mutex;
        std::optional<Video> latest;
        bool                 finished = false;
    };

    return [owner, viewer, pending = std::make_shared<Pending>()](Video value) {
        if (viewer.expired())
            return;
        {
            // One callback per outstanding frame. A terminal error supersedes
            // any unshown frame and cannot be overwritten by a late one.
            std::lock_guard lock(pending->mutex);
            if (pending->finished)
                return;
            pending->finished = std::holds_alternative<CameraError>(value);
            bool queued       = pending->latest.has_value();
            pending->latest   = std::move(value);
            if (queued)
                return;
        }
        post(owner, [viewer, pending] {
            auto show = viewer.lock();
            if (!show)
                return;
            Video next;
            {
                std::lock_guard lock(pending->mutex);
                next = std::move(*pending->latest);
                pending->latest.reset();
            }
            (*show)(std::move(next));
        });
    };
}

std::unique_ptr<PrinterService> make_service(Candidates candidates) { return std::make_unique<Service>(candidates); }

std::unique_ptr<PrinterService> printer_service()
{
    return make_service(
        [](const std::optional<std::string>& hosts, GCancellable* stop) { return hosts ? addresses(*hosts) : discover(stop); });
}
} // namespace SlicerKlein::App::Lan
