// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "MockPrinter.hpp"
#include <algorithm>
#include <fcntl.h>
#include <glib-unix.h>
#include <gio/gunixinputstream.h>
#include <gio/gunixoutputstream.h>

namespace SlicerKlein::Test {
MockPrinter::MockPrinter()
{
    report.device       = {"192.168.10.42", "mock-device"};
    report.status       = Lan::Status::Idle;
    report.name         = "Studio";
    report.model        = "Anycubic Kobra 4";
    report.firmware     = "1.2.1.3";
    report.supported    = true;
    report.camera       = Lan::CameraAvailability::Present;
    report.camera_light = false;
    report.nozzle       = 26;
    report.bed          = 24;
    report.slots        = {{0, 2, "PLA", "#F2754E"}, {0, 3, "PETG", "#127ABC"}};
}
MockPrinter::~MockPrinter()
{
    if (pending)
        g_source_remove(pending);
}

void MockPrinter::check(std::optional<std::string> hosts, Lan::Completion<Lan::Reports> done)
{
    g_assert(!pending && !watching);
    ++checks;
    results = {report};
    results.insert(results.end(), nearby.begin(), nearby.end());
    if (hosts) {
        auto requested = Lan::addresses(*hosts);
        auto skip = [&](const Lan::Report& r) { return std::find(requested.begin(), requested.end(), r.device.address) == requested.end(); };
        results.erase(std::remove_if(results.begin(), results.end(), skip), results.end());
        g_assert(results.size() == requested.size());
    } else {
        Lan::Report cloud;
        cloud.device.address = "192.168.10.43";
        cloud.status         = Lan::Status::Cloud;
        results.push_back(cloud);
    }
    complete = std::move(done);
    pending  = g_timeout_add(
        check_delay_ms,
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
        ++cancellations;
        g_source_remove(pending);
        pending     = 0;
        auto finish = std::move(complete);
        finish(Lan::Problem{Lan::Error::Cancelled});
    }
}

void MockPrinter::select(const Lan::Device& device)
{
    for (auto& other : nearby)
        if (other.device.address == device.address)
            std::swap(report, other);
    g_assert(device.address == report.device.address && device.fingerprint == report.device.fingerprint);
    selected = true;
}

void MockPrinter::execute(Lan::Command command, Lan::Progress progress, Lan::Completion<Lan::Report> done)
{
    g_assert(selected);
    if (auto print = std::get_if<Lan::PrintRequest>(&command)) {
        g_assert(report.matches(print->profile.model));
        g_assert(print->device.fingerprint == report.device.fingerprint);
        g_assert(print->paints.size() == 1 && print->paints.front().material == "PLA");
        g_assert(print->targets.size() == 1);
        g_assert(expect_external ? !print->targets.front() : print->targets.front() == report.slots.front());
        g_assert(!sent && print->gcode);
        ++print_attempts;
        if (print_error && !defer_command)
            return done(Lan::Problem{*print_error});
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
        controls.push_back(control.action);
        if (control.action == Lan::Action::Stop)
            report = MockPrinter{}.report;
        else
            report.status = control.action == Lan::Action::Pause ? Lan::Status::Paused : Lan::Status::Printing;
    }
    if (defer_command) {
        defer_command = false;
        transfer      = std::move(done);
    } else
        done(report);
}

void MockPrinter::watch(Lan::Device device, Lan::Update update, std::function<void()> lost)
{
    g_assert(selected && device.fingerprint == report.device.fingerprint);
    g_assert(!watching);
    watching     = true;
    notify       = std::move(update);
    disconnected = std::move(lost);
    notify(report);
}

void MockPrinter::camera(Lan::CameraUpdate show)
{
    g_assert(watching);
    source.reset();
    streaming = bool(show);
    if (!streaming)
        return;
    ++streams;
    if (camera_error)
        return show(*camera_error);
    if (invalid_video)
        return show(Lan::CameraStream(g_memory_input_stream_new_from_data("invalid video", 13, nullptr), g_object_unref));

    // Feed the real GTK player through a non-seekable stream. Hold the
    // writer open after the clip so tests control stalls and end of stream.
    int fds[2];
    g_assert(g_unix_open_pipe(fds, O_CLOEXEC | O_NONBLOCK, nullptr));
    source.reset(g_unix_output_stream_new(fds[1], true));
    g_autoptr(GFile) clip            = g_file_new_for_path(TEST_DATA_DIR "/camera.flv");
    g_autoptr(GFileInputStream) file = g_file_read(clip, nullptr, nullptr);
    g_assert(file);
    g_output_stream_splice_async(source.get(), G_INPUT_STREAM(file), G_OUTPUT_STREAM_SPLICE_CLOSE_SOURCE, G_PRIORITY_DEFAULT, nullptr,
                                 nullptr, nullptr);
    show(Lan::CameraStream(g_unix_input_stream_new(fds[0], true), g_object_unref));
}

void MockPrinter::accessory(Lan::CameraAvailability available, std::optional<bool> light)
{
    report.camera       = available;
    report.camera_light = light;
    notify(report);
}

void MockPrinter::set_light(Lan::Device device, bool on, Lan::Completion<Lan::Report> done)
{
    g_assert(watching && device.fingerprint == report.device.fingerprint && !confirm && report.camera_light.has_value());
    changes.push_back(on);
    confirm = std::move(done);
}

void MockPrinter::confirm_light(bool accepted)
{
    g_assert(confirm);
    auto done = std::move(confirm);
    confirm   = {};
    if (!accepted)
        return done(Lan::Problem{Lan::Error::Refused});
    report.camera_light = changes.back();
    done(report);
}

void MockPrinter::unwatch()
{
    watching = streaming = false;
    notify               = {};
    disconnected         = {};
    confirm              = {};
    source.reset();
}

void MockPrinter::release()
{
    unwatch();
    selected = false;
    ++releases;
}
} // namespace SlicerKlein::Test
