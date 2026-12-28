// Exercise the same asynchronous service as GTK on a private main context.
#include "application/lan/Network.hpp"
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace SlicerKlein::App::Lan;

namespace {
void expect(bool ok, const char* message)
{
    if (!ok)
        throw std::runtime_error(message);
}

template<class Ready> void until(Ready ready)
{
    auto end = g_get_monotonic_time() + 12 * G_TIME_SPAN_SECOND;
    while (!ready()) {
        expect(g_get_monotonic_time() < end, "main context timed out");
        g_main_context_iteration(g_main_context_get_thread_default(), false);
        g_usleep(1000);
    }
}

template<class T, class Start> std::variant<T, Problem> await(Start start)
{
    std::optional<std::variant<T, Problem>> reply;
    auto                                    owner = g_main_context_get_thread_default();
    start([&](std::variant<T, Problem> result) {
        g_assert(g_main_context_is_owner(owner));
        g_assert(!reply);
        reply = std::move(result);
    });
    until([&] { return reply.has_value(); });
    return std::move(*reply);
}

std::unique_ptr<PrinterService> loopback()
{
    return make_service([](const std::optional<std::string>& hosts, GCancellable*) {
        require(hosts == "127.0.0.1");
        return std::vector<std::string>{*hosts};
    });
}

void exercise(std::string scenario, const char* file)
{
    auto              service = loopback();
    const std::string host    = "127.0.0.1";
    if (scenario == "late-cancel") {
        auto result = await<Reports>([&](auto done) {
            service->check(host, done);
            // Wait for the worker to enqueue completion without dispatching it.
            auto deadline = g_get_monotonic_time() + 8 * G_TIME_SPAN_SECOND;
            while (!g_main_context_pending(g_main_context_get_thread_default()) && g_get_monotonic_time() < deadline)
                g_usleep(1000);
            service->cancel();
        });
        expect(std::get<Problem>(result).reason == Error::Cancelled, "queued result ignored cancellation");
        return;
    }
    auto started = g_get_monotonic_time();
    bool cancel  = scenario == "cancel" || scenario == "cancel-tls";
    auto checked = await<Reports>([&](auto done) {
        service->check(host, done);
        if (cancel) {
            g_usleep(300000);
            service->cancel();
        }
    });
    if (cancel) {
        expect(g_get_monotonic_time() - started < 2 * G_TIME_SPAN_SECOND, "cancellation blocked on network");
        expect(std::get<Problem>(checked).reason == Error::Cancelled, "cancellation lost");
        return;
    }
    auto report = std::get<Reports>(checked).at(0);
    if (scenario == "cloud" || scenario == "unavailable") {
        expect(report.status == (scenario == "cloud" ? Status::Cloud : Status::Unavailable), "invalid endpoint accepted");
        return;
    }
    expect(report.status == Status::Idle && report.camera == CameraAvailability::Present && report.camera_light == false &&
               report.name == "Studio" && report.slots == std::vector<Spool>{{0, 2, "PLA", "#FF0003"}},
           "bad initial report");
    service->select(report.device);
    if (scenario == "lost") {
        int lost = 0;
        service->watch(report.device, [](auto&) { g_assert_not_reached(); }, [&] { ++lost; });
        until([&] { return lost; });
        service->release();
        service.reset();
        while (g_main_context_iteration(g_main_context_get_thread_default(), false)) {}
        expect(lost == 1, "duplicate disconnect");
        return;
    }
    if (scenario == "light" || scenario == "stale-light" || scenario == "bad-video" || scenario == "bad-url" || scenario == "no-decoder" ||
        scenario == "fallback" || scenario == "cancel-camera") {
        bool lost    = false;
        int  updates = 0;
        service->watch(report.device, [&](const Report&) { ++updates; }, [&] { lost = true; });
        until([&] { return updates || lost; });
        if (scenario == "light" || scenario == "stale-light") {
            auto change = [&](bool on) { return await<Report>([&](auto done) { service->set_light(report.device, on, done); }); };
            auto result = change(true);
            if (scenario == "stale-light")
                expect(std::get<Problem>(result).reason == Error::Unavailable, "authorized from stale reading");
            else {
                expect(std::get<Report>(result).camera_light == true, "light did not turn on");
                expect(std::get<Report>(change(true)).camera_light == true, "redundant change failed");
                expect(std::get<Report>(change(false)).camera_light == false, "light did not turn off");
                expect(std::get<Problem>(change(true)).reason == Error::Refused, "ignored refusal");
            }
        } else if (scenario == "cancel-camera") {
            service->camera([](Video) { g_assert_not_reached(); });
            g_usleep(350000);
            service->camera({});
            g_usleep(1100000);
        } else {
            std::optional<Video> result;
            service->camera([&](Video value) { result = std::move(value); });
            until([&] { return result || lost; });
            if (scenario == "fallback") {
                expect(result && std::holds_alternative<VideoFrame>(*result), "info stream fallback failed");
                service->release();
                return;
            }
            auto expected = scenario == "no-decoder" ? CameraError::NoDecoder :
                            scenario == "bad-url"    ? CameraError::Stream :
                                                       CameraError::Decode;
            expect(result && std::get<CameraError>(*result) == expected, "wrong camera diagnostic");
        }
        expect(!lost, "accessory failure lost printer");
        service->release();
        return;
    }
    std::ifstream input(file, std::ios::binary);
    auto          bytes = std::make_shared<const std::string>(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    PrintRequest  request{report.device, "Anycubic Kobra 4 0.4 nozzle", bytes, slice_paints(*bytes), {report.slots.front()}};
    if (scenario == "external" || scenario == "missing-holder")
        request.targets = {std::nullopt};
    if (scenario == "changed")
        request.device.fingerprint = "different";
    if (scenario == "slice")
        request.machine = "Anycubic Kobra 4 0.6 nozzle";
    int  last = 0;
    auto sent = await<Report>([&](auto done) {
        service->execute(
            request,
            [&](int percent) {
                g_assert(percent > last && percent <= 100);
                last = percent;
            },
            done);
        // A second click must never enqueue another command.
        service->execute(request, {}, [](auto result) { g_assert(std::get<Problem>(result).reason == Error::Busy); });
        if (scenario == "cancel-start") {
            g_usleep(400000);
            service->cancel();
        }
    });
    if (scenario != "success" && scenario != "external" && scenario != "camera" && scenario != "changed-task") {
        auto error    = std::get<Problem>(sent);
        auto expected = scenario == "changed"                                                               ? Error::Changed :
                        scenario == "slice"                                                                 ? Error::Slice :
                        scenario == "refused"                                                               ? Error::Refused :
                        scenario == "filament" || scenario == "missing-ace" || scenario == "missing-holder" ? Error::Filament :
                        scenario == "busy"                                                                  ? Error::Busy :
                                                                                                              Error::Uncertain;
        expect(error.reason == expected, "wrong command error");
        if (scenario == "refused")
            expect(error.code == 10115, "missing refusal code");
        return;
    }
    report = std::get<Report>(sent);
    expect(last == 100 && report.status == Status::Printing && !report.task.empty(), "unconfirmed start");
    bool lost    = false;
    int  updates = 0;
    auto watch   = [&] {
        service->watch(
            report.device,
            [&](const Report& r) {
                g_assert(r.device.fingerprint == report.device.fingerprint);
                ++updates;
            },
            [&] { lost = true; });
    };
    watch();
    until([&] { return updates || lost; });
    expect(!lost, "monitor disconnected");
    for (auto action : {Action::Pause, Action::Resume, Action::Stop}) {
        auto result = await<Report>([&](auto done) { service->execute(Control{report.device, report.task, action}, {}, done); });
        if (scenario == "changed-task") {
            expect(std::get<Problem>(result).reason == Error::Changed, "changed job allowed");
            return;
        }
        report        = std::get<Report>(result);
        auto expected = action == Action::Pause ? Status::Paused : action == Action::Resume ? Status::Printing : Status::Idle;
        expect(report.status == expected, "unexpected job state");
    }
    if (scenario == "camera") {
        bool received = false;
        service->frame_rate(FrameRate::High);
        service->camera([&](Video value) {
            g_assert(g_main_context_is_owner(g_main_context_get_thread_default()));
            auto& frame = std::get<VideoFrame>(value);
            g_assert(frame.width == 160 && frame.height == 90 && g_bytes_get_size(frame.pixels.get()) == 160 * 90 * 3);
            auto pixels = static_cast<const guint8*>(g_bytes_get_data(frame.pixels.get(), nullptr));
            g_assert(pixels[0] > 220);
            received = true;
        });
        until([&] { return received || lost; });
        expect(received, "no frame");
        service->camera({});
    }
    int previous = updates;
    until([&] { return updates > previous || lost; });
    expect(!lost, "monitor did not survive controls");
    service->release();
    service.reset();

    bool stale = false;
    auto other = loopback();
    other->check(host, [&](auto) { stale = true; });
    other.reset();
    while (g_main_context_iteration(g_main_context_get_thread_default(), false)) {}
    expect(!stale, "completion escaped service lifetime");
}
} // namespace

int main(int argc, char** argv)
{
    if (argc != 3)
        return 2;
    g_autoptr(GMainContext) context    = g_main_context_new();
    g_autoptr(GMainContextPusher) push = g_main_context_pusher_new(context);
    try {
        exercise(argv[1], argv[2]);
    } catch (const Problem&) {
        std::cerr << "Unexpected protocol error\n";
        return 1;
    } catch (const std::exception& e) {
        std::cerr << argv[1] << " failed with " << e.what() << '\n';
        return 1;
    }
}
