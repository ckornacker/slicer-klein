// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "PrinterMonitor.hpp"

namespace SlicerKlein::Gnome {
// A grant belongs to one desktop connection. Revocation invalidates unapproved
// requests, including a confirmation already visible when its client leaves.
struct PrinterGrant
{
    bool active = true;
};
using Grant = std::shared_ptr<PrinterGrant>;

struct PrintReview
{
    enum class State { Unavailable, Pending, Dismissed, Transferring, Accepted, Refused, Invalidated, Cancelled, Unconfirmed };
    Grant grant;
    State state = State::Unavailable;
};

// One service per window, confined to its main context. A client owns its
// search, candidates and background watch until a local view takes over.
class PrinterCoordinator
{
public:
    explicit PrinterCoordinator(std::unique_ptr<App::Lan::PrinterService> service);
    void check(std::optional<std::string> hosts, App::Lan::Completion<App::Lan::Reports> done, Grant owner = {});
    void cancel_check();
    void revoke(const Grant& grant);
    void release();
    bool can_select(const Grant& grant, const App::Lan::Report& report) const;
    bool observe(const Grant& grant, GtkWindow* parent, const App::Lan::Report& initial, PrinterMonitor::Clock::time_point sampled);
    bool prepare_review(const Grant& grant, const App::Lan::Report& report);
    bool has_view() const { return monitor && (monitor->has_view() || (monitor->local() && live())); }
    const std::shared_ptr<PrinterMonitor>& watch() const { return monitor; }
    bool                                   owns(const Grant& grant) const { return grant && owner == grant; }
    size_t                                 attempts() const { return start_attempts; }
    bool                                   checking() const { return pending; }
    bool                                   live() const { return monitor && monitor->connected(); }
    bool                                   matches(const App::Lan::Device& device) const;

private:
    // Only the window can submit an approved command to the transport.
    friend class Window;
    void                                      take_over() { owner.reset(); }
    std::unique_ptr<App::Lan::PrinterService> service;
    std::shared_ptr<PrinterMonitor>           monitor;

    Grant  owner;
    size_t start_attempts = 0;
    bool   pending        = false;
};
} // namespace SlicerKlein::Gnome
