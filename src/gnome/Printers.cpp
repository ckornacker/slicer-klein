#include "Forms.hpp"
#include "PrinterCoordinator.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <fstream>

namespace SlicerKlein::Gnome {
using namespace App;
using Json = nlohmann::json;
using Lan::Report;
using Lan::Status;
namespace {
std::string message(const Lan::Problem& problem)
{
    using Lan::Error;
    switch (problem.reason) {
    case Error::Cloud: return _("Turn on LAN Mode on the printer, then check its address again.");
    case Error::Busy: return _("The printer is busy or reports an error. Check its screen before trying again.");
    case Error::Changed: return _("The printer or the active job changed. Check the printer again.");
    case Error::Filament: return _("The filament changed or a slot is empty. Check the spools and choose again.");
    case Error::Refused: return _("Printer error ") + std::to_string(problem.code) + _(". Check the printer screen before sending again.");
    case Error::Slice: return _("The G-code does not match the reviewed setup. Slice the plate again.");
    case Error::Uncertain:
        return _("No confirmation from the printer. Check the printer screen before trying again. The job may already be running.");
    default: return _("Cannot reach the printer. Check its address and LAN mode, then try again.");
    }
}

std::string name_for(const Report& report)
{
    const auto& name = report.name.empty() ? report.model : report.name;
    return name.empty() ? report.device.address : name + "  ·  " + report.device.address;
}

std::string normalized(const std::string& text)
{
    if (text.find_first_not_of(" ,\t\r\n") == std::string::npos)
        return {};
    std::string list;
    try {
        for (auto& address : Lan::addresses(text))
            list += (list.empty() ? "" : " ") + address;
    } catch (const Lan::Problem& error) {
        if (error.reason == Lan::Error::TooManyHosts)
            throw std::runtime_error(_("Enter up to 16 local printer addresses."));
        throw std::runtime_error(_("Enter private IPv4 addresses separated by spaces."));
    }
    return list;
}

void store_text(const fs::path& path, const std::string& value)
{
    if (g_mkdir_with_parents(path.parent_path().c_str(), 0700) ||
        !g_file_set_contents_full(path.c_str(), value.data(), value.size(), G_FILE_SET_CONTENTS_CONSISTENT, 0600, nullptr))
        throw std::runtime_error(_("Could not save printer preferences."));
}

GtkWidget* link_row(Form& f, const std::string& title, const std::string& note, const char* icon, Action fn)
{
    auto row = f.detail(title, note);
    adw_action_row_add_prefix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name(icon));
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name("go-next-symbolic"));
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), true);
    fired(row, "activated", std::move(fn));
    return row;
}

void swatch(GtkWidget* row, const std::string& color)
{
    GdkRGBA rgb{};
    if (color.size() != 7 || !gdk_rgba_parse(&rgb, color.c_str()))
        return;
    auto dot = gtk_drawing_area_new();
    gtk_widget_set_size_request(dot, 22, 22);
    gtk_widget_set_valign(dot, GTK_ALIGN_CENTER);
    gtk_drawing_area_set_draw_func(
        GTK_DRAWING_AREA(dot),
        [](GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer data) {
            cairo_arc(cr, w / 2., h / 2., 9, 0, 2 * G_PI);
            gdk_cairo_set_source_rgba(cr, static_cast<GdkRGBA*>(data));
            cairo_fill_preserve(cr);
            cairo_set_source_rgba(cr, 0, 0, 0, 0.2);
            cairo_set_line_width(cr, 1);
            cairo_stroke(cr);
        },
        gdk_rgba_copy(&rgb), [](gpointer data) { gdk_rgba_free(static_cast<GdkRGBA*>(data)); });
    adw_action_row_add_prefix(ADW_ACTION_ROW(row), dot);
}

std::string slot_label(const Lan::Spool& slot)
{
    return "ACE " + std::to_string(slot.box + 1) + "  ·  " + _("Slot ") + std::to_string(slot.index + 1) + "  ·  " + slot.material + "  " +
           slot.color;
}

void confirm(GtkWindow* parent, const char* title, const std::string& body, const char* label, Action fn, bool destructive = false)
{
    auto dialog = ADW_ALERT_DIALOG(adw_alert_dialog_new(title, body.c_str()));
    adw_alert_dialog_add_responses(dialog, "cancel", _("Cancel"), "apply", label, nullptr);
    adw_alert_dialog_set_close_response(dialog, "cancel");
    adw_alert_dialog_set_default_response(dialog, "cancel");
    adw_alert_dialog_set_response_appearance(dialog, "apply", destructive ? ADW_RESPONSE_DESTRUCTIVE : ADW_RESPONSE_SUGGESTED);
    g_signal_connect_data(
        dialog, "response::apply", G_CALLBACK(+[](AdwAlertDialog*, const char*, Action* run) {
            auto copy = *run;
            copy();
        }),
        new Action(std::move(fn)), [](gpointer data, GClosure*) { delete static_cast<Action*>(data); }, G_CONNECT_DEFAULT);
    adw_dialog_present(ADW_DIALOG(dialog), GTK_WIDGET(parent));
}

Json history_at(const fs::path& path)
{
    std::error_code ec;
    if (fs::file_size(path, ec) > 65536 || ec)
        return Json::array();
    auto records = Json::parse(std::ifstream(path), nullptr, false);
    return records.is_array() && records.size() <= 30 ? records : Json::array();
}
} // namespace

void Window::bind_printers()
{
    std::string   line;
    std::ifstream input(setup_file.parent_path() / "printers");
    if (std::getline(input, line) && line.size() <= 320) {
        try {
            printer_addresses = normalized(line);
        } catch (const std::exception&) {}
    }
    std::ifstream recent(setup_file.parent_path() / "last-printer");
    if (std::getline(recent, line) && line.size() <= 15) {
        try {
            auto addresses = Lan::addresses(line);
            if (addresses.size() == 1 && line == addresses.front())
                last_printer.address = line;
        } catch (const Lan::Problem&) {}
    }
    action("printer-status", "<Control><Shift>p", [this] {
        if (printers.live())
            show_printer(printers.monitor->current());
        else if (!last_printer.address.empty())
            check_printers(PrinterPurpose::Status, false, last_printer.address);
    });
    action("printers", nullptr, [this] { printer_setup(false); });
    action("print", "<Control>p", [this] { printer_setup(true); });
}

void Window::bind_monitor()
{
    auto button = GTK_MENU_BUTTON(get("printer-button"));
    adw_header_bar_pack_start(ADW_HEADER_BAR(get("header")), GTK_WIDGET(button));
    auto close = [button] { gtk_menu_button_popdown(button); };
    clicked(widget("printer-close"), close);
    clicked(widget("monitor-status"), [this, button] {
        if (printers.live())
            g_action_group_activate_action(G_ACTION_GROUP(window()), "printer-status", nullptr);
        else
            gtk_menu_button_popup(button);
    });
    auto reconnect = [this] {
        if (!busy && !last_printer.address.empty())
            check_printers(PrinterPurpose::Monitor, false, last_printer.address);
    };
    clicked(widget("printer-reconnect"), reconnect);
    changed(get("printer-popover"), "visible", [this, reconnect] {
        auto& monitor = printers.monitor;
        if (!gtk_widget_get_visible(widget("printer-popover"))) {
            if (monitor && monitor->local())
                monitor->show_popover(false);
            return;
        }
        if (printers.live()) {
            monitor_printer(monitor->current());
            monitor->show_popover(true);
        } else if (monitor && monitor->local() && monitor->connection_lost())
            monitor->show_popover(true);
        else
            reconnect();
    });
    clicked(widget("printer-setup"), [this, close] {
        close();
        g_action_group_activate_action(G_ACTION_GROUP(window()), "printers", nullptr);
    });
    clicked(widget("printer-full"), [this, close] {
        // Attach the dialog before dismissing an idle printer's last view.
        if (printers.live())
            g_action_group_activate_action(G_ACTION_GROUP(window()), "printer-status", nullptr);
        close();
    });
    auto camera = [this, close] {
        if (printers.live() && printers.monitor->local())
            printers.monitor->open_camera();
        close();
    };
    clicked(widget("printer-camera"), camera);
    clicked(widget("monitor-camera"), camera);
    clicked(widget("printer-disconnect"), [this, close] {
        close();
        if (!printer_dialog && printers.monitor && printers.monitor->local()) {
            printers.release();
            sync_monitor();
        }
    });
}

void Window::monitor_printer(const Report& data)
{
    printers.take_over();
    if (!printers.monitor)
        printers.monitor = std::make_shared<PrinterMonitor>(*printers.service, window(), data);
    printers.monitor->bind_window([this] { sync_monitor(); });
}

void Window::sync_monitor()
{
    const auto& monitor  = printers.monitor;
    bool        local    = monitor && monitor->local();
    bool        live     = local && monitor->connected();
    bool        lost     = local && monitor->connection_lost();
    bool        checking = printers.checking();
    auto        label    = [this](const char* id, const std::string& value) { gtk_label_set_text(GTK_LABEL(get(id)), value.c_str()); };
    auto        visible  = [this](const char* id, bool show) { gtk_widget_set_visible(widget(id), show); };
    enable("printer-status", !busy && (live || !last_printer.address.empty()));
    gtk_widget_set_sensitive(widget("printer-button"), !busy || live || gtk_widget_get_visible(widget("printer-popover")));
    gtk_widget_set_sensitive(widget("printer-full"), !busy);
    gtk_widget_set_sensitive(widget("printer-setup"), !busy);
    gtk_widget_set_sensitive(widget("printer-reconnect"), !busy);
    visible("printer-setup", !live && !checking);
    visible("printer-reconnect", !live && !checking && !last_printer.address.empty());
    visible("printer-disconnect", live || lost);
    // The toolbar owns the active job and its camera shortcut. Only offer
    // these actions in the device popover when there is no print to follow.
    bool printing = live && PrinterSummary::printing(monitor->current());
    visible("printer-state", !printing);
    visible("printer-actions", live && !printing);
    visible("printer-temperatures", live);
    visible("printer-separator", live);
    visible("printer-version", live && !monitor->current().firmware.empty());
    visible("monitor", printing || lost);
    gtk_widget_set_sensitive(widget("monitor-status"), !busy);
    if (!live) {
        label("printer-name", _("Printer Status"));
        gtk_widget_set_tooltip_text(widget("printer-name"), nullptr);
        label("printer-state", checking ? _("Checking LAN printers…") : lost ? _("Connection Lost") : _("No printer connected"));
        visible("monitor-bar", false);
        visible("monitor-camera", false);
        gtk_label_set_ellipsize(GTK_LABEL(get("monitor-value")), PANGO_ELLIPSIZE_END);
        label("monitor-value", lost ? _("Connection Lost") : "");
        label("monitor-time", "");
        gtk_widget_set_tooltip_text(widget("monitor-status"), lost ? _("Reconnect") : nullptr);
        return;
    }

    const auto&    report = monitor->current();
    PrinterSummary summary(report);
    auto           name = report.name;
    if (!report.model.empty() && report.model != name)
        name += (name.empty() ? "" : "  ·  ") + report.model;
    if (name.empty())
        name = _("Printer");
    label("printer-name", name);
    gtk_widget_set_tooltip_text(widget("printer-name"), name.c_str());
    label("printer-state", printing ? "" : summary.state);
    label("printer-firmware", report.firmware);
    label("printer-nozzle", summary.nozzle);
    label("printer-bed", summary.bed);
    visible("monitor-bar", !summary.percent.empty());
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(get("monitor-bar")), summary.fraction);
    label("monitor-value", summary.value);
    gtk_label_set_ellipsize(GTK_LABEL(get("monitor-value")), summary.value != summary.state ? PANGO_ELLIPSIZE_NONE : PANGO_ELLIPSIZE_END);
    label("monitor-time", summary.remaining.empty() ? "" : "·  " + summary.remaining);
    auto description = name + "\n" + summary.state;
    if (!summary.details.empty())
        description += "  ·  " + summary.details;
    gtk_widget_set_tooltip_text(widget("monitor-status"), description.c_str());
    bool camera = report.camera == Lan::CameraAvailability::Present;
    visible("monitor-camera", camera);
    gtk_widget_set_sensitive(widget("printer-camera"), camera);
    gtk_widget_set_tooltip_text(widget("printer-camera"), camera ? _("Show the camera window") :
                                                          report.camera == Lan::CameraAvailability::Missing ?
                                                                   _("No camera detected. Check the camera cable.") :
                                                                   _("The printer hasn’t reported a camera."));
}

void Window::printer_setup(bool printing)
{
    Form f(printing ? _("Send to Printer") : _("LAN Printers"), printing ? 410 : 495);
    f.group(_("Local network"),
            _("On the printer, turn on Settings → Network → LAN Mode. This disconnects Anycubic cloud services. Use a trusted network."));
    link_row(f, _("Find Printers"), _("Look for nearby printers on this network"), "printer-network-symbolic",
             [this, printing, dialog = f.dialog] {
                 adw_dialog_close(dialog);
                 check_printers(printing ? PrinterPurpose::Print : PrinterPurpose::Status, true);
             });
    f.group(_("Connect by IP"), _("For several printers, separate their addresses with spaces."));
    auto hosts = f.text(_("Printer IP addresses"), printer_addresses);
    gtk_editable_set_max_width_chars(GTK_EDITABLE(hosts), 30);
    if (!printing) {
        f.group("");
        link_row(f, _("Print History"), _("Jobs accepted from this computer"), "document-open-recent-symbolic", [this] { print_history(); });
    }
    auto next = gtk_button_new_with_label(_("Check"));
    gtk_widget_add_css_class(next, "suggested-action");
    adw_header_bar_pack_end(f.header, next);
    adw_dialog_set_default_widget(f.dialog, next);
    auto update = [=] { gtk_widget_set_sensitive(next, !content(hosts).empty()); };
    changed(hosts, "text", update);
    update();
    clicked(next, [=] {
        try {
            auto input = normalized(content(hosts));
            if (input.empty())
                throw std::runtime_error(_("Enter a local printer address."));
            printer_addresses = input;
            adw_dialog_close(f.dialog);
            check_printers(printing ? PrinterPurpose::Print : PrinterPurpose::Status, false);
        } catch (const std::exception& e) {
            info(_("Check the Address"), e.what());
        }
    });
    f.show(window());
}

// Dialog transitions overlap during the libadwaita closing animation. Only
// the current owner may release a session, never an outgoing chooser/review.
void Window::own_printer_dialog(AdwDialog* dialog)
{
    printer_dialog = dialog;
    fired(dialog, "closed", [this, dialog] {
        if (printer_dialog == dialog) {
            printer_dialog  = nullptr;
            request_control = {};
            if (printers.monitor)
                printers.monitor->detach();
            else
                printers.release();
        }
    });
}

void Window::leave_printer_dialog()
{
    auto dialog     = printer_dialog;
    printer_dialog  = nullptr;
    request_control = {};
    if (printers.monitor)
        printers.monitor.reset();
    else
        printers.service->unwatch();
    sync_monitor();
    adw_dialog_close(dialog);
}

void Window::begin_printer_job(const char* status)
{
    busy = true;
    refresh();
    gtk_label_set_text(GTK_LABEL(get("summary")), status);
}

void Window::finish_printer_job(Action finish)
{
    busy = false;
    refresh();
    try {
        finish();
    } catch (const std::exception& e) {
        printers.release();
        info(_("Could Not Complete the Operation"), e.what());
    }
    if (closing && gtk_window_get_application(window())) {
        closing = false;
        gtk_window_close(window());
    }
}

void Window::probe_printers(std::optional<std::string> hosts, Lan::Completion<Lan::Reports> done, Grant owner)
{
    bool discover = !hosts;
    printers.check(
        std::move(hosts), [this, done = std::move(done)](auto reply) { finish_printer_job([&] { done(std::move(reply)); }); },
        std::move(owner));
    // Busy and initialization failures may complete synchronously.
    if (printers.checking())
        begin_printer_job(discover ? _("Finding printers…") : _("Checking LAN printers…"));
}

void Window::check_printers(PrinterPurpose purpose, bool discover, std::string address)
{
    if (busy)
        return;
    auto hosts = discover ? std::nullopt : std::optional{address.empty() ? printer_addresses : address};
    probe_printers(hosts, [this, purpose, discover, output = result](auto reply) mutable {
        const bool printing = purpose == PrinterPurpose::Print;
        if (closing || (purpose == PrinterPurpose::Monitor && !gtk_widget_get_visible(widget("printer-popover")))) {
            printers.release();
            return;
        }
        if (auto error = std::get_if<Lan::Problem>(&reply)) {
            if (purpose == PrinterPurpose::Monitor)
                gtk_menu_button_popdown(GTK_MENU_BUTTON(get("printer-button")));
            if (error->reason != Lan::Error::Cancelled)
                throw std::runtime_error(message(*error));
            return;
        }
        const auto& reports = std::get<Lan::Reports>(reply);
        if (printing && (!output || output != result))
            throw std::runtime_error(_("Slice again before sending."));
        auto available = [&](const Report& r) {
            return r.status != Status::Unavailable && r.status != Status::Cloud &&
                   (!printing || r.matches(profiles->machine(project()).model));
        };
        if (purpose == PrinterPurpose::Monitor && (reports.size() != 1 || !reports.front().supported || !available(reports.front()))) {
            gtk_menu_button_popdown(GTK_MENU_BUTTON(get("printer-button")));
            purpose = PrinterPurpose::Status;
        }
        if (reports.empty()) {
            printer_setup(printing);
            info(_("No Printers Found"), _("Check LAN mode and enter the IP address shown on the printer."));
            return;
        }
        auto select = [this, purpose, discover](const Report& report) {
            printers.service->select(report.device);
            if (discover)
                printer_addresses = normalized(report.device.address);
            last_printer       = {normalized(report.device.address), report.supported ? report.device.fingerprint : ""};
            last_printer_model = report.model;
            enable("printer-status", true);
            try {
                store_text(setup_file.parent_path() / "last-printer", last_printer.address);
                store_text(setup_file.parent_path() / "printers", printer_addresses);
            } catch (const std::exception& e) {
                toast(e.what());
            }
            if (purpose == PrinterPurpose::Print)
                review_print(report);
            else if (purpose == PrinterPurpose::Monitor) {
                monitor_printer(report);
                printers.monitor->show_popover(true);
            } else
                show_printer(report);
        };
        if (reports.size() == 1 && available(reports.front())) {
            select(reports.front());
            return;
        }
        Form f(_("Choose Printer"), 420);
        own_printer_dialog(f.dialog);
        f.group(_("Printers on this network"), printing ?
                                                   _("Choose a printer that matches this plate.") + std::string("\n") + project().machine :
                                                   _("If a printer does not respond, check LAN mode and its IP address."));
        for (auto& r : reports) {
            auto description = PrinterSummary(r).state;
            if (!r.name.empty() && !r.model.empty() && r.name != r.model)
                description = r.model + "  ·  " + description;
            auto row = link_row(f, name_for(r), description, "printer-network-symbolic", [=] {
                if (printer_dialog != f.dialog)
                    return;
                leave_printer_dialog();
                try {
                    select(r);
                } catch (const std::exception& e) {
                    printers.release();
                    info(_("Check Printer"), e.what());
                }
            });
            gtk_widget_set_sensitive(row, available(r));
        }
        f.group("");
        link_row(f, _("Change Addresses"), "", "network-wired-symbolic", [=] {
            adw_dialog_close(f.dialog);
            printer_setup(printing);
        });
        f.show(window());
    });
}

Lan::PrintRequest Window::print_request(const Report& report) const
{
    auto  output  = result;
    auto& machine = profiles->machine(project());
    if (!output || output->machine != machine.name || !machine.supports_lan_printing())
        throw std::runtime_error(_("Slice again before sending."));
    if (!report.matches(machine.model))
        throw std::runtime_error(_("Choose a printer that matches this plate.") + std::string("\n") + machine.name);
    Lan::PrintRequest command;
    command.device  = report.device;
    command.profile = {machine.name, machine.model, machine.nozzle};
    command.gcode   = std::shared_ptr<const std::string>(output, &output->gcode);
    auto& paints    = command.paints;
    try {
        paints = Lan::slice_paints(*command.gcode);
    } catch (const Lan::Problem& e) {
        if (e.reason == Lan::Error::Filament)
            throw std::runtime_error(
                _("LAN printing supports one external spool or up to four slots on the first ACE. Use USB for other jobs."));
        throw std::runtime_error(_("No filament information in this slice. Export G-code for USB printing."));
    }
    if (paints.size() > 1) {
        size_t compatible = 0;
        for (auto& slot : report.slots)
            if (slot.box == 0 && slot.material == "PLA" && slot.color != "")
                ++compatible;
        if (compatible < paints.size())
            throw std::runtime_error(_("Load one PLA spool for each color in the first ACE, then check the printer again."));
    }
    return command;
}

void Window::review_print(const Report& report, std::shared_ptr<PrintReview> review)
{
    auto output     = result;
    auto generation = history.generation();
    auto document   = history.document_id();
    auto plate      = project().plate().id;
    if (!report.matches(profiles->machine(project()).model)) {
        printers.release();
        info(_("Printer Mismatch"), name_for(report) + "\n" + _("Choose a printer that matches this plate.") + "\n" + project().machine);
        return;
    }
    if (report.status != Status::Idle || report.error) {
        show_printer(report);
        toast(_("The printer must be idle before you can send this plate."));
        return;
    }
    auto        command = print_request(report);
    const auto& paints  = command.paints;
    Form        f(_("Review Print"), paints.size() == 1 ? 580 : 690);
    own_printer_dialog(f.dialog);
    f.group(name_for(report), report.model + "  ·  " + _("Idle") + "  ·  " + _("Local network"));
    f.detail(project().plate().name,
             output->duration + "  ·  " + output->grams + " g  ·  " + std::to_string(output->layers.size()) + _(" layers"));
    f.detail(project().machine, project().plate().bed_type + "  ·  " + project().process.substr(0, project().process.find(" @")));
    if (!output->warning.empty())
        f.detail(_("Slicing warning"), output->warning);
    f.group(_("Filament source"), _("Match each color to a loaded spool. Only slots with the correct material are listed."));
    struct Choice
    {
        GtkWidget*                             row;
        std::vector<std::optional<Lan::Spool>> slots;
    };
    std::vector<Choice> choices;
    std::set<unsigned>  suggested;
    for (auto& paint : paints) {
        unsigned                               index    = paint.index;
        auto                                   color    = paint.color;
        auto                                   material = paint.material;
        auto                                   id       = project().material(index + 1);
        std::vector<std::string>               labels{_("Choose a spool")};
        std::vector<std::optional<Lan::Spool>> slots{std::nullopt};
        unsigned                               initial = 0;
        for (auto& slot : report.slots) {
            if (slot.box != 0 || slot.material != material || slot.color == "" || material == "TPU")
                continue;
            if (slot.color == color && !initial && suggested.insert(slot.index).second)
                initial = slots.size();
            labels.push_back(slot_label(slot));
            slots.push_back(slot);
        }
        if (paints.size() == 1) {
            labels.push_back(_("External spool"));
            slots.push_back(std::nullopt);
            if (slots.size() == 2 && report.slots.empty())
                initial = 1;
        }
        auto row = f.choice(_("Slot ") + std::to_string(index + 1) + "  ·  " + id.substr(0, id.find(" @")) + "  ·  " + color, labels,
                            initial);
        swatch(row, color);
        choices.push_back({row, slots});
    }
    auto duplicate = f.detail(_("Choose different spools"), _("Each filament needs its own ACE slot."));
    gtk_widget_add_css_class(duplicate, "warning");
    f.group(_("Before starting"), _("The printer will download this plate and start heating. Stay nearby to check the first layer."));
    auto ready = f.toggle(_("Bed clear, nozzle and spools checked"), false);
    auto next  = gtk_button_new_with_label(_("Start Print"));
    adw_header_bar_pack_end(f.header, next);
    gtk_widget_add_css_class(next, "suggested-action");
    auto update = [=] {
        std::set<unsigned> used;
        bool               valid = active(ready), repeated = false;
        for (auto& choice : choices) {
            auto& target = choice.slots.at(index_of(choice.row));
            if (index_of(choice.row) == 0)
                valid = false;
            if (target && !used.insert(target->index).second)
                repeated = true;
        }
        gtk_widget_set_visible(duplicate, repeated);
        gtk_widget_set_sensitive(next, valid && !repeated);
    };
    for (auto& choice : choices)
        changed(choice.row, "selected", update);
    changed(ready, "active", update);
    update();
    using State = PrintReview::State;
    if (review) {
        review->state = State::Pending;
        fired(f.dialog, "closed", [review] {
            if (review->state == State::Pending)
                review->state = State::Dismissed;
        });
    }
    clicked(next, [=]() mutable {
        if (busy || printer_dialog != f.dialog || !active(ready) || !gtk_widget_is_sensitive(next))
            return;
        if (output != result || document != history.document_id() || generation != history.generation() || plate != project().plate().id ||
            (review && (!review->grant->active || review->state != State::Pending))) {
            if (review)
                review->state = State::Invalidated;
            adw_dialog_close(f.dialog);
            toast(_("Print review expired. Check the plate and printer again."));
            return;
        }
        gtk_widget_set_sensitive(next, false);
        for (auto& choice : choices)
            command.targets.push_back(choice.slots.at(index_of(choice.row)));
        leave_printer_dialog();
        send_print(std::move(command), review);
    });
    f.show(window());
}

void Window::send_print(Lan::PrintRequest request, std::shared_ptr<PrintReview> review)
{
    // Any attempt uses up the bed clearance, even if the outcome is uncertain.
    ++printers.start_attempts;
    if (review)
        review->state = PrintReview::State::Transferring;
    begin_printer_job(_("Checking printer and sending plate…"));
    auto update = [this](int percent) {
        std::string text = percent == 100 ? _("Waiting for the printer to start…") : _("Sending plate… ") + std::to_string(percent) + "%";
        gtk_label_set_text(GTK_LABEL(get("summary")), text.c_str());
    };
    printers.service->execute(std::move(request), update, [this, review](auto reply) {
        finish_printer_job([&] {
            using State = PrintReview::State;
            if (auto error = std::get_if<Lan::Problem>(&reply)) {
                if (review) {
                    switch (error->reason) {
                    case Lan::Error::Uncertain: review->state = State::Unconfirmed; break;
                    case Lan::Error::Refused: review->state = State::Refused; break;
                    case Lan::Error::Cancelled: review->state = State::Cancelled; break;
                    case Lan::Error::Changed:
                    case Lan::Error::Filament:
                    case Lan::Error::Slice: review->state = State::Invalidated; break;
                    default: review->state = State::Unavailable; break;
                    }
                }
                throw std::runtime_error(message(*error));
            }
            if (review)
                review->state = State::Accepted;
            auto& report = std::get<Report>(reply);
            try {
                auto path                = setup_file.parent_path() / "lan-history.json";
                auto records             = history_at(path);
                g_autoptr(GDateTime) now = g_date_time_new_now_local();
                g_autofree char* date    = g_date_time_format(now, "%Y-%m-%d %H:%M");
                records.insert(records.begin(), Json{{"date", date},
                                                     {"printer", report.name},
                                                     {"job", report.job},
                                                     {"plate", project().plate().name},
                                                     {"profile", project().machine}});
                if (records.size() > 30)
                    records.erase(30);
                store_text(path, records.dump());
            } catch (const std::exception&) {
                toast(_("Print accepted. Could not save local history."));
            }
            show_printer(report);
        });
    });
}

void Window::print_history()
{
    auto records = history_at(setup_file.parent_path() / "lan-history.json");
    Form f(_("Print History"), 480);
    f.group(_("Accepted jobs"), _("The last 30 starts from this computer. Check the printer for completion."));
    if (records.empty())
        f.detail(_("No local prints yet"), _("Choose Print in Preview to send a plate."));
    for (auto& record : records) {
        if (!record.is_object())
            continue;
        f.detail(record.value("plate", "") + "  ·  " + record.value("date", ""),
                 record.value("printer", "") + "  ·  " + record.value("job", "") + "\n" + record.value("profile", ""));
    }
    f.show(window());
}

void Window::show_printer(const Report& data)
{
    printers.take_over();
    auto        report = std::make_shared<Report>(data);
    const auto& r      = data;
    Form        f(_("Printer Status"), 630);
    own_printer_dialog(f.dialog);
    auto refresh = gtk_button_new_from_icon_name("view-refresh-symbolic");
    gtk_widget_set_tooltip_text(refresh, _("Refresh Reports"));
    adw_header_bar_pack_start(f.header, refresh);
    clicked(refresh, [=] {
        if (printer_dialog != f.dialog || busy)
            return;
        leave_printer_dialog();
        check_printers(PrinterPurpose::Status, false, report->device.address);
    });
    f.group(name_for(r), r.model + "  ·  " + r.firmware);
    auto state = f.detail("", "");
    auto bar   = gtk_progress_bar_new();
    gtk_widget_set_margin_top(bar, 8);
    adw_preferences_group_add(f.section, bar);
    auto progress    = f.detail(_("Progress"), "");
    auto temperature = f.detail(_("Nozzle and bed"), "");
    auto last        = f.detail(_("Last job"), "");
    auto actions     = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(actions, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(actions, 12);
    auto pause = gtk_button_new();
    auto stop  = gtk_button_new_with_label(_("Stop Print…"));
    gtk_widget_add_css_class(stop, "destructive-action");
    gtk_box_append(GTK_BOX(actions), pause);
    gtk_box_append(GTK_BOX(actions), stop);
    adw_preferences_group_add(f.section, actions);
    GtkWidget *camera = nullptr, *light = nullptr;
    if (r.supported) {
        monitor_printer(r);
        f.group("");
        camera = f.detail(_("Printer Camera"), "");
        adw_action_row_add_prefix(ADW_ACTION_ROW(camera), gtk_image_new_from_icon_name("camera-video-symbolic"));
        auto indicator = gtk_image_new_from_icon_name("window-new-symbolic");
        adw_action_row_add_suffix(ADW_ACTION_ROW(camera), indicator);
        g_object_bind_property(camera, "activatable", indicator, "visible", G_BINDING_SYNC_CREATE);
        light = f.toggle(_("Camera Light"), false);
        adw_action_row_add_prefix(ADW_ACTION_ROW(light), gtk_image_new_from_icon_name("display-brightness-symbolic"));
    }
    auto                                            slots = r.slots;
    std::vector<std::pair<GtkWidget*, std::string>> mappings;
    if (!slots.empty())
        f.group(_("Loaded spools"), _("Apply reported colors to the project. This will require a new slice."));
    for (auto& slot : slots) {
        auto    color = slot.color;
        GdkRGBA parsed{};
        if (!profiles->supports_slots(project()) || slot.material != "PLA" || color.size() != 7 || !gdk_rgba_parse(&parsed, color.c_str())) {
            swatch(f.detail(_("Reported spool"), slot_label(slot)), color);
            continue;
        }
        auto row = f.choice(slot_label(slot), {_("Keep project colors"), _("Slot 1"), _("Slot 2"), _("Slot 3"), _("Slot 4"), _("Slot 5"),
                                               _("Slot 6"), _("Slot 7"), _("Slot 8")});
        swatch(row, color);
        mappings.push_back({row, color});
    }
    GtkWidget* apply_colors = nullptr;
    if (!mappings.empty()) {
        apply_colors = gtk_button_new_with_label(_("Apply Colors"));
        gtk_widget_set_halign(apply_colors, GTK_ALIGN_END);
        gtk_widget_set_margin_top(apply_colors, 12);
        adw_preferences_group_add(f.section, apply_colors);
        auto enable_apply = [=] {
            bool edited = false;
            for (auto& choice : mappings)
                edited |= index_of(choice.first) != 0;
            gtk_widget_set_sensitive(apply_colors, edited && report->slots == slots);
        };
        for (auto& choice : mappings)
            changed(choice.first, "selected", enable_apply);
        enable_apply();
    }
    auto update = [=](const Report& current) {
        *report = current;
        PrinterSummary summary(current);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(state), summary.state.c_str());
        adw_action_row_set_subtitle(ADW_ACTION_ROW(state), current.job.c_str());
        bool active_job = PrinterSummary::printing(current);
        gtk_widget_set_visible(actions, active_job && current.supported && !current.task.empty());
        gtk_button_set_label(GTK_BUTTON(pause), current.status == Status::Paused ? _("Resume…") : _("Pause…"));
        gtk_widget_set_visible(bar, !summary.percent.empty());
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar), summary.fraction);
        gtk_widget_set_visible(progress, !summary.details.empty());
        adw_action_row_set_subtitle(ADW_ACTION_ROW(progress), summary.details.c_str());
        adw_action_row_set_subtitle(ADW_ACTION_ROW(temperature), (summary.nozzle + "  ·  " + summary.bed).c_str());
        gtk_widget_set_visible(last, !current.previous.empty());
        adw_action_row_set_subtitle(ADW_ACTION_ROW(last), (current.previous + "  " + current.previous_state).c_str());
        if (current.slots != slots) {
            if (apply_colors)
                gtk_widget_set_sensitive(apply_colors, false);
            for (auto& choice : mappings)
                gtk_widget_set_sensitive(choice.first, false);
            adw_preferences_group_set_description(f.section, _("Spools changed. Refresh to see the new assignments."));
        }
    };
    update(r);
    if (apply_colors)
        clicked(apply_colors, [=] {
            try {
                if (report->slots != slots)
                    throw std::runtime_error(_("Spools changed. Refresh to see the new assignments."));
                auto               p = project();
                std::set<unsigned> used;
                for (auto& [row, color] : mappings) {
                    auto id = index_of(row);
                    if (!id)
                        continue;
                    if (!used.insert(id).second)
                        throw std::runtime_error(_("Assign each color to a different project slot."));
                    p.colors[id] = color;
                }
                if (!used.empty()) {
                    profiles->validate(p);
                    edit(std::move(p));
                    adw_dialog_close(f.dialog);
                }
            } catch (const std::exception& e) {
                info(_("Check Your Choices"), e.what());
            }
        });
    auto disconnected = [=] {
        report->task.clear();
        report->slots.clear();
        if (apply_colors)
            gtk_widget_set_sensitive(apply_colors, false);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(state), _("Connection Lost"));
        adw_action_row_set_subtitle(ADW_ACTION_ROW(state), _("Refresh to reconnect."));
        for (auto w : {actions, progress, temperature, bar})
            gtk_widget_set_visible(w, false);
        for (auto& choice : mappings)
            gtk_widget_set_sensitive(choice.first, false);
    };
    auto controls = [=](Lan::Action action, Grant grant) {
        if (printer_dialog != f.dialog || !printers.matches(report->device) || printers.monitor->controlling() || report->task.empty())
            return;
        const auto   status     = report->status;
        bool         paused     = status == Status::Paused;
        bool         stopping   = action == Lan::Action::Stop;
        auto         generation = printers.monitor->job_generation();
        Lan::Control command{report->device, report->task, action};
        auto         title = stopping ? _("Stop This Print?") : paused ? _("Resume This Print?") : _("Pause This Print?");
        auto         label = stopping ? _("Stop Print") : paused ? _("Resume") : _("Pause");
        confirm(
            window(), title, name_for(*report) + "\n" + report->job, label,
            [=] {
                if ((grant && !grant->active) || busy || printer_dialog != f.dialog || !printers.matches(command.device) ||
                    generation != printers.monitor->job_generation() || command.task.empty() || command.task != report->task ||
                    status != report->status) {
                    info(_("Check Printer"), _("The printer or the active job changed. Check the printer again."));
                    return;
                }
                // Keep the dialog in place while the worker checks and confirms the command.
                adw_dialog_set_can_close(f.dialog, false);
                gtk_widget_set_sensitive(f.page, false);
                gtk_widget_set_sensitive(refresh, false);
                printers.monitor->controlling(true);
                adw_preferences_row_set_title(ADW_PREFERENCES_ROW(state), _("Waiting for printer…"));
                printers.service->execute(command, {}, [=](auto reply) {
                    if (printer_dialog != f.dialog)
                        return;
                    adw_dialog_set_can_close(f.dialog, true);
                    gtk_widget_set_sensitive(f.page, true);
                    gtk_widget_set_sensitive(refresh, true);
                    if (auto error = std::get_if<Lan::Problem>(&reply)) {
                        // A refusal is distinct from losing contact. Discard stale controls.
                        leave_printer_dialog();
                        info(_("Check Printer"), message(*error));
                        return;
                    }
                    printers.monitor->controlling(false);
                    printers.monitor->receive(std::get<Report>(reply));
                });
            },
            stopping);
    };
    request_control = controls;
    clicked(pause, [=] { controls(report->status == Status::Paused ? Lan::Action::Resume : Lan::Action::Pause, {}); });
    clicked(stop, [=] { controls(Lan::Action::Stop, {}); });
    if (r.supported)
        printers.monitor->attach(camera, light, update, disconnected);
    f.show(window());
}
} // namespace SlicerKlein::Gnome
