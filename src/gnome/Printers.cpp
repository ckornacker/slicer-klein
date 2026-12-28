#include "Forms.hpp"
#include "LanClient.hpp"
#include <algorithm>
#include <fstream>
#include <sstream>

namespace SlicerKlein::Gnome {
using namespace App;
using Lan::Json;
namespace {
std::string status_text(const Json& report)
{
    auto status = report.at("status").get<std::string>();
    if (report.value("reason", "") == "cloud")
        return _("LAN Mode is off");
    if (status == "unavailable")
        return _("No response");
    if (report.at("metrics").contains("error"))
        return _("Printer error ") + report.at("metrics").at("error").dump();
    if (status == "idle")
        return _("Idle");
    if (status == "printing")
        return _("Printing");
    if (status == "paused")
        return _("Paused");
    if (status == "busy")
        return _("Busy");
    return _("Unknown state");
}

std::string name_for(const Json& report)
{
    auto name = report.value("name", "");
    if (name.empty())
        name = report.value("model", "");
    return name.empty() ? report.value("address", "") : name + "  ·  " + report.at("address").get<std::string>();
}

std::string normalized(std::string text)
{
    std::replace(text.begin(), text.end(), ',', ' ');
    std::istringstream    input(text);
    std::string           address, list;
    std::set<std::string> seen;
    while (input >> address) {
        g_autoptr(GInetAddress) ip = g_inet_address_new_from_string(address.c_str());
        if (!ip || g_inet_address_get_family(ip) != G_SOCKET_FAMILY_IPV4 || !g_inet_address_get_is_site_local(ip))
            throw std::runtime_error(_("Enter private IPv4 addresses separated by spaces."));
        if (seen.insert(address).second)
            list += (list.empty() ? "" : " ") + address;
    }
    if (seen.size() > 16)
        throw std::runtime_error(_("Enter up to 16 local printer addresses."));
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

std::string paint_color(const Json& item)
{
    auto&            rgb  = item.at("paint_color");
    g_autofree char* text = g_strdup_printf("#%02X%02X%02X", rgb.at(0).get<unsigned>(), rgb.at(1).get<unsigned>(),
                                            rgb.at(2).get<unsigned>());
    return text;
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

std::string slot_label(const Json& slot)
{
    return "ACE " + std::to_string(slot.at("box").get<int>() + 1) + "  ·  " + _("Slot ") +
           std::to_string(slot.at("index").get<unsigned>() + 1) + "  ·  " + slot.at("material").get<std::string>() + "  " +
           slot.at("color").get<std::string>();
}

Json command_for(const Json& report, const char* op)
{
    return {{"op", op}, {"address", report.at("address")}, {"device", report.at("device")}, {"task", report.at("task")}};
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
    action("printers", nullptr, [this] { printer_setup(false); });
    action("print", "<Control>p", [this] { printer_setup(true); });
}

void Window::printer_setup(bool printing)
{
    Form f(printing ? _("Send to Printer") : _("LAN Printers"), printing ? 410 : 495);
    f.group(_("Local network"),
            _("On the printer, turn on Settings → Network → LAN Mode. This disconnects Anycubic cloud services. Use a trusted network."));
    link_row(f, _("Find Printers"), _("Look for nearby printers on this network"), "printer-network-symbolic",
             [this, printing, dialog = f.dialog] {
                 adw_dialog_close(dialog);
                 check_printers(printing, true);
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
            check_printers(printing, false);
        } catch (const std::exception& e) {
            info(_("Check the Address"), e.what());
        }
    });
    f.show(window());
}

void Window::check_printers(bool printing, bool discover)
{
    job(discover ? _("Finding printers…") : _("Checking LAN printers…"),
        [this, printing, discover, hosts = printer_addresses, output = result] {
            auto reports = Lan::request({{"op", discover ? "find" : "check"}, {"addresses", hosts}}).at("reports");
            return [this, reports, printing, discover, output] {
                if (printing && (!output || output != result))
                    throw std::runtime_error(_("Slice again before sending."));
                if (reports.empty()) {
                    printer_setup(printing);
                    info(_("No Printers Found"), _("Check LAN mode and enter the IP address shown on the printer."));
                    return;
                }
                if (!reports.is_array() || reports.size() > 16)
                    throw std::runtime_error(_("Invalid printer reports."));
                auto select = [this, printing, discover](const Json& report) {
                    auto host = normalized(report.at("address"));
                    if (discover)
                        printer_addresses = host;
                    store_text(setup_file.parent_path() / "printers", printer_addresses);
                    if (printing)
                        review_print(report.dump());
                    else
                        show_printer(report.dump());
                };
                if (reports.size() == 1 && reports.front().at("status") != "unavailable") {
                    select(reports.front());
                    return;
                }
                Form f(_("Choose Printer"), 420);
                f.group(_("Printers on this network"), _("If a printer does not respond, check LAN mode and its IP address."));
                for (auto& r : reports) {
                    auto row = link_row(f, name_for(r), status_text(r), "printer-network-symbolic", [=] {
                        try {
                            adw_dialog_close(f.dialog);
                            select(r);
                        } catch (const std::exception& e) {
                            info(_("Check Printer"), e.what());
                        }
                    });
                    gtk_widget_set_sensitive(row, r.at("status") != "unavailable");
                }
                f.group("");
                link_row(f, _("Change Addresses"), "", "network-wired-symbolic", [=] {
                    adw_dialog_close(f.dialog);
                    printer_setup(printing);
                });
                f.show(window());
            };
        });
}

void Window::review_print(const std::string& data, std::shared_ptr<Review> review)
{
    auto report     = Json::parse(data);
    auto output     = result;
    auto generation = history.generation();
    if (review)
        review->state = "unavailable";
    if (!output || output->machine != project().machine || profiles->machine(project()).model != "Anycubic Kobra 4")
        throw std::runtime_error(_("Slice again before sending."));
    if (!report.at("kobra").get<bool>()) {
        info(_("Printer Mismatch"), name_for(report) + "\n" + _("This plate requires an Anycubic Kobra 4."));
        return;
    }
    if (report.at("status") != "idle" || report.at("metrics").contains("error")) {
        show_printer(data);
        toast(_("The printer must be idle before you can send this plate."));
        return;
    }
    const auto&       gcode  = output->gcode;
    const std::string prefix = "; paint_info = ";
    auto              start  = gcode.find(prefix);
    if (start == gcode.npos || start > 131072)
        throw std::runtime_error(_("No filament information in this slice. Export G-code for USB printing."));
    start += prefix.size();
    auto paints = Json::parse(gcode.substr(start, gcode.find('\n', start) - start), nullptr, false);
    if (!paints.is_array() || paints.empty() || paints.size() > 4)
        throw std::runtime_error(
            _("LAN printing supports one external spool or up to four slots on the first ACE. Use USB for other jobs."));
    Json command       = command_for(report, "start");
    command["machine"] = output->machine;
    command["size"]    = gcode.size();
    command["paints"]  = paints;
    if (paints.size() > 1) {
        size_t compatible = 0;
        for (auto& slot : report.at("slots"))
            if (slot.at("box") == 0 && slot.at("material") == "PLA" && slot.at("color") != "")
                ++compatible;
        if (compatible < paints.size())
            throw std::runtime_error(_("Load one PLA spool for each color in the first ACE, then check the printer again."));
    }
    Form f(_("Review Print"), paints.size() == 1 ? 580 : 690);
    f.group(name_for(report), _("Idle  ·  Kobra 4  ·  Local network"));
    f.detail(project().plate().name,
             output->duration + "  ·  " + output->grams + " g  ·  " + std::to_string(output->layers.size()) + _(" layers"));
    f.detail(project().machine, project().plate().bed_type + "  ·  " + project().process.substr(0, project().process.find(" @")));
    if (!output->warning.empty())
        f.detail(_("Slicing warning"), output->warning);
    f.group(_("Filament source"), _("Match each color to a loaded spool. Only slots with the correct material are listed."));
    struct Choice
    {
        GtkWidget*        row;
        std::vector<Json> slots;
    };
    std::vector<Choice> choices;
    std::set<unsigned>  suggested;
    for (auto& paint : paints) {
        unsigned                 index    = paint.at("paint_index");
        auto                     color    = paint_color(paint);
        auto                     material = paint.at("material_type").get<std::string>();
        auto                     id       = project().material(index + 1);
        std::vector<std::string> labels{_("Choose a spool")};
        std::vector<Json>        slots{nullptr};
        unsigned                 initial = 0;
        for (auto& slot : report.at("slots")) {
            if (slot.at("box") != 0 || slot.at("material") != material || slot.at("color") == "" || material == "TPU")
                continue;
            if (slot.at("color") == color && !initial && suggested.insert(slot.at("index").get<unsigned>()).second)
                initial = slots.size();
            labels.push_back(slot_label(slot));
            slots.push_back(slot);
        }
        if (paints.size() == 1) {
            labels.push_back(_("External spool"));
            slots.push_back("external");
            if (slots.size() == 2 && report.at("slots").empty())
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
            if (target.is_null())
                valid = false;
            if (target.is_object() && !used.insert(target.at("index").get<unsigned>()).second)
                repeated = true;
        }
        gtk_widget_set_visible(duplicate, repeated);
        gtk_widget_set_sensitive(next, valid && !repeated);
    };
    for (auto& choice : choices)
        changed(choice.row, "selected", update);
    changed(ready, "active", update);
    update();
    if (review) {
        review->state = "pending";
        fired(f.dialog, "closed", [review] {
            if (std::string(review->state.load()) == "pending")
                review->state = "dismissed";
        });
    }
    clicked(next, [=]() mutable {
        if ((review && !review->active) || history.generation() != generation) {
            adw_dialog_close(f.dialog);
            toast(_("Slice again before sending."));
            return;
        }
        if (busy || output != result || !active(ready) || !gtk_widget_is_sensitive(next))
            return;
        gtk_widget_set_sensitive(next, false);
        for (auto& choice : choices)
            command["targets"].push_back(choice.slots.at(index_of(choice.row)));
        if (review)
            review->state = "transferring";
        adw_dialog_close(f.dialog);
        printer_command(command.dump(), output, review);
    });
    f.show(window());
}

void Window::printer_command(const std::string& command, std::shared_ptr<Result> output, std::shared_ptr<Review> review)
{
    auto transfer = std::make_shared<bool>(true);
    auto update   = [this, token = std::weak_ptr<bool>(transfer)](int percent) {
        auto apply = new Action([this, token, percent] {
            if (token.expired())
                return;
            std::string text = percent == 100 ? _("Waiting for the printer to start…") :
                                                  _("Sending plate… ") + std::to_string(percent) + "%";
            gtk_label_set_text(GTK_LABEL(get("summary")), text.c_str());
        });
        g_idle_add_full(
            G_PRIORITY_DEFAULT,
            [](gpointer data) -> gboolean {
                (*static_cast<Action*>(data))();
                return G_SOURCE_REMOVE;
            },
            apply, [](gpointer data) { delete static_cast<Action*>(data); });
    };
    job(output ? _("Checking printer and sending plate…") : _("Waiting for printer…"), [this, command, output, transfer, update, review] {
        Json report;
        try {
            report = Lan::request(Json::parse(command), output ? std::string_view(output->gcode) : std::string_view{}, update);
            if (review)
                review->state = "accepted";
        } catch (...) {
            if (review)
                review->state = "unconfirmed";
            throw;
        }
        return [this, report, output] {
            if (output) {
                try {
                    auto path                = setup_file.parent_path() / "lan-history.json";
                    auto records             = history_at(path);
                    g_autoptr(GDateTime) now = g_date_time_new_now_local();
                    g_autofree char* date    = g_date_time_format(now, "%Y-%m-%d %H:%M");
                    records.insert(records.begin(), Json{{"date", date},
                                                         {"printer", report.at("name")},
                                                         {"job", report.at("job")},
                                                         {"plate", project().plate().name},
                                                         {"profile", project().machine}});
                    if (records.size() > 30)
                        records.erase(30);
                    store_text(path, records.dump());
                } catch (const std::exception&) {
                    toast(_("Print accepted. Could not save local history."));
                }
            }
            show_printer(report.dump());
        };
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

namespace {
// The video dialog shares the monitor's connection. Some firmware accepts
// only one LAN client. Frames in flight are ignored after the dialog closes.
struct Camera
{
    Lan::CameraSwitch toggle;
    GtkWidget*        view   = nullptr;
    GtkWidget*        status = nullptr;

    AdwDialog* open(GtkWindow* parent)
    {
        auto dialog = adw_dialog_new();
        adw_dialog_set_title(dialog, _("Printer Camera"));
        adw_dialog_set_content_width(dialog, 680);
        adw_dialog_set_content_height(dialog, 440);
        auto toolbar = ADW_TOOLBAR_VIEW(adw_toolbar_view_new());
        adw_toolbar_view_add_top_bar(toolbar, adw_header_bar_new());
        view   = gtk_picture_new();
        status = gtk_label_new(_("Connecting to camera…"));
        gtk_label_set_wrap(GTK_LABEL(status), true);
        adw_toolbar_view_add_bottom_bar(toolbar, status);
        adw_toolbar_view_set_content(toolbar, view);
        adw_dialog_set_child(dialog, GTK_WIDGET(toolbar));
        adw_dialog_present(dialog, GTK_WIDGET(parent));
        if (!toggle || !toggle(true))
            unavailable();
        return dialog;
    }

    void unavailable()
    {
        if (!view)
            return;
        gtk_picture_set_paintable(GTK_PICTURE(view), nullptr);
        gtk_label_set_text(GTK_LABEL(status), _("Camera unavailable. Check the printer and your FFmpeg installation."));
        gtk_widget_set_visible(status, true);
    }

    void show(const Json& packet)
    {
        if (!view)
            return;
        if (!packet.contains("frame"))
            return unavailable();
        gsize size              = 0;
        auto& payload           = packet.at("frame").get_ref<const std::string&>();
        auto  pixels            = g_base64_decode(payload.c_str(), &size);
        g_autoptr(GBytes) bytes = g_bytes_new_take(pixels, size);
        if (size != 640 * 360 * 3)
            return unavailable();
        g_autoptr(GdkTexture) image = gdk_memory_texture_new(640, 360, GDK_MEMORY_R8G8B8, bytes, 640 * 3);
        gtk_picture_set_paintable(GTK_PICTURE(view), GDK_PAINTABLE(image));
        gtk_widget_set_visible(status, false);
    }
};
} // namespace

void Window::show_printer(const std::string& data, const std::string& requested)
{
    auto  report = std::make_shared<Json>(Json::parse(data));
    auto& r      = *report;
    Form  f(_("Printer Status"), 630);
    auto  refresh = gtk_button_new_from_icon_name("view-refresh-symbolic");
    gtk_widget_set_tooltip_text(refresh, _("Refresh Reports"));
    adw_header_bar_pack_start(f.header, refresh);
    clicked(refresh, [=] {
        Lan::stop_monitor(f.dialog);
        adw_dialog_close(f.dialog);
        check_printers(false, false);
    });
    f.group(name_for(r), r.value("model", "") + "  ·  " + r.value("firmware", ""));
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
    auto controls = [=](bool stopping) {
        auto current = *report;
        bool paused  = current.at("status") == "paused";
        auto command = command_for(current, stopping ? "stop" : paused ? "resume" : "pause");
        auto title   = stopping ? _("Stop This Print?") : paused ? _("Resume This Print?") : _("Pause This Print?");
        auto label   = stopping ? _("Stop Print") : paused ? _("Resume") : _("Pause");
        confirm(
            window(), title, name_for(current) + "\n" + current.value("job", ""), label,
            [=] {
                if (busy || current.at("task") != report->at("task")) {
                    info(_("Check Printer"), _("The printer or the active job changed. Check the printer again."));
                    return;
                }
                Lan::stop_monitor(f.dialog);
                adw_dialog_close(f.dialog);
                printer_command(command.dump());
            },
            stopping);
    };
    clicked(pause, [=] { controls(false); });
    clicked(stop, [=] { controls(true); });
    auto   video = std::make_shared<Camera>();
    Action open_camera;
    if (r.value("camera", false) && r.value("kobra", false)) {
        auto camera = gtk_button_new_from_icon_name("camera-video-symbolic");
        gtk_widget_set_tooltip_text(camera, _("Printer Camera"));
        adw_header_bar_pack_end(f.header, camera);
        open_camera = [=] {
            auto dialog = video->open(window());
            fired(dialog, "closed", [video] {
                video->view = video->status = nullptr;
                if (video->toggle)
                    video->toggle(false);
            });
        };
        clicked(camera, open_camera);
    }
    auto                                            slots = r.at("slots");
    std::vector<std::pair<GtkWidget*, std::string>> mappings;
    if (!slots.empty())
        f.group(_("Loaded spools"), _("Apply reported colors to the project. This will require a new slice."));
    for (auto& slot : slots) {
        auto    color = slot.at("color").get<std::string>();
        GdkRGBA parsed{};
        if (!profiles->supports_slots(project()) || slot.at("material") != "PLA" || color.size() != 7 ||
            !gdk_rgba_parse(&parsed, color.c_str())) {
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
            gtk_widget_set_sensitive(apply_colors, edited && report->at("slots") == slots);
        };
        for (auto& choice : mappings)
            changed(choice.first, "selected", enable_apply);
        enable_apply();
    }
    auto update = [=](const Json& current) {
        *report      = current;
        auto& stats  = current.at("metrics");
        auto  metric = [&](const char* key) { return stats.contains(key) ? decimal(stats.at(key).get<double>()) : "—"; };
        auto  label  = status_text(current);
        auto  job    = current.value("job", "");
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(state), label.c_str());
        adw_action_row_set_subtitle(ADW_ACTION_ROW(state), job.c_str());
        bool active_job = current.at("status") == "printing" || current.at("status") == "paused";
        gtk_widget_set_visible(actions, active_job && current.value("kobra", false) && !current.value("task", "").empty());
        gtk_button_set_label(GTK_BUTTON(pause), current.at("status") == "paused" ? _("Resume…") : _("Pause…"));
        gtk_widget_set_visible(bar, active_job && stats.contains("progress"));
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar), std::clamp(stats.value("progress", 0.) / 100, 0., 1.));
        gtk_widget_set_visible(progress, active_job);
        auto text = metric("progress") + "%  ·  " + _("Layer") + " " + metric("layer") + " / " + metric("total") + "  ·  " +
                    metric("minutes") + _(" min left");
        adw_action_row_set_subtitle(ADW_ACTION_ROW(progress), text.c_str());
        adw_action_row_set_subtitle(ADW_ACTION_ROW(temperature), (metric("nozzle") + " °C  ·  " + metric("bed") + " °C").c_str());
        gtk_widget_set_visible(last, !current.value("previous", "").empty());
        adw_action_row_set_subtitle(ADW_ACTION_ROW(last),
                                    (current.value("previous", "") + "  " + current.value("previous_state", "")).c_str());
        if (current.at("slots") != slots) {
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
                if (report->at("slots") != slots)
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
    f.show(window());
    if (r.value("kobra", false))
        video->toggle = Lan::monitor(
            f.dialog, command_for(r, "watch"),
            [=](const Json& packet) {
                if (packet.contains("frame") || packet.contains("camera_error"))
                    video->show(packet);
                else
                    update(packet);
            },
            [=] {
                video->toggle = {};
                video->unavailable();
                (*report)["task"]  = "";
                (*report)["slots"] = nullptr;
                if (apply_colors)
                    gtk_widget_set_sensitive(apply_colors, false);
                adw_preferences_row_set_title(ADW_PREFERENCES_ROW(state), _("Connection Lost"));
                adw_action_row_set_subtitle(ADW_ACTION_ROW(state), _("Refresh to reconnect."));
                for (auto w : {actions, progress, temperature, bar})
                    gtk_widget_set_visible(w, false);
                for (auto& choice : mappings)
                    gtk_widget_set_sensitive(choice.first, false);
            });
    if (requested == "camera" && open_camera)
        open_camera();
    if (requested == "stop" || requested == "pause" || requested == "resume")
        controls(requested == "stop");
}
} // namespace SlicerKlein::Gnome
