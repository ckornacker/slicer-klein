// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "PrinterTools.hpp"
#include "Window.hpp"
#include <cmath>

namespace SlicerKlein::Gnome {
using namespace App;
using namespace App::Automation;
using Lan::Status;
using Lan::Report;
namespace {
bool same_device(const Lan::Device& a, const Lan::Device& b)
{
    return !a.fingerprint.empty() && a.address == b.address && a.fingerprint == b.fingerprint;
}

const char* status_name(Status status)
{
    switch (status) {
    case Status::Unavailable: return "unavailable";
    case Status::Cloud: return "cloud";
    case Status::Unknown: return "unknown";
    case Status::Idle: return "idle";
    case Status::Busy: return "busy";
    case Status::Printing: return "printing";
    case Status::Paused: return "paused";
    }
    return "unknown";
}

const char* review_name(PrintReview::State state)
{
    using State = PrintReview::State;
    switch (state) {
    case State::Unavailable: return "unavailable";
    case State::Pending: return "pending";
    case State::Dismissed: return "dismissed";
    case State::Transferring: return "transferring";
    case State::Accepted: return "accepted";
    case State::Refused: return "refused";
    case State::Invalidated: return "invalidated";
    case State::Cancelled: return "cancelled";
    case State::Unconfirmed: return "unconfirmed";
    }
    return "unconfirmed";
}
} // namespace

void PrinterTools::revoke() { window.printers.revoke(grant); }

void PrinterTools::allow_start(bool external)
{
    const auto& project = window.project();
    start               = StartPermission{window.last_printer,        project.machine, project.filament, project.materials,
                            window.printers.attempts(), external};
}

bool PrinterTools::may_start() const
{
    return grant->active && start && start->attempts == window.printers.attempts() && same_device(start->printer, window.last_printer);
}

Lan::PrintRequest PrinterTools::unattended_request(const Report& report) const
{
    require(may_start(), "No unused unattended print permission. Request a supervised review instead.");
    require(same_device(start->printer, report.device) && window.printers.matches(report.device) &&
                window.printers.can_select(grant, report) && report.status == Status::Idle && !report.error,
            "Check the approved printer and select its live idle status first.");
    const auto& project = window.project();
    require(preview_ready() && project.machine == start->machine && project.filament == start->filament &&
                project.materials == start->materials,
            "Open the current Preview with the approved printer and filament profiles.");
    require(project.commands.empty() && project.plate().custom.empty() && window.result->warning.empty(),
            "Custom commands or slice warnings require supervised review.");
    auto command = window.print_request(report);
    if (start->external) {
        require(command.paints.size() == 1 && command.paints.front().index == 0,
                "The approved external spool requires one material in slot 1.");
        command.targets.push_back(std::nullopt);
        return command;
    }
    std::set<int> used;
    for (const auto& paint : command.paints) {
        const Lan::Spool* match = nullptr;
        for (const auto& spool : report.slots) {
            if (spool.box != 0 || spool.material == "TPU" || spool.material != paint.material || spool.color != paint.color)
                continue;
            require(!match, "Ambiguous ACE spool. Request supervised review.");
            match = &spool;
        }
        require(match && used.insert(match->index).second, "Each material and color needs a distinct matching spool in the first ACE.");
        command.targets.push_back(*match);
    }
    return command;
}

bool PrinterTools::available() const
{
    return !window.busy && !window.closing && !window.printer_dialog &&
           !adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(window.window()));
}

bool PrinterTools::preview_ready() const
{
    auto it = window.results.find(window.project().active);
    return window.result && it != window.results.end() && it->second == window.result &&
           adw_toggle_group_get_active(ADW_TOGGLE_GROUP(window.get("mode"))) == 1 &&
           window.profiles->machine(window.project()).supports_lan_printing();
}

bool PrinterTools::can_control(const Report& report, Lan::Action action) const
{
    auto& p = window.printers;
    if (!p.matches(report.device) || report.task.empty() || window.busy || window.closing || p.watch()->controlling())
        return false;
    auto visible = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(window.window()));
    if ((visible || window.printer_dialog) && (!window.request_control || !visible || visible != window.printer_dialog))
        return false;
    return (report.status == Status::Printing && action != Lan::Action::Resume) ||
           (report.status == Status::Paused && action != Lan::Action::Pause);
}

Json PrinterTools::capabilities() const
{
    auto& p    = window.printers;
    bool  free = available() && !p.has_view() && Clock::now() - last_query >= std::chrono::seconds(1);
    return {{"granted", true},
            {"connected", p.live()},
            {"can_query", free},
            {"can_check", free && !window.printer_addresses.empty()},
            {"can_use_last", p.live() || (free && !window.last_printer.address.empty())},
            {"preview_ready", preview_ready()},
            {"unattended_source", may_start() ? (start->external ? "external" : "ace") : "none"},
            {"requires_approval", !may_start()}};
}

PrinterTools::Entry& PrinterTools::lookup(const std::string& id)
{
    auto it = entries.find(id);
    require(it != entries.end(), "Unknown printer. Request last, check or discover.");
    auto& entry = it->second;
    auto& p     = window.printers;
    if (p.matches(entry.report.device)) {
        auto& current = p.watch()->current();
        if (entry.watch.lock() != p.watch() || entry.generation != p.watch()->job_generation() || entry.report.task != current.task)
            entry.job.clear();
        entry.watch      = p.watch();
        entry.generation = p.watch()->job_generation();
        entry.report     = current;
        entry.received   = p.watch()->updated();
    }
    return entry;
}

// Explicit allowlist. Identity, task fingerprints, filenames, addresses,
// peripheral state and transport details never cross the desktop bridge.
Json PrinterTools::describe(const std::string& id)
{
    auto&       entry   = lookup(id);
    const auto& r       = entry.report;
    Json        metrics = Json::object(), slots = Json::array();
    auto        put = [&](const char* key, std::optional<double> value) {
        if (value && std::isfinite(*value))
            metrics[key] = *value;
    };
    put("bed", r.bed);
    put("nozzle", r.nozzle);
    put("progress", r.progress);
    put("minutes", r.minutes);
    put("layer", r.layer);
    put("total", r.total);
    if (r.error)
        metrics["error"] = r.error;
    for (auto& s : r.slots)
        slots.push_back({{"box", s.box}, {"index", s.index}, {"material", s.material}, {"color", s.color}});
    auto& p    = window.printers;
    bool  live = p.matches(r.device);
    auto  age  = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - entry.received).count();
    Json  row  = {{"printer_id", id},
                  {"status", status_name(r.status)},
                  {"kobra", r.supported},
                  {"model", r.model},
                  {"metrics", metrics},
                  {"slots", slots},
                  {"live", live},
                  {"age_ms", age},
                  {"can_pause", can_control(r, Lan::Action::Pause)},
                  {"can_resume", can_control(r, Lan::Action::Resume)},
                  {"can_stop", can_control(r, Lan::Action::Stop)},
                  {"can_start_review", p.can_select(grant, r) && available() && !r.error && r.status == Status::Idle && preview_ready() &&
                                           r.matches(window.profiles->machine(window.project()).model)},
                  {"can_start_unattended", false}};
    if (live && available() && may_start()) {
        try {
            unattended_request(r);
            row["can_start_unattended"] = true;
        } catch (const std::runtime_error&) {
            // A status read remains useful when the current slice needs review.
        }
    }
    if (live && !r.task.empty() && (r.status == Status::Printing || r.status == Status::Paused)) {
        if (entry.job.empty())
            entry.job = session_id();
        row["job_id"] = entry.job;
    }
    return row;
}

Json PrinterTools::reports(const Lan::Reports& data, const std::string& id)
{
    Json rows = Json::array();
    for (const auto& r : data) {
        auto key = id.empty() ? session_id() : id;
        entries.emplace(key, Entry{r, Clock::now(), {}, {}, 0});
        rows.push_back(describe(key));
    }
    return {{"printers", rows}};
}

Json PrinterTools::current(const std::string& id)
{
    auto& entry = lookup(id);
    auto& r     = entry.report;
    auto& p     = window.printers;
    if (!p.matches(r.device)) {
        // During approval or transfer only the last snapshot is available.
        bool reviewing = review && reviewed_printer == id &&
                         (review->state == PrintReview::State::Pending || review->state == PrintReview::State::Transferring);
        if (!reviewing) {
            require(available() && p.observe(grant, window.window(), r, entry.received),
                    "No active session. Use refresh with this printer_id or request last.");
        }
    }
    return {{"printers", Json::array({describe(id)})}};
}

void PrinterTools::query(const std::string& action, const std::string& id, Reply reply)
{
    auto& p = window.printers;
    if (action == "last" && p.live()) {
        auto& r = p.watch()->current();
        for (auto& [key, entry] : entries)
            if (same_device(entry.report.device, r.device))
                return reply(current(key));
        entries.clear();
        return reply(reports({r}, {}));
    }
    require(available() && !p.has_view(), "Finish the current operation or close printer views before checking.");
    std::optional<std::string> hosts;
    Lan::Device                expected;
    if (action == "refresh") {
        expected = lookup(id).report.device;
        require(!expected.fingerprint.empty(), "Check printers again to identify the device.");
        hosts = expected.address;
    } else if (action == "last") {
        require(!window.last_printer.address.empty(), "No previously selected printer.");
        hosts = window.last_printer.address;
    } else if (action == "check") {
        require(!window.printer_addresses.empty(), "Configure printer addresses in LAN Printers or use discovery.");
        hosts = window.printer_addresses;
    } else
        require(action == "discover", "Unknown printer query.");
    require(Clock::now() - last_query >= std::chrono::seconds(1), "Wait a second before querying the printer again.");
    last_query = Clock::now();
    entries.clear();
    window.probe_printers(
        std::move(hosts),
        [weak = weak_from_this(), id, expected, reply = std::move(reply)](auto result) {
            auto self = weak.lock();
            if (!self || !self->grant->active)
                return;
            auto& p = self->window.printers;
            if (auto e = std::get_if<Lan::Problem>(&result))
                return reply({{"error", e->reason == Lan::Error::Cancelled ? "Printer check cancelled." : "Printer check failed."}});
            auto& data = std::get<Lan::Reports>(result);
            if (self->window.closing || (!id.empty() && (data.size() != 1 || !same_device(expected, data.front().device)))) {
                p.release();
                return reply({{"error", "Printer changed or unavailable. Check printers again."}});
            }
            reply(self->reports(data, id));
        },
        grant);
}

void PrinterTools::request(const Json& a, Reply reply)
{
    auto action = a.at("action").get<std::string>();
    auto id     = a.value("printer_id", "");
    if (action == "status")
        return reply(current(id));
    if (action == "discover" || action == "check" || action == "last" || action == "refresh")
        return query(action, id, std::move(reply));
    if (action == "history") {
        require(available(), "Finish the current window action first.");
        window.print_history();
    } else {
        auto& p     = window.printers;
        auto& entry = lookup(id);
        if (action == "monitor" || action == "colors") {
            require(available(), "Finish the current window action first.");
            require(p.observe(grant, window.window(), entry.report, entry.received), "Request refresh for this printer.");
            if (action == "colors")
                window.loaded_spools();
            else
                window.show_printer(p.watch()->current());
        } else {
            require(action == "pause" || action == "resume" || action == "stop", "Unknown printer control.");
            auto command = action == "pause" ? Lan::Action::Pause : action == "resume" ? Lan::Action::Resume : Lan::Action::Stop;
            require(!entry.job.empty() && entry.job == a.at("job_id") && can_control(entry.report, command),
                    "Check status for the current job before requesting a control.");
            if (!window.printer_dialog)
                window.print_controls();
            window.request_control(command, grant);
        }
    }
    reply({{"state", "requested"}, {"action", action}});
}

Json PrinterTools::print(const std::string& name, const Json& a)
{
    if (name == "review_status")
        require(review && review_id == a.at("review_id"), "Unknown review.");
    else {
        bool direct = name == "print_start_unattended";
        require((direct || name == "print_request_review") && available(), "Finish the current action first.");
        auto  id     = a.at("printer_id").get<std::string>();
        auto& p      = window.printers;
        auto  report = lookup(id).report;
        require(preview_ready(), "Open the current slice in Preview first.");
        require(report.matches(window.profiles->machine(window.project()).model), "Choose a printer matching the current slice.");
        std::optional<Lan::PrintRequest> command;
        if (direct)
            command = unattended_request(report);
        require(p.prepare_review(grant, report), "Close printer views or refresh the selected device first.");
        auto next   = std::make_shared<PrintReview>();
        next->grant = grant;
        try {
            if (command)
                window.send_print(std::move(*command), next);
            else
                window.review_print(report, next);
        } catch (...) {
            if (!p.watch() || !p.watch()->local())
                p.release();
            throw;
        }
        review           = next;
        review_id        = session_id();
        reviewed_printer = id;
    }
    return {{"review_id", review_id}, {"state", review_name(review->state)}};
}
} // namespace SlicerKlein::Gnome
