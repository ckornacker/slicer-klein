// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "PrinterCoordinator.hpp"

namespace SlicerKlein::Gnome {
using namespace App::Lan;

PrinterCoordinator::PrinterCoordinator(std::unique_ptr<PrinterService> service) : service(std::move(service)) {}

void PrinterCoordinator::check(std::optional<std::string> hosts, Completion<Reports> done, Grant grant)
{
    if (pending || (grant && has_view()))
        return done(Problem{Error::Busy});
    if (!service) {
        try {
            service = printer_service();
        } catch (const std::exception&) {
            return done(Problem{Error::Unavailable});
        }
    }
    monitor.reset();
    owner   = std::move(grant);
    pending = true;
    // Log transitions, never addresses, identities, jobs or credentials.
    g_debug("Printer check started: %s for %s", hosts ? "known addresses" : "discovery", owner ? "agent" : "window");
    service->check(std::move(hosts), [this, done = std::move(done)](auto result) {
        pending = false;
        if (auto reports = std::get_if<Reports>(&result))
            g_debug("Printer check finished: %zu results", reports->size());
        else
            g_debug("Printer check failed: error %d", int(std::get<Problem>(result).reason));
        if (owner && !owner->active) {
            release();
            return done(Problem{Error::Cancelled});
        }
        if (std::holds_alternative<Problem>(result))
            owner.reset();
        done(std::move(result));
    });
}

void PrinterCoordinator::cancel_check()
{
    if (pending)
        service->cancel();
}

void PrinterCoordinator::revoke(const Grant& grant)
{
    grant->active = false;
    if (!owns(grant))
        return;
    if (pending)
        cancel_check();
    else
        release();
}

void PrinterCoordinator::release()
{
    g_debug("Printer session released");
    owner.reset();
    if (monitor)
        monitor.reset();
    else if (service)
        service->release();
}

bool PrinterCoordinator::matches(const Device& device) const
{
    if (!live())
        return false;
    auto& current = monitor->current().device;
    return current.address == device.address && current.fingerprint == device.fingerprint;
}

bool PrinterCoordinator::can_select(const Grant& grant, const Report& report) const
{
    if (!grant || !grant->active || pending || !report.supported || report.device.fingerprint.empty())
        return false;
    if (!monitor)
        return owns(grant);
    // A grant can use the idle device already selected in GTK, but cannot
    // replace its session or take over a camera, job or dialog.
    return (owns(grant) || monitor->local()) && !monitor->has_view() && matches(report.device);
}

bool PrinterCoordinator::observe(const Grant& grant, GtkWindow* parent, const Report& initial, PrinterMonitor::Clock::time_point sampled)
{
    if (matches(initial.device))
        return true;
    if (!can_select(grant, initial))
        return false;
    service->select(initial.device);
    monitor = std::make_shared<PrinterMonitor>(*service, parent, initial, sampled);
    monitor->watch();
    return matches(initial.device);
}

bool PrinterCoordinator::prepare_review(const Grant& grant, const Report& report)
{
    if (!can_select(grant, report))
        return false;
    if (monitor && monitor->local())
        return true;
    if (monitor) {
        monitor->hand_off();
        monitor.reset();
    } else
        service->select(report.device);
    take_over();
    return true;
}
} // namespace SlicerKlein::Gnome
