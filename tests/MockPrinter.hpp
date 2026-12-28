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
    void camera(Lan::Frame show) override;
    void frame_rate(Lan::FrameRate rate) override { limit = rate; }
    void set_light(Lan::Device device, bool on, Lan::Completion<Lan::Report> done) override;
    void confirm_light(bool accepted);
    void accessory(Lan::CameraAvailability camera, std::optional<bool> light);
    void disconnect() { disconnected(); }
    void interrupt(Lan::CameraError error) { frame(error); }

    unsigned          checks = 0, streams = 0;
    Lan::FrameRate    limit = Lan::FrameRate::Normal;
    std::vector<bool> changes;
    void              release() override;

    std::shared_ptr<const std::string> sent;
    std::vector<Lan::Action>           controls;
    unsigned                           releases = 0;
    bool                               selected = false, watching = false, streaming = false;

private:
    Lan::Report                   report;
    Lan::Update                   notify;
    Lan::Frame                    frame;
    Lan::Completion<Lan::Report>  confirm;
    std::function<void()>         disconnected;
    guint                         pending = 0;
    Lan::Completion<Lan::Reports> complete;
    Lan::Reports                  results;
};
} // namespace SlicerKlein::Test
