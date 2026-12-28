#include "MockPrinter.hpp"

namespace SlicerKlein::Test {
MockPrinter::MockPrinter()
{
    report.device   = {"192.168.10.42", "mock-device"};
    report.status   = Lan::Status::Idle;
    report.name     = "Studio";
    report.model    = "Anycubic Kobra 4";
    report.firmware = "1.2.1.3";
    report.kobra = report.camera = true;
    report.nozzle                = 26;
    report.bed                   = 24;
    report.slots                 = {{0, 2, "PLA", "#F2754E"}, {0, 3, "PETG", "#127ABC"}};
}
MockPrinter::~MockPrinter()
{
    if (pending)
        g_source_remove(pending);
}

void MockPrinter::check(std::optional<std::string> hosts, Lan::Completion<Lan::Reports> done)
{
    g_assert(!pending && !watching);
    g_assert(!hosts || hosts == report.device.address);
    results = {report};
    if (!hosts) {
        Lan::Report cloud;
        cloud.device.address = "192.168.10.43";
        cloud.status         = Lan::Status::Cloud;
        results.push_back(cloud);
    }
    complete = std::move(done);
    pending  = g_timeout_add(
        100,
        [](gpointer data) -> gboolean {
            auto& self   = *static_cast<MockPrinter*>(data);
            self.pending = 0;
            auto finish  = std::move(self.complete);
            finish(std::move(self.results));
            return G_SOURCE_REMOVE;
        },
        this);
}

void MockPrinter::cancel()
{
    if (pending) {
        g_source_remove(pending);
        pending     = 0;
        auto finish = std::move(complete);
        finish(Lan::Problem{Lan::Error::Cancelled});
    }
}

void MockPrinter::select(const Lan::Device& device)
{
    g_assert(device.address == report.device.address && device.fingerprint == report.device.fingerprint);
    selected = true;
}

void MockPrinter::execute(Lan::Command command, Lan::Progress progress, Lan::Completion<Lan::Report> done)
{
    g_assert(selected);
    if (auto print = std::get_if<Lan::PrintRequest>(&command)) {
        g_assert(print->device.fingerprint == report.device.fingerprint);
        g_assert(print->paints.size() == 1 && print->paints.front().material == "PLA");
        g_assert(print->targets.size() == 1 && print->targets.front() == report.slots.front());
        g_assert(!sent && print->gcode);
        sent = print->gcode;
        progress(100);
        report.job      = "Plate123.gcode";
        report.status   = Lan::Status::Printing;
        report.task     = "mock-task";
        report.nozzle   = 210;
        report.bed      = 60;
        report.progress = 35;
        report.minutes  = 23;
        report.layer    = 70;
        report.total    = 200;
    } else {
        const auto& control = std::get<Lan::Control>(command);
        g_assert(watching && control.task == report.task && control.device.fingerprint == report.device.fingerprint);
        unwatch();
        controls.push_back(control.action);
        if (control.action == Lan::Action::Stop)
            report = MockPrinter{}.report;
        else
            report.status = control.action == Lan::Action::Pause ? Lan::Status::Paused : Lan::Status::Printing;
    }
    done(report);
}

void MockPrinter::watch(Lan::Device device, Lan::Update update, std::function<void()>)
{
    g_assert(selected && device.fingerprint == report.device.fingerprint);
    watching = true;
    update(report);
}

void MockPrinter::camera(Lan::Frame show)
{
    g_assert(watching);
    streaming = bool(show);
    if (show) {
        std::vector<guint8> rgb(Lan::frame_height * Lan::frame_stride, 147);
        g_autoptr(GBytes) bytes = g_bytes_new(rgb.data(), rgb.size());
        show(bytes);
    }
}

void MockPrinter::unwatch() { watching = streaming = false; }

void MockPrinter::release()
{
    unwatch();
    selected = false;
    ++releases;
}
} // namespace SlicerKlein::Test
