#include "Network.hpp"
#include <atomic>
#include <future>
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

struct Feed
{
    Frame                             show;
    std::shared_ptr<std::atomic_bool> queued = std::make_shared<std::atomic_bool>(false);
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
    std::shared_ptr<Feed>                               feed;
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
    Clock::time_point                                   next;
    std::optional<unsigned>                             pending;
    bool                                                quit = false;
    std::thread                                         thread;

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
        video.reset();
        deliver = {};
        watched.reset();
        sessions.clear();
    }

    void tick()
    {
        if (video && video->stalled()) {
            video.reset();
            deliver(nullptr);
        }
        for (auto it = sessions.begin(); it != sessions.end();) {
            bool  selected = watched && watched->address == it->first;
            auto& session  = *it->second;
            try {
                session.poll(0);
                if (selected) {
                    const auto& state = session.state();
                    if (pending && *pending != state.info_count) {
                        auto report = state.validate(*watched);
                        post(owner.get(), [weak = listener, report = std::move(report)] {
                            if (auto view = weak.lock())
                                view->update(report);
                        });
                        pending.reset();
                        next = Clock::now() + 5s;
                    } else if (Clock::now() >= next) {
                        require(!pending);
                        pending = state.info_count;
                        for (auto kind : {"info", "tempature", "multiColorBox"})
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
        video.reset();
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

    template<class T, class Work> void submit(unsigned seconds, Completion<T> done, Work work)
    {
        if (operation) {
            done(Problem{Error::Busy});
            return;
        }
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
        submit<Report>(150, std::move(done), [this, command = std::move(command), progress = std::move(progress)](const Cancellation& stop) {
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
        });
    }

    void watch(Device device, Update update, Task disconnected) override
    {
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

    void camera(Frame show) override
    {
        feed.reset();
        if (show) {
            feed       = std::make_shared<Feed>();
            feed->show = std::move(show);
        }
        post(worker.get(), [this, weak = std::weak_ptr<Feed>(feed), queued = feed ? feed->queued : nullptr] {
            video.reset();
            if (weak.expired())
                return;
            deliver = [this, weak, queued](GBytes* bytes) {
                if (weak.expired() || (bytes && queued->exchange(true)))
                    return;
                std::shared_ptr<GBytes> pixels;
                if (bytes)
                    pixels.reset(g_bytes_ref(bytes), g_bytes_unref);
                post(owner.get(), [weak, pixels] {
                    if (auto view = weak.lock()) {
                        view->queued->store(false);
                        view->show(pixels.get());
                    }
                });
            };
            try {
                require(watched.has_value());
                video = open_camera(selected(*watched), deliver);
            } catch (...) {
                deliver(nullptr);
            }
        });
    }

    void unwatch() override
    {
        observer.reset();
        feed.reset();
        post(worker.get(), [this] {
            video.reset();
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

std::unique_ptr<PrinterService> make_service(Candidates candidates) { return std::make_unique<Service>(candidates); }

std::unique_ptr<PrinterService> printer_service()
{
    return make_service(
        [](const std::optional<std::string>& hosts, GCancellable* stop) { return hosts ? addresses(*hosts) : discover(stop); });
}
} // namespace SlicerKlein::App::Lan
