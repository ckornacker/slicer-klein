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
    void release() override;

    std::shared_ptr<const std::string> sent;
    std::vector<Lan::Action>           controls;
    unsigned                           releases = 0;
    bool                               selected = false, watching = false, streaming = false;

private:
    Lan::Report                   report;
    guint                         pending = 0;
    Lan::Completion<Lan::Reports> complete;
    Lan::Reports                  results;
};
} // namespace SlicerKlein::Test
