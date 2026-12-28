// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "application/lan/PrinterService.hpp"

namespace SlicerKlein::Test {
namespace Lan = App::Lan;

class MockPrinter final : public Lan::PrinterService
{
public:
    MockPrinter();
    ~MockPrinter() override;
    void check(std::optional<std::string> hosts, Lan::Completion<Lan::Reports> done) override;
    void cancel() override;
    void select(const Lan::Device& device) override;
    void execute(Lan::Command command, Lan::Progress progress, Lan::Completion<Lan::Report> done) override;
    void watch(Lan::Device device, Lan::Update update, std::function<void()> disconnected) override;
    void unwatch() override;
    void camera(Lan::CameraUpdate show) override;
    void set_light(Lan::Device device, bool on, Lan::Completion<Lan::Report> done) override;
    void confirm_light(bool accepted);
    void accessory(Lan::CameraAvailability camera, std::optional<bool> light);
    void disconnect()
    {
        auto lost = disconnected;
        lost();
    }
    const Lan::Report& sample() const { return report; }
    void               publish(Lan::Report value)
    {
        report = std::move(value);
        // A terminal report can synchronously release the last view.
        if (auto update = notify)
            update(report);
    }
    void                            end_video() { source.reset(); }
    std::optional<Lan::CameraError> camera_error;
    bool                            invalid_video = false;

    const std::string& address() const { return report.device.address; }
    void               change_device() { report.device.fingerprint += "-replacement"; }
    void               load_color(const std::string& color) { report.slots.front().color = color; }
    void               change_task()
    {
        report.task = report.task == "mock-task" ? "mock-task-new" : "mock-task";
        notify(report);
    }
    std::optional<Lan::Error> print_error;
    Lan::Reports              nearby;
    bool                      defer_command   = false;
    bool                      expect_external = false;
    void                      finish_command()
    {
        auto done = std::move(transfer);
        if (print_error)
            return done(Lan::Problem{*print_error});
        done(report);
    }
    unsigned check_delay_ms = 100, cancellations = 0, print_attempts = 0;

    unsigned          checks = 0, streams = 0;
    std::vector<bool> changes;
    void              release() override;

    std::shared_ptr<const std::string> sent;
    std::vector<Lan::Action>           controls;
    unsigned                           releases = 0;
    bool                               selected = false, watching = false, streaming = false;

private:
    Lan::Completion<Lan::Report>                              transfer;
    Lan::Report                                               report;
    Lan::Update                                               notify;
    std::unique_ptr<GOutputStream, decltype(&g_object_unref)> source{nullptr, g_object_unref};
    Lan::Completion<Lan::Report>                              confirm;
    std::function<void()>                                     disconnected;
    guint                                                     pending = 0;
    Lan::Completion<Lan::Reports>                             complete;
    Lan::Reports                                              results;
};
} // namespace SlicerKlein::Test
