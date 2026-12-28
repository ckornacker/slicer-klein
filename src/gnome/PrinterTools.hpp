// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "PrinterCoordinator.hpp"
#include "mcp/Automation.hpp"

namespace SlicerKlein::Gnome {
class Window;

// Created only after a printer grant. All access, including revocation and
// reply delivery, stays on the owning GTK context.
class PrinterTools : public std::enable_shared_from_this<PrinterTools>
{
    using Json  = App::Automation::Json;
    using Clock = App::Automation::Clock;
    using Reply = std::function<void(const Json&)>;
    struct Entry
    {
        App::Lan::Report              report;
        Clock::time_point             received = Clock::now();
        std::string                   job;
        std::weak_ptr<PrinterMonitor> watch;
        size_t                        generation = 0;
    };
    Window&                      window;
    Grant                        grant = std::make_shared<PrinterGrant>();
    std::map<std::string, Entry> entries;
    Clock::time_point            last_query{};
    std::shared_ptr<PrintReview> review;
    std::string                  review_id, reviewed_printer;
    struct StartPermission
    {
        App::Lan::Device                printer;
        std::string                     machine, filament;
        std::map<unsigned, std::string> materials;
        size_t                          attempts;
        bool                            external;
    };
    std::optional<StartPermission> start;

    Entry&                 lookup(const std::string& id);
    Json                   describe(const std::string& id);
    Json                   reports(const App::Lan::Reports& reports, const std::string& id);
    Json                   current(const std::string& id);
    void                   query(const std::string& action, const std::string& id, Reply reply);
    bool                   available() const;
    bool                   preview_ready() const;
    App::Lan::PrintRequest unattended_request(const App::Lan::Report& report) const;
    bool                   can_control(const App::Lan::Report& report, App::Lan::Action action) const;

public:
    explicit PrinterTools(Window& w) : window(w) {}
    void allow_start(bool external);
    bool may_start() const;
    void revoke();
    void request(const Json& args, Reply reply);
    Json print(const std::string& name, const Json& args);
    Json capabilities() const;
};
} // namespace SlicerKlein::Gnome
