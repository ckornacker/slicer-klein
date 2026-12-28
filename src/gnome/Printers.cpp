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

bool reachable(const Report& report)
{
    return report.status != Status::Unavailable && report.status != Status::Cloud && !report.device.fingerprint.empty();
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
        show_monitor();
        if (!printers.monitor && !last_printer.address.empty())
            check_printers(last_printer.address, last_printer);
    });
    action("printers", nullptr, [this] { printer_setup(); });
    action("print", "<Control>p", [this] {
        if (!printers.live() || !printers.monitor->local() || !printers.monitor->current().matches(profiles->machine(project()).model)) {
            gtk_menu_button_popup(GTK_MENU_BUTTON(get("printer-button")));
            return;
        }
        review_print(printers.monitor->current());
    });
}

void Window::bind_monitor()
{
    auto selector = GTK_MENU_BUTTON(get("printer-button"));
    auto status   = ADW_SPLIT_BUTTON(get("monitor-status"));
    changed(get("printer-selector"), "visible", [this] {
        if (gtk_widget_get_visible(widget("printer-selector")))
            list_printers();
    });
    clicked(widget("printer-find"), [this, selector] {
        gtk_menu_button_popdown(selector);
        check_printers(std::nullopt);
    });
    clicked(widget("printer-setup"), [this, selector] {
        gtk_menu_button_popdown(selector);
        g_action_group_activate_action(G_ACTION_GROUP(window()), "printers", nullptr);
    });

    gtk_accessible_update_property(GTK_ACCESSIBLE(get("monitor-camera")), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Printer Camera"), -1);
    auto close = [status] { adw_split_button_popdown(status); };
    clicked(widget("printer-close"), close);
    clicked(widget("monitor-status"), [this] { show_monitor(); });
    clicked(widget("printer-reconnect"), [this, close] {
        close();
        auto device = printers.monitor && printers.monitor->local() ? printers.monitor->current().device : last_printer;
        if (!device.address.empty())
            check_printers(device.address, device);
    });
    clicked(widget("printer-history"), [this, close] {
        close();
        print_history();
    });
    clicked(widget("printer-spools"), [this] {
        if (!busy && printers.live() && printers.monitor->local())
            loaded_spools();
    });
    clicked(widget("monitor-camera"), [this, close] {
        close();
        if (printers.live() && printers.monitor->local())
            printers.monitor->open_camera();
    });
    clicked(widget("printer-disconnect"), [this, close] {
        close();
        if (!busy && !printer_dialog && printers.monitor && printers.monitor->local()) {
            printers.release();
            sync_monitor();
        }
    });
}

void Window::show_monitor()
{
    if (!busy && printers.live() && printers.monitor->local() && PrinterSummary::printing(printers.monitor->current()))
        print_controls();
    else
        adw_split_button_popup(ADW_SPLIT_BUTTON(get("monitor-status")));
}

void Window::monitor_printer(const Report& data)
{
    printers.take_over();
    if (!printers.monitor)
        printers.monitor = std::make_shared<PrinterMonitor>(*printers.service, window(), data);
    if (!printers.monitor->local())
        printers.monitor->bind_window([this] { sync_monitor(); });
}

void Window::sync_monitor()
{
    const auto&   monitor  = printers.monitor;
    const Report* selected = monitor && monitor->local() ? &monitor->current() : nullptr;
    bool          live     = selected && monitor->connected();
    bool          lost     = selected && monitor->connection_lost();
    auto          label    = [this](const char* id, const std::string& value) { gtk_label_set_text(GTK_LABEL(get(id)), value.c_str()); };
    auto          visible  = [this](const char* id, bool show) { gtk_widget_set_visible(widget(id), show); };
    auto          address  = selected ? selected->device.address : last_printer.address;
    auto          model    = selected ? selected->model : last_printer_model;
    auto          name     = selected ? selected->name : last_printer_name;
    if (name.empty())
        name = model.empty() ? address : model;
    label("printer-selection", name.empty() ? _("Printer") : name);
    gtk_label_set_ellipsize(GTK_LABEL(get("printer-selection")),
                            !address.empty() && name == address ? PANGO_ELLIPSIZE_START : PANGO_ELLIPSIZE_END);
    auto title = name;
    if (!model.empty() && model != name)
        title += "  ·  " + model;
    auto tip = title.empty() ? std::string(_("Choose Printer")) : title + (address == name ? "" : "\n" + address);
    gtk_widget_set_tooltip_text(widget("printer-button"), tip.c_str());
    gtk_widget_set_sensitive(widget("printer-button"), !busy);
    if (live)
        gtk_widget_add_css_class(widget("printer-icon"), "accent");
    else
        gtk_widget_remove_css_class(widget("printer-icon"), "accent");
    enable("printer-status", !busy && !address.empty());
    for (auto id : {"printer-spools", "printer-reconnect", "printer-disconnect", "printer-history"})
        gtk_widget_set_sensitive(widget(id), !busy);
    visible("printer-disconnect", live);
    visible("printer-reconnect", !live && !printers.checking() && !address.empty());
    visible("printer-spools", live && !selected->slots.empty());
    visible("printer-temperatures", live);
    visible("printer-separator", live);
    visible("printer-version", live && !selected->firmware.empty());
    label("printer-name", title.empty() ? _("No printer connected") : title);
    gtk_widget_set_tooltip_text(widget("printer-name"), tip.c_str());
    visible("printer-address", !address.empty() && address != name);
    label("printer-address", address);
    bool camera = live && selected->camera == Lan::CameraAvailability::Present;
    gtk_widget_set_sensitive(widget("monitor-camera"), camera);
    gtk_widget_set_tooltip_text(widget("monitor-camera"), !live  ? _("No printer connected") :
                                                          camera ? _("Show the camera window") :
                                                          selected->camera == Lan::CameraAvailability::Missing ?
                                                                   _("No camera detected. Check the camera cable.") :
                                                                   _("The printer hasn’t reported a camera."));
    if (!live) {
        visible("monitor-bar", false);
        visible("monitor-time", false);
        label("monitor-value", !printer_activity.empty() ? printer_activity :
                               lost                      ? _("Connection Lost") :
                               address.empty()           ? _("No printer") :
                                                           _("Offline"));
        gtk_widget_set_tooltip_text(widget("monitor-status"), printer_activity.empty() ? _("Printer Status") : printer_activity.c_str());
        return;
    }
    PrinterSummary summary(*selected);
    label("printer-firmware", selected->firmware);
    label("printer-nozzle", summary.nozzle);
    label("printer-bed", summary.bed);
    visible("monitor-bar", !summary.percent.empty());
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(get("monitor-bar")), summary.fraction);
    label("monitor-value", summary.value);
    label("monitor-time", summary.remaining.empty() ? "" : "·  " + summary.remaining);
    visible("monitor-time", !summary.remaining.empty());
    auto description = name + "\n" + summary.state;
    if (!summary.details.empty())
        description += "  ·  " + summary.details;
    if (PrinterSummary::printing(*selected))
        description += std::string("\n") + _("Print Controls");
    gtk_widget_set_tooltip_text(widget("monitor-status"), description.c_str());
}

void Window::printer_setup()
{
    Form f(_("Connect by IP"), 330);
    f.group(_("Local network"),
            _("On the printer, turn on Settings → Network → LAN Mode. This disconnects Anycubic cloud services. Use a trusted network."));
    f.group("", _("For several printers, separate their addresses with spaces."));
    auto hosts = f.text(_("Printer IP addresses"), printer_addresses);
    gtk_editable_set_max_width_chars(GTK_EDITABLE(hosts), 30);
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
            check_printers(input);
        } catch (const std::exception& e) {
            info(_("Check the Address"), e.what());
        }
    });
    f.show(window());
}

// Dialog transitions overlap during the libadwaita closing animation.
// Only the current owner may detach the monitor or release a session.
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
    adw_dialog_close(dialog);
}

void Window::begin_printer_job(const char* status)
{
    printer_activity = status;
    busy             = true;
    refresh();
}

void Window::finish_printer_job(Action finish)
{
    printer_activity.clear();
    busy = false;
    refresh();
    try {
        finish();
    } catch (const std::exception& e) {
        printers.release();
        sync_monitor();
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

// Discovery results are hints. Only the selected printer retains a session.
// Recheck the exact device when picking a row from a previous scan.
void Window::list_printers()
{
    auto list = GTK_LIST_BOX(get("printer-list"));
    gtk_list_box_remove_all(list);
    const auto&           model   = profiles->machine(project()).model;
    auto                  local   = printers.monitor && printers.monitor->local();
    auto                  current = local ? printers.monitor->current().device : last_printer;
    std::set<std::string> listed;
    auto                  add = [&](const Lan::Device& device, const std::string& title, const std::string& subtitle, bool available) {
        if (!listed.insert(device.address).second)
            return;
        auto row = ADW_ACTION_ROW(adw_action_row_new());
        adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), false);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title.c_str());
        adw_action_row_set_subtitle(row, subtitle.c_str());
        adw_action_row_set_title_lines(row, 1);
        adw_action_row_add_prefix(row, gtk_image_new_from_icon_name("printer-network-symbolic"));
        if (device.address == current.address && (device.fingerprint.empty() || current.fingerprint == device.fingerprint)) {
            auto mark = gtk_image_new_from_icon_name("object-select-symbolic");
            gtk_widget_add_css_class(mark, "accent");
            adw_action_row_add_suffix(row, mark);
        }
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), true);
        gtk_widget_set_sensitive(GTK_WIDGET(row), available);
        fired(row, "activated", [this, device, available] {
            if (busy || !available)
                return;
            gtk_menu_button_popdown(GTK_MENU_BUTTON(get("printer-button")));
            if (printers.matches(device) && printers.monitor->local())
                return;
            check_printers(device.address, device);
        });
        gtk_list_box_append(list, GTK_WIDGET(row));
    };
    auto offer = [&](const Report& r) {
        auto title     = r.name.empty() ? r.model : r.name;
        auto subtitle  = r.model.empty() || r.model == title ? r.device.address : r.model + "  ·  " + r.device.address;
        bool available = reachable(r) && r.matches(model);
        if (!available) {
            auto reason = reachable(r) ? std::string(_("Wrong model")) : PrinterSummary(r).state;
            subtitle    = title.empty() ? reason : subtitle + "\n" + reason;
        }
        add(r.device, title.empty() ? r.device.address : title, subtitle, available);
    };
    if (local)
        offer(printers.monitor->current());
    for (auto& r : printer_choices)
        offer(r);
    // Checking a single saved address must not hide the rest of the list.
    if (!current.address.empty())
        add(current, last_printer_name.empty() ? current.address : last_printer_name,
            last_printer_name.empty() ? last_printer_model : current.address, true);
    if (!printer_addresses.empty())
        for (auto& address : Lan::addresses(printer_addresses))
            add({address, {}}, address, "", true);
    gtk_widget_set_visible(widget("printer-scroll"), gtk_widget_get_first_child(GTK_WIDGET(list)) != nullptr);
}

void Window::check_printers(std::optional<std::string> hosts, Lan::Device expected)
{
    if (busy)
        return;
    bool discover = !hosts;
    probe_printers(hosts, [this, discover, expected](auto reply) {
        if (closing) {
            printers.release();
            return;
        }
        if (auto error = std::get_if<Lan::Problem>(&reply)) {
            adw_split_button_popdown(ADW_SPLIT_BUTTON(get("monitor-status")));
            if (error->reason != Lan::Error::Cancelled)
                throw std::runtime_error(message(*error));
            return;
        }
        auto& reports = std::get<Lan::Reports>(reply);
        if (expected.address.empty())
            printer_choices = reports;
        else if (reports.size() == 1 && reports.front().device.address == expected.address) {
            auto it = std::find_if(printer_choices.begin(), printer_choices.end(),
                                   [&](const Report& r) { return r.device.address == expected.address; });
            if (it != printer_choices.end())
                *it = reports.front();
            else
                printer_choices.push_back(reports.front());
        } else
            throw std::runtime_error(message({Lan::Error::Changed}));
        if (reports.empty()) {
            printers.release();
            info(_("No Printers Found"), _("Check LAN mode and enter the IP address shown on the printer."));
            return;
        }
        if (!discover && reports.size() == 1 && reachable(reports.front())) {
            const auto& report = reports.front();
            if (!expected.fingerprint.empty() && report.device.fingerprint != expected.fingerprint) {
                adw_split_button_popdown(ADW_SPLIT_BUTTON(get("monitor-status")));
                throw std::runtime_error(message({Lan::Error::Changed}));
            }
            // A profile edit may change the slice target during an existing job.
            // Reconnecting to that same printer still allows monitoring.
            bool reconnect = !expected.fingerprint.empty() && expected.fingerprint == last_printer.fingerprint &&
                             expected.address == last_printer.address;
            if (report.supported && (reconnect || report.matches(profiles->machine(project()).model))) {
                select_printer(report);
                return;
            }
        }
        printers.release();
        adw_split_button_popdown(ADW_SPLIT_BUTTON(get("monitor-status")));
        gtk_menu_button_popup(GTK_MENU_BUTTON(get("printer-button")));
    });
}

void Window::select_printer(const Report& report)
{
    printers.service->select(report.device);
    last_printer       = report.device;
    last_printer_name  = report.name;
    last_printer_model = report.model;
    if (printer_addresses.empty())
        printer_addresses = last_printer.address;
    try {
        store_text(setup_file.parent_path() / "last-printer", last_printer.address);
        store_text(setup_file.parent_path() / "printers", printer_addresses);
    } catch (const std::exception& e) {
        toast(e.what());
    }
    monitor_printer(report);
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
    auto expired = f.detail(_("Print review expired. Check the plate and printer again."), "");
    gtk_widget_add_css_class(expired, "warning");
    gtk_widget_set_visible(expired, false);
    auto update = [=] {
        std::set<unsigned> used;
        bool               valid = active(ready) && !gtk_widget_get_visible(expired), repeated = false;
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
    if (printers.monitor) {
        // A live toolbar can change during review. Never re-enable an expired
        // review if the printer later returns to its previous state.
        auto expire = [=] {
            gtk_widget_set_visible(expired, true);
            gtk_widget_set_sensitive(ready, false);
            gtk_widget_set_sensitive(next, false);
            if (review)
                review->state = State::Invalidated;
        };
        printers.monitor->attach(
            [expire, slots = report.slots, device = report.device](const Report& current) {
                if (current.status != Status::Idle || current.error || current.slots != slots || current.device.address != device.address ||
                    current.device.fingerprint != device.fingerprint)
                    expire();
            },
            expire);
    }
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
    if (printers.monitor) {
        printers.monitor->hand_off();
        printers.monitor.reset();
    }
    // Any attempt uses up the bed clearance, even if the outcome is uncertain.
    ++printers.start_attempts;
    if (review)
        review->state = PrintReview::State::Transferring;
    begin_printer_job(_("Checking printer and sending plate…"));
    auto update = [this](int percent) {
        printer_activity = percent == 100 ? _("Waiting for the printer to start…") : _("Sending plate… ") + std::to_string(percent) + "%";
        gtk_label_set_text(GTK_LABEL(get("monitor-value")), printer_activity.c_str());
        gtk_widget_set_tooltip_text(widget("monitor-status"), printer_activity.c_str());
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
            monitor_printer(report);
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
    if (!data.supported) {
        printers.release();
        info(_("Check Printer"), name_for(data) + "\n" + data.model + "  ·  " + PrinterSummary(data).state);
        return;
    }
    monitor_printer(data);
    adw_split_button_popup(ADW_SPLIT_BUTTON(get("monitor-status")));
}

void Window::loaded_spools()
{
    const auto& r = printers.monitor->current();
    monitor_printer(r);
    const auto slots = r.slots;
    Form       f(_("Loaded Spools"), 420);
    own_printer_dialog(f.dialog);
    f.group(name_for(r), slots.empty() ? _("No spools reported.") : "");
    std::vector<std::pair<GtkWidget*, std::string>> mappings;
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
    if (!mappings.empty()) {
        adw_preferences_group_set_description(f.section, _("Apply reported colors to the project. This will require a new slice."));
        auto apply_colors = gtk_button_new_with_label(_("Apply Colors"));
        gtk_widget_set_halign(apply_colors, GTK_ALIGN_END);
        gtk_widget_set_margin_top(apply_colors, 12);
        adw_preferences_group_add(f.section, apply_colors);
        auto enable_apply = [=] {
            bool edited = false;
            for (auto& choice : mappings)
                edited |= index_of(choice.first) != 0;
            gtk_widget_set_sensitive(apply_colors, edited && printers.live() && printers.monitor->current().slots == slots);
        };
        for (auto& choice : mappings)
            changed(choice.first, "selected", enable_apply);
        enable_apply();
        clicked(apply_colors, [=] {
            try {
                if (!printers.live() || printers.monitor->current().slots != slots)
                    throw std::runtime_error(_("Spools changed. Reopen Loaded Spools to see the new assignments."));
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
    }
    auto disable = [=](const char* reason) {
        gtk_widget_set_sensitive(GTK_WIDGET(f.section), false);
        adw_preferences_group_set_description(f.section, reason);
    };
    printers.monitor->attach(
        [=](const Report& current) {
            if (current.slots != slots)
                disable(_("Spools changed. Reopen Loaded Spools to see the new assignments."));
        },
        [=] { disable(_("Connection Lost")); });
    adw_split_button_popdown(ADW_SPLIT_BUTTON(get("monitor-status")));
    f.show(window());
}

void Window::print_controls()
{
    const auto& r = printers.monitor->current();
    monitor_printer(r);
    auto report = std::make_shared<Report>(r);
    Form f(_("Print Controls"), 320);
    own_printer_dialog(f.dialog);
    f.group(name_for(r));
    auto state = f.detail("", "");
    auto bar   = gtk_progress_bar_new();
    gtk_widget_set_margin_top(bar, 8);
    adw_preferences_group_add(f.section, bar);
    auto progress = f.detail(_("Progress"), "");
    auto actions  = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(actions, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(actions, 12);
    auto pause = gtk_button_new();
    auto stop  = gtk_button_new_with_label(_("Stop Print…"));
    gtk_widget_add_css_class(stop, "destructive-action");
    gtk_box_append(GTK_BOX(actions), pause);
    gtk_box_append(GTK_BOX(actions), stop);
    adw_preferences_group_add(f.section, actions);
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
    };
    update(r);
    auto disconnected = [=] {
        report->task.clear();
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(state), _("Connection Lost"));
        adw_action_row_set_subtitle(ADW_ACTION_ROW(state), _("Choose Reconnect in the bottom-right status menu."));
        for (auto w : {actions, progress, bar})
            gtk_widget_set_visible(w, false);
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
                printers.monitor->controlling(true);
                adw_preferences_row_set_title(ADW_PREFERENCES_ROW(state), _("Waiting for printer…"));
                printers.service->execute(command, {}, [=](auto reply) {
                    if (printer_dialog != f.dialog)
                        return;
                    adw_dialog_set_can_close(f.dialog, true);
                    gtk_widget_set_sensitive(f.page, true);
                    if (auto error = std::get_if<Lan::Problem>(&reply)) {
                        // A refusal is distinct from losing contact. Discard stale controls.
                        leave_printer_dialog();
                        printers.release();
                        sync_monitor();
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
    printers.monitor->attach(update, disconnected);
    adw_split_button_popdown(ADW_SPLIT_BUTTON(get("monitor-status")));
    f.show(window());
}
} // namespace SlicerKlein::Gnome
