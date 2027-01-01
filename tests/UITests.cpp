// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "gnome/Session.hpp"
#include "MockPrinter.hpp"
#include "application/Process.hpp"
#include "application/Anycubic.hpp"
#include "application/Design.hpp"
#ifdef KLEIN_MCP
#include "mcp/Connection.hpp"
#include <future>
#include <nlohmann/json.hpp>
#endif
#include <iostream>
#include <fstream>
#include <stdexcept>

using namespace SlicerKlein;
using Gnome::Window;

#ifdef __APPLE__
extern "C" bool mac_toggle_fullscreen(GtkWindow* win, GtkWidget* button, bool enter);
extern "C" bool mac_menu_item(GdkSurface* surface, const char* menu, const char* label, const char* key, bool activate);
extern "C" bool mac_folder_picker();
extern "C" bool mac_app_picker();
extern "C" void mac_select_application(const char* path);
extern "C" bool mac_in_folder(const char* path);
extern "C" void mac_set_folder(const char* path);
extern "C" void mac_finish_picker(bool accept);
#endif

namespace {
void require(bool ok, const std::string& message)
{
    if (!ok)
        throw std::runtime_error(message);
}

void check_bundle(const App::fs::path& contents)
{
    auto resources = contents / "Resources";
    require(g_strcmp0(g_getenv("XDG_DATA_DIRS"), resources.c_str()) == 0, "Incorrect bundle data directory");
    require(g_strcmp0(g_getenv("GIO_MODULE_DIR"), (contents / "PlugIns").c_str()) == 0, "Incorrect GIO module directory");
    require(g_tls_backend_supports_tls(g_tls_backend_get_default()), "Missing TLS module");
    auto source = g_settings_schema_source_get_default();
    require(source, "Missing settings schemas");
    g_autoptr(GSettingsSchema) schema = g_settings_schema_source_lookup(source, "org.gtk.gtk4.Settings.FileChooser", true);
    require(schema, "Missing file chooser schema");
    auto theme = gtk_icon_theme_get_for_display(gdk_display_get_default());
    require(gtk_icon_theme_has_icon(theme, "document-open-symbolic"), "Missing Adwaita icon");
    g_autoptr(GError) error = nullptr;
    g_autoptr(GdkPixbuf)
        icon = gdk_pixbuf_new_from_resource("/io/github/ckornacker/SlicerKlein/icons/scalable/apps/io.github.ckornacker.SlicerKlein.svg",
                                            &error);
    require(icon, error ? error->message : "Cannot load SVG icon");
}

void pump(int ms)
{
    auto end = g_get_monotonic_time() + ms * 1000;
    do {
        g_main_context_iteration(nullptr, false);
        g_usleep(1000);
    } while (g_get_monotonic_time() < end);
}

void wait(Window& w)
{
    for (int i = 0; i < 1200 && w.working(); ++i)
        pump(40);
    require(!w.working(), "Job timed out");
    pump(350);
}

// Prefer this to a longer fixed delay. Button activation and dialog transitions
// take much longer on a busy machine. The caller still checks the result.
template<class Condition> bool wait_until(Condition ready)
{
    for (int i = 0; i < 500 && !ready(); ++i)
        pump(20);
    return ready();
}

GdkTexture* snapshot_widget(GtkWidget* widget, const std::string& name)
{
    g_autoptr(GdkPaintable) paintable = gtk_widget_paintable_new(widget);
    // A dialog transition can temporarily unmap the window's previous render node.
    g_autoptr(GskRenderNode) node = nullptr;
    for (int attempt = 0; !node && attempt < 30; ++attempt) {
        auto snapshot = gtk_snapshot_new();
        gdk_paintable_snapshot(paintable, snapshot, gtk_widget_get_width(widget), gtk_widget_get_height(widget));
        node = gtk_snapshot_free_to_node(snapshot);
        if (!node) {
            gtk_widget_queue_draw(widget);
            pump(100);
        }
    }
    require(node, "Missing render node for " + name + " (" + G_OBJECT_TYPE_NAME(widget) + ", " +
                      std::to_string(gtk_widget_get_width(widget)) + " × " + std::to_string(gtk_widget_get_height(widget)) +
                      (gtk_widget_get_mapped(widget) ? ", mapped)" : ", unmapped)"));
    auto renderer = gtk_native_get_renderer(gtk_widget_get_native(widget));
    return gsk_renderer_render_texture(renderer, node, nullptr);
}

void capture(Window& w, const std::string& name, int settle_ms = 400, GtkWidget* target = nullptr)
{
    pump(settle_ms);
    auto area  = GTK_GL_AREA(w.get("canvas"));
    auto error = gtk_gl_area_get_error(area);
    require(!error, error ? error->message : "OpenGL failed");
    auto dir = g_getenv("SLICER_SCREENSHOTS");
    if (!dir)
        return;
    g_autoptr(GdkTexture) texture = snapshot_widget(target ? target : GTK_WIDGET(w.window()), name);
    auto path                     = App::fs::path(dir) / (name + ".png");
    require(gdk_texture_save_to_png(texture, path.c_str()), "Cannot write screenshot");
    std::cout << path << std::endl;
}

GtkWidget* row(GtkWidget* root, const char* label)
{
    if (ADW_IS_PREFERENCES_ROW(root) && g_strcmp0(adw_preferences_row_get_title(ADW_PREFERENCES_ROW(root)), label) == 0)
        return root;
    for (GtkWidget* child = gtk_widget_get_first_child(root); child; child = gtk_widget_get_next_sibling(child))
        if (auto match = row(child, label))
            return match;
    return nullptr;
}

bool has_text(GtkWidget* root, const std::string& value)
{
    if (GTK_IS_LABEL(root) && std::string(gtk_label_get_text(GTK_LABEL(root))).find(value) != std::string::npos)
        return true;
    for (GtkWidget* child = gtk_widget_get_first_child(root); child; child = gtk_widget_get_next_sibling(child))
        if (has_text(child, value))
            return true;
    return false;
}

GtkWidget* descendant(GtkWidget* root, GType type)
{
    if (G_TYPE_CHECK_INSTANCE_TYPE(root, type))
        return root;
    for (GtkWidget* child = gtk_widget_get_first_child(root); child; child = gtk_widget_get_next_sibling(child))
        if (auto match = descendant(child, type))
            return match;
    return nullptr;
}

std::string content_of(GtkWidget* row) { return gtk_editable_get_text(GTK_EDITABLE(row)); }
GtkWidget*  button_named(GtkWidget* root, const char* label)
{
    if (GTK_IS_BUTTON(root) && g_strcmp0(gtk_button_get_label(GTK_BUTTON(root)), label) == 0)
        return root;
    for (GtkWidget* child = gtk_widget_get_first_child(root); child; child = gtk_widget_get_next_sibling(child))
        if (auto match = button_named(child, label))
            return match;
    return nullptr;
}

GtkWidget* icon_button(GtkWidget* root, const char* icon)
{
    if (GTK_IS_BUTTON(root) && g_strcmp0(gtk_button_get_icon_name(GTK_BUTTON(root)), icon) == 0)
        return root;
    for (GtkWidget* child = gtk_widget_get_first_child(root); child; child = gtk_widget_get_next_sibling(child))
        if (auto match = icon_button(child, icon))
            return match;
    return nullptr;
}

void check_tooltip(Window& w, const char* id, const char* expected)
{
    const char* actual = gtk_widget_get_tooltip_text(w.widget(id));
    require(!g_strcmp0(actual, expected), std::string(id) + " tooltip: expected " + expected + ", got " + (actual ? actual : "(none)"));
}

GtkWindow* window_named(const char* title);
GtkWindow* camera_window() { return window_named("Printer Camera"); }
#ifdef KLEIN_MCP
#include "McpWindow.hpp"
#endif
void check_menus(Window& w)
{
    std::map<std::string, std::string>            owner;
    std::function<void(GMenuModel*, const char*)> walk = [&](GMenuModel* menu, const char* name) {
        for (int i = 0; i < g_menu_model_get_n_items(menu); ++i) {
            g_autofree char* action = nullptr;
            if (g_menu_model_get_item_attribute(menu, i, G_MENU_ATTRIBUTE_ACTION, "s", &action)) {
                require(owner.emplace(action, name).second, std::string("Duplicate menu action: ") + action);
                if (g_str_equal(action, "win.parts") || g_str_equal(action, "win.separate")) {
                    g_autofree char* hidden = nullptr;
                    g_menu_model_get_item_attribute(menu, i, "hidden-when", "s", &hidden);
                    require(g_strcmp0(hidden, "action-disabled") != 0, std::string("Hidden assembly command: ") + action);
                }
            }
            for (auto link : {G_MENU_LINK_SECTION, G_MENU_LINK_SUBMENU}) {
                g_autoptr(GMenuModel) child = g_menu_model_get_item_link(menu, i, link);
                if (child)
                    walk(child, name);
            }
        }
    };
    for (auto id : {"menu", "design-menu", "model-menu", "plate-menu", "camera-menu", "preview-menu"})
        walk(G_MENU_MODEL(w.get(id)), id);
    for (auto action : {"shape", "lettering", "emboss", "hole", "plane-cut", "combine", "assemble", "parts", "separate", "measure"})
        require(owner.at(std::string("win.") + action) == "design-menu", std::string("Missing Design action: ") + action);
    for (auto action : {"win.open", "win.sample", "win.add-plate", "win.print", "win.export", "win.organize", "win.arrange", "win.advanced",
                        "win.printer-status"})
        require(!owner.count(action), std::string("Menu duplicates a button: ") + action);
    auto create                 = gtk_menu_button_get_menu_model(GTK_MENU_BUTTON(w.widget("create-model")));
    g_autoptr(GMenuModel) first = g_menu_model_get_item_link(G_MENU_MODEL(w.get("design-menu")), 0, G_MENU_LINK_SECTION);
    require(create && create == first && g_menu_model_get_n_items(create) == 2, "Empty state must reuse Design's creation section");
}

void click_surface(GtkWidget* area, double x, double y)
{
    g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(area);
    for (unsigned i = 0; i < g_list_model_get_n_items(controllers); ++i) {
        g_autoptr(GObject) controller = G_OBJECT(g_list_model_get_item(controllers, i));
        if (GTK_IS_GESTURE_CLICK(controller)) {
            g_signal_emit_by_name(controller, "released", 1, x, y);
            pump(200);
            return;
        }
    }
    throw std::runtime_error("Missing surface click controller");
}

void inspect_menu(Window& w, GtkMenuButton* button, const char* name)
{
    auto menu = gtk_menu_button_get_popover(button);
    // Headless Weston has no pointer serial for the implicit popup grab.
    gtk_popover_set_autohide(menu, false);
    gtk_menu_button_popup(button);
    pump(350);
    require(gtk_widget_get_mapped(GTK_WIDGET(menu)), std::string("Menu not mapped: ") + name);
    capture(w, name, 0, GTK_WIDGET(menu));
    gtk_menu_button_popdown(button);
    pump(350);
    gtk_popover_set_autohide(menu, true);
}

// Inspect the transparent overlay alone so the mesh cannot mask missing markers.
bool marked(Window& w, int x, int y)
{
    auto guides                       = w.widget("guides");
    g_autoptr(GdkPaintable) paintable = gtk_widget_paintable_new(guides);
    auto snapshot                     = gtk_snapshot_new();
    gdk_paintable_snapshot(paintable, snapshot, gtk_widget_get_width(guides), gtk_widget_get_height(guides));
    g_autoptr(GskRenderNode) node = gtk_snapshot_free_to_node(snapshot);
    if (!node)
        return false;
    auto            renderer = gtk_native_get_renderer(GTK_NATIVE(w.window()));
    graphene_rect_t spot;
    graphene_rect_init(&spot, x - 1, y - 1, 3, 3);
    g_autoptr(GdkTexture) texture = gsk_renderer_render_texture(renderer, node, &spot);
    guchar pixels[3 * 3 * 4]{};
    gdk_texture_download(texture, pixels, 3 * 4);
    return pixels[4 * 4 + 3] > 128;
}

void orbit_from_top(GtkWidget* canvas, unsigned button = 1)
{
    g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(canvas);
    for (unsigned i = 0; i < g_list_model_get_n_items(controllers); ++i) {
        g_autoptr(GObject) controller = G_OBJECT(g_list_model_get_item(controllers, i));
        if (!GTK_IS_GESTURE_DRAG(controller) || gtk_gesture_single_get_button(GTK_GESTURE_SINGLE(controller)) != button)
            continue;
        // A vertical background drag tilts the view to 1.008 radians without changing its azimuth.
        g_signal_emit_by_name(controller, "drag-begin", 5., 5.);
        g_signal_emit_by_name(controller, "drag-update", 0., 126.);
        g_signal_emit_by_name(controller, "drag-end", 0., 126.);
        pump(250);
        return;
    }
    throw std::runtime_error("Missing orbit gesture");
}

struct Silhouette
{
    int    width, height;
    double taper;
};

Silhouette silhouette(GtkWidget* canvas, int min_width = 100)
{
    g_autoptr(GdkTexture) image = snapshot_widget(canvas, "viewport silhouette");
    int                 width = gdk_texture_get_width(image), height = gdk_texture_get_height(image);
    std::vector<guchar> pixels(width * height * 4);
    gdk_texture_download(image, pixels.data(), width * 4);
    // Find both edges against the light background, ignoring artwork and models inside.
    auto span = [&](int start, int stride, int length) {
        auto background = [&](int i) { return pixels.at(4 * (start + i * stride) + 1) > 200; };
        int  first = 0, last = length - 1;
        while (first < last && background(first))
            ++first;
        while (last > first && background(last))
            --last;
        require(first > 0 && last < length - 1 && last > first, "Missing or clipped silhouette");
        return last - first + 1;
    };
    // Measure at the same fractions of the projected width, independent of window size and zoom.
    auto horizontal = [&](int y) {
        int size = span(y * width, 1, width);
        require(size > min_width, "Unexpectedly narrow silhouette");
        return size;
    };
    int middle = horizontal(height / 2);
    int offset = std::round(.15 * middle);
    return {middle, span(width / 2, width, height), double(horizontal(height / 2 + offset)) / horizontal(height / 2 - offset)};
}

void exercise_printers(Window& w, Test::MockPrinter& lan)
{
    auto map     = G_ACTION_GROUP(w.window());
    auto enabled = [&](const char* name) { return g_action_group_get_action_enabled(map, name); };
    auto act     = [&](const char* name) {
        require(enabled(name), std::string("Disabled: ") + name);
        g_action_group_activate_action(map, name, nullptr);
        wait(w);
    };
    auto select = [&](const char* name) {
        auto printer = ADW_COMBO_ROW(row(w.widget("setup"), "Printer model"));
        auto models  = GTK_STRING_LIST(adw_combo_row_get_model(printer));
        for (unsigned i = 0; i < g_list_model_get_n_items(G_LIST_MODEL(models)); ++i)
            if (!g_strcmp0(gtk_string_list_get_string(models, i), name)) {
                adw_combo_row_set_selected(printer, i);
                require(w.project().machine == std::string("Anycubic ") + name + " 0.4 nozzle", "Wrong machine default");
                return;
            }
        throw std::runtime_error(std::string("Missing printer model: ") + name);
    };
    select("Kobra 2 Max");
    act("sample");
    act("slice");
    require(w.preview() && enabled("export") && !enabled("print") && !enabled("slots"), "Incorrect single-spool actions");
    capture(w, "kobra2-max-preview");
    select("Kobra S1");
    require(!w.preview() && !enabled("export") && !enabled("print") && enabled("slots"), "Stale slice or missing slots");
    act("home");
    capture(w, "s1-setup");
    act("slice");
    require(w.preview() && w.preview()->machine == w.project().machine && enabled("print"), "LAN preview unavailable");
    auto dialog = [&] {
        auto current = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window()));
        require(current, "Missing printer dialog");
        return GTK_WIDGET(current);
    };
    auto selector     = w.widget("printer-selector");
    auto menu         = GTK_MENU_BUTTON(w.get("printer-button"));
    auto selected     = [&] { return std::string(gtk_label_get_text(GTK_LABEL(w.get("printer-selection")))); };
    auto find_printer = [&](const std::string& addresses) {
        gtk_menu_button_popup(menu);
        pump(300);
        require(gtk_widget_get_mapped(selector), "Missing header chooser");
        if (!addresses.empty()) {
            g_signal_emit_by_name(w.widget("printer-setup"), "clicked");
            pump(450);
            auto hosts = row(dialog(), "Printer IP addresses");
            require(hosts, "Missing IP field");
            gtk_editable_set_text(GTK_EDITABLE(hosts), addresses.c_str());
            require(gtk_widget_activate(adw_dialog_get_default_widget(ADW_DIALOG(dialog()))), "Cannot check address");
            pump(400);
        } else
            g_signal_emit_by_name(w.widget("printer-find"), "clicked");
        wait(w);
        auto listed = [&] {
            auto studio = row(selector, "Studio");
            return studio && gtk_widget_get_mapped(studio) && !w.working() ? studio : nullptr;
        };
        require(wait_until(listed), "Missing simulated device");
        auto studio = listed();
        return studio;
    };
    act("print");
    require(gtk_widget_get_mapped(selector) && !lan.checks, "Print without a device bypassed the header chooser");
    gtk_menu_button_popdown(menu);
    for (auto& addresses : {std::string{}, lan.address()}) {
        require(!gtk_widget_is_sensitive(find_printer(addresses)), "A different printer model can receive this slice");
        require(!lan.selected && !std::filesystem::exists(Gnome::config_directory() / "last-printer"),
                "Wrong model became the selected printer");
        gtk_menu_button_popdown(menu);
        pump(300);
    }
    auto s1         = lan.sample();
    s1.model        = "Anycubic Kobra S1";
    auto other      = s1;
    other.name      = "Workshop";
    other.device    = {"192.168.10.44", "mock-workshop"};
    other.nozzle    = 39;
    other.bed       = 31;
    other.firmware  = "1.2.3.4";
    auto mismatch   = lan.sample();
    mismatch.name   = "Lab";
    mismatch.device = {"192.168.10.45", "mock-lab"};
    lan.nearby      = {other, mismatch};
    lan.publish(s1);
    auto addresses = s1.device.address + " " + other.device.address;
    auto first     = find_printer(addresses);
    require(gtk_widget_is_sensitive(first) && row(selector, "Workshop") && !row(selector, "Lab"),
            "Checking multiple IPs did not limit the chooser to the requested printers");
    require(gtk_widget_activate(first), "Could not activate printer row");
    wait(w);
    require(lan.address() == s1.device.address && lan.watching && selected() == "Studio" && !lan.sent, "Wrong printer by address");
    auto checks = lan.checks;
    act("print");
    require(button_named(dialog(), "Start Print") && lan.checks == checks, "Print did not review the selected device directly");
    adw_dialog_close(ADW_DIALOG(dialog()));
    pump(480);
    require(lan.watching && !lan.sent, "Dismissing review dropped the selection or printed");
    auto studio   = find_printer({});
    auto workshop = row(selector, "Workshop");
    auto lab      = row(selector, "Lab");
    require(gtk_widget_is_sensitive(studio) && workshop && gtk_widget_is_sensitive(workshop) && lab && !gtk_widget_is_sensitive(lab),
            "The chooser must offer both matching devices and disable the mismatched model");
    require(!gtk_widget_is_sensitive(row(selector, "192.168.10.43")), "LAN-disabled printer selectable");
    require(has_text(studio, "26 °C") && has_text(studio, "24 °C") && has_text(workshop, "39 °C") && has_text(workshop, "31 °C") &&
                has_text(workshop, other.firmware) && has_text(workshop, "Checked ") && !has_text(studio, "39 °C") &&
                has_text(lab, "Wrong model"),
            "Mixed or missing printer readings");
    capture(w, "choose-printer", 450, selector);
    require(gtk_widget_activate(workshop), "Could not activate printer row");
    wait(w);
    require(lan.address() == other.device.address && lan.watching && selected() == "Workshop" && !lan.sent,
            "Wrong printer after discovery");
    capture(w, "selected-printer");
    gtk_menu_button_popup(menu);
    pump(350);
    auto live_row    = row(selector, "Workshop");
    auto target      = row(selector, "Studio");
    auto running     = other;
    running.status   = App::Lan::Status::Printing;
    running.nozzle   = 215;
    running.bed      = 58;
    running.layer    = 42;
    running.total    = 120;
    running.progress = 35;
    running.minutes  = 18;
    checks           = lan.checks;
    lan.publish(running);
    require(live_row && target && live_row == row(selector, "Workshop") && has_text(live_row, "Busy") && !has_text(live_row, "35%") &&
                !has_text(live_row, "Layer") && !has_text(live_row, "min left") && has_text(w.widget("monitor"), "35%") &&
                has_text(live_row, "Live") && has_text(live_row, "215 °C") && has_text(live_row, "58 °C") && has_text(target, "Free") &&
                has_text(target, "Checked ") && !has_text(target, "215 °C") && lan.checks == checks,
            "Live update changed another row or session");
    capture(w, "printer-list", 350, selector);
    auto latest   = other;
    latest.nozzle = 37;
    lan.publish(latest);
    require(target && gtk_widget_is_sensitive(target), "Switching requires a new discovery");
    require(gtk_widget_activate(target), "Could not activate printer row");
    wait(w);
    require(selected() == "Studio" && lan.address() == s1.device.address, "The cached row connected the wrong device");
    gtk_menu_button_popup(menu);
    pump(300);
    workshop = row(selector, "Workshop");
    require(workshop && has_text(workshop, "Checked ") && has_text(workshop, "37 °C") && !has_text(workshop, "Live"),
            "The previous selection did not keep its last reading");
    require(gtk_widget_activate(workshop), "Could not activate printer row");
    wait(w);
    act("print");
    require(row(dialog(), w.project().machine.c_str()) && button_named(dialog(), "Start Print"), "Missing reviewed S1 profile");
    capture(w, "s1-review");
    auto start = button_named(dialog(), "Start Print");
    auto ready = row(dialog(), "Bed clear, nozzle and spools checked");
    adw_combo_row_set_selected(ADW_COMBO_ROW(descendant(dialog(), ADW_TYPE_COMBO_ROW)), 1);
    adw_switch_row_set_active(ADW_SWITCH_ROW(ready), true);
    require(gtk_widget_is_sensitive(start), "Valid review unavailable");
    auto changed                = other;
    changed.slots.front().color = "#111111";
    lan.publish(changed);
    lan.publish(other);
    require(!gtk_widget_is_sensitive(start) && !gtk_widget_is_sensitive(ready), "Changed spools did not invalidate review");
    adw_dialog_close(ADW_DIALOG(dialog()));
    pump(480);
    require(!lan.sent && lan.watching, "Dismissal sent a job or dropped the selected printer");
    std::string saved, last;
    std::getline(std::ifstream(Gnome::config_directory() / "printers"), saved);
    std::getline(std::ifstream(Gnome::config_directory() / "last-printer"), last);
    require(saved == addresses && last == other.device.address, "Discovery replaced the address list or lost the selected printer");
    other.status = App::Lan::Status::Printing;
    lan.publish(other);
    act("print");
    require(!adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window())) && lan.watching && !lan.print_attempts &&
                gtk_widget_get_mapped(w.widget("monitor")) && gtk_widget_get_mapped(w.widget("printer-selector")),
            "Busy printer should only open monitoring");
    gtk_menu_button_popdown(GTK_MENU_BUTTON(w.get("printer-button")));
    graphene_rect_t notifications, toolbar;
    auto            root = GTK_WIDGET(w.window());
    require(gtk_widget_compute_bounds(w.widget("toasts"), root, &notifications) &&
                gtk_widget_compute_bounds(w.widget("monitor"), root, &toolbar) &&
                notifications.origin.y + notifications.size.height <= toolbar.origin.y,
            "Notifications cover the monitor");
    lan.disconnect();
    capture(w, "printer-lost", 2400);
    require(!pango_layout_is_ellipsized(gtk_label_get_layout(GTK_LABEL(w.get("printer-state")))), "Clipped connection warning");
    // Replace a device after discovery but before selecting its cached row.
    for (auto& device : lan.nearby)
        if (device.device.address == s1.device.address)
            device.device.fingerprint += "-replacement";
    gtk_menu_button_popup(menu);
    pump(300);
    require(gtk_widget_activate(row(selector, "Studio")), "Could not activate printer row");
    wait(w);
    require(ADW_IS_ALERT_DIALOG(dialog()) && !lan.watching && !lan.print_attempts && selected() == "Workshop",
            "A different device silently inherited a cached selection");
}

void exercise_plate(Window& w)
{
    auto act = [&](const char* name) {
        g_action_group_activate_action(G_ACTION_GROUP(w.window()), name, nullptr);
        pump(100);
    };
    auto check_axes = [&](const char* name, const std::string& expected) {
        g_autoptr(GdkTexture) image = snapshot_widget(w.widget("guides"), name);
        int                 width = gdk_texture_get_width(image), height = gdk_texture_get_height(image);
        std::vector<guchar> pixels(width * height * 4);
        g_autoptr(GdkTextureDownloader) download = gdk_texture_downloader_new(image);
        gdk_texture_downloader_set_format(download, GDK_MEMORY_R8G8B8A8);
        gdk_texture_downloader_download_into(download, pixels.data(), width * 4);
        // Only the three axis letters should draw on this otherwise transparent overlay.
        std::string axes;
        for (int channel = 0; channel < 3; ++channel) {
            int count = 0;
            for (size_t i = 0; i < pixels.size(); i += 4)
                if (pixels[i + 3] > 200 && pixels[i + channel] > std::max(pixels[i + (channel + 1) % 3], pixels[i + (channel + 2) % 3]) + 25)
                    ++count;
            if (count > 5)
                axes += "XYZ"[channel];
        }
        require(axes == expected, std::string(name) + " expected " + expected + " axis labels, got " + axes);
    };
    auto check_sheet = [&](const char* name, float size, float y) {
        act("home");
        act("top");
        act("zoom-out");
        capture(w, name);
        check_axes(name, "XY");
        g_autoptr(GdkTexture) image = snapshot_widget(w.widget("canvas"), name);
        int                 width = gdk_texture_get_width(image), height = gdk_texture_get_height(image);
        std::vector<guchar> pixels(width * height * 4);
        gdk_texture_download(image, pixels.data(), width * 4);
        float unit = .8f * std::min(width / 1.53f, height / 1.28f) / size;
        if (size == 260) {
            // Sum a narrow strip through each vertical grid line, halfway between horizontal lines.
            auto strength = [&](int mm) {
                int  row   = int(height * .5f - 35 * unit);
                int  col   = int(width * .5f + (mm - size / 2) * unit);
                auto green = [&](int x) { return int(pixels.at(4 * (row * width + x) + 1)); };
                int  sum   = 0;
                for (int i = -2; i <= 2; ++i)
                    sum += green(col + i) - green(col + 4);
                return sum;
            };
            require(strength(140) > 5 && strength(150) > 1.5 * strength(140), "Grid lost its 10 mm or 50 mm divisions");
        }
        // Inspect the front-right logo strip in a top view. Count neutral ink,
        // excluding both the darker grid and the light background outside the STL.
        int ink = 0;
        for (int j = -2; j <= 2; ++j)
            for (int i = int(.28f * size * unit); i < .44f * size * unit; ++i) {
                int  row = int(height * .5f + (size / 2 - y) * unit) + j;
                auto p   = &pixels.at((row * width + width / 2 + i) * 4);
                if (p[1] > 105 && p[1] < 225 && std::abs(int(p[0]) - p[2]) < 12)
                    ++ink;
            }
        require(ink > 5, std::string("Missing or misplaced build plate artwork: ") + name);
    };
    act("sample");
    capture(w, "plate-close-up");
    act("home");
    capture(w, "plate");
    check_axes("plate", "XYZ");
    act("front");
    capture(w, "plate-front");
    check_axes("plate-front", "XZ");
    act("left");
    capture(w, "plate-left");
    check_axes("plate-left", "YZ");
    act("back");
    check_axes("plate-back", "XZ");
    act("right");
    check_axes("plate-right", "YZ");
    act("bottom-view");
    check_axes("plate-bottom", "XY");
    capture(w, "plate-bottom");
    auto canvas = w.widget("canvas");
    act("top");
    check_axes("plate-top", "XY");
    require(std::abs(silhouette(canvas).taper - 1) < .01, "Top view has perspective");
    orbit_from_top(canvas);
    capture(w, "plate-tilt");
    double taper = silhouette(canvas).taper;
    require(taper > 1.11 && taper < 1.16, "Unexpected Kobra 4 perspective after orbit");
    act("zoom-out");
    require(std::abs(silhouette(canvas).taper - taper) < .015, "Zoom distorted perspective");
    act("perspective");
    act("top");
    orbit_from_top(canvas);
    require(std::abs(silhouette(canvas).taper - 1) < .01, "Orbit ignored disabled perspective");
    act("perspective");
    act("zoom-in");
    adw_style_manager_set_color_scheme(adw_style_manager_get_default(), ADW_COLOR_SCHEME_FORCE_DARK);
    capture(w, "plate-tilt-dark", 700);
    adw_style_manager_set_color_scheme(adw_style_manager_get_default(), ADW_COLOR_SCHEME_FORCE_LIGHT);
    pump(600);
    check_sheet("plate-kobra4", 260, -7);
    auto printer = ADW_COMBO_ROW(row(w.widget("setup"), "Printer model"));
    auto models  = GTK_STRING_LIST(adw_combo_row_get_model(printer));
    for (unsigned i = 0; i < g_list_model_get_n_items(G_LIST_MODEL(models)); ++i)
        if (!g_strcmp0(gtk_string_list_get_string(models, i), "Kobra 1")) {
            adw_combo_row_set_selected(printer, i);
            require(w.project().machine == "Anycubic Kobra 1 0.4 nozzle", "Printer did not change");
            check_sheet("plate-kobra1", 220, 2);
            act("undo");
            check_sheet("plate-restored", 260, -7);
            break;
        }
    act("slice");
    wait(w);
    require(w.preview() && !w.preview()->paths.empty(), "Could not preview key tag");
    act("home");
    capture(w, "plate-preview");
    check_axes("plate-preview", "XYZ");
    check_sheet("plate-preview-top", 260, -7);
    act("home");
    adw_style_manager_set_color_scheme(adw_style_manager_get_default(), ADW_COLOR_SCHEME_FORCE_DARK);
    capture(w, "plate-dark", 800);
    check_axes("plate-dark", "XYZ");
}

void check_plate_name(Window& w)
{
    auto name     = row(w.widget("models"), "Plate name");
    auto original = w.project().plate().name;
    require(ADW_IS_ACTION_ROW(name) && !GTK_IS_EDITABLE(name) && gtk_list_box_row_get_activatable(GTK_LIST_BOX_ROW(name)) &&
                adw_action_row_get_subtitle(ADW_ACTION_ROW(name)) == original,
            "Plate name should be an action with the current name as its subtitle");
    auto visible = [&] { return adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window())); };
    auto open    = [&] {
        require(gtk_widget_grab_focus(name) && gtk_widget_activate(name), "Cannot activate Plate name");
        pump(450);
        require(ADW_IS_ALERT_DIALOG(visible()), "Missing rename dialog");
        auto entry = adw_alert_dialog_get_extra_child(ADW_ALERT_DIALOG(visible()));
        int  start, end;
        require(GTK_IS_ENTRY(entry) && content_of(entry) == original &&
                       gtk_editable_get_selection_bounds(GTK_EDITABLE(entry), &start, &end) && start == 0 &&
                       end == g_utf8_strlen(original.c_str(), -1),
                   "Plate name should be selected for replacement");
        return entry;
    };
    auto entry = open();
    gtk_editable_set_text(GTK_EDITABLE(entry), "Discard me");
    adw_dialog_close(visible());
    pump(450);
    require(w.project().plate().name == original, "Cancelled rename changed the plate");
    entry = open();
    capture(w, "rename-plate");
    auto dialog = ADW_ALERT_DIALOG(visible());
    require(!adw_alert_dialog_get_response_enabled(dialog, "rename"), "Unchanged plate name enabled Rename");
    gtk_editable_set_text(GTK_EDITABLE(entry), "   ");
    require(!adw_alert_dialog_get_response_enabled(dialog, "rename"), "Blank plate name enabled Rename");
    std::string replacement = "Housings & brackets <left> for the cabinet with the extra mounting holes, revision 12";
    gtk_editable_set_text(GTK_EDITABLE(entry), replacement.c_str());
    require(adw_alert_dialog_get_response_enabled(dialog, "rename") && gtk_entry_get_activates_default(GTK_ENTRY(entry)),
            "Cannot rename with Enter");
    g_signal_emit_by_name(adw_dialog_get_focus(visible()), "activate");
    pump(600);
    auto selected = gtk_drop_down_get_selected_item(GTK_DROP_DOWN(w.get("plates")));
    require(!visible() && w.project().plate().name == replacement && adw_action_row_get_subtitle(ADW_ACTION_ROW(name)) == replacement &&
                GTK_IS_STRING_OBJECT(selected) && gtk_string_object_get_string(GTK_STRING_OBJECT(selected)) == replacement,
            "Renaming lost the plate name or left a stale selection");
    require(gtk_widget_get_width(w.widget("bottom")) <= gtk_widget_get_width(GTK_WIDGET(w.window())),
            "Long plate name pushed controls offscreen");
    g_action_group_activate_action(G_ACTION_GROUP(w.window()), "undo", nullptr);
    require(w.project().plate().name == original && adw_action_row_get_subtitle(ADW_ACTION_ROW(name)) == original, "Rename did not undo");
}

void exercise_design(Window& w)
{
    auto map     = G_ACTION_GROUP(w.window());
    auto visible = [&] { return adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window())); };
    auto act     = [&](const char* key) {
        require(g_action_group_get_action_enabled(map, key), std::string("Disabled: ") + key);
        g_action_group_activate_action(map, key, nullptr);
        pump(150);
    };
    auto field = [&](const char* name) {
        auto find = [&] { return visible() ? row(GTK_WIDGET(visible()), name) : nullptr; };
        require(wait_until(find), std::string("Missing field ") + name);
        auto widget = find();
        return widget;
    };
    auto choose = [&](const char* key, unsigned i) {
        auto widget = field(key);
        require(ADW_IS_COMBO_ROW(widget) && !GTK_IS_EDITABLE(widget), "Editable design choice");
        adw_combo_row_set_selected(ADW_COMBO_ROW(widget), i);
    };
    auto number = [&](const char* key, double n) { adw_spin_row_set_value(ADW_SPIN_ROW(field(key)), n); };
    auto ready  = [&] {
        auto dialog = visible();
        require(dialog && !ADW_IS_ALERT_DIALOG(dialog), "Expected a design dialog");
        auto apply = adw_dialog_get_default_widget(dialog);
        require(apply, "Missing Apply");
        for (int i = 0; i < 120 && !gtk_widget_get_sensitive(apply); ++i)
            pump(50);
        auto area = descendant(GTK_WIDGET(dialog), GTK_TYPE_GL_AREA);
        require(area && gtk_widget_get_mapped(area) && gtk_widget_get_height(area) > 70 && !gtk_gl_area_get_error(GTK_GL_AREA(area)),
                 "Missing 3D design preview");
        if (!gtk_widget_get_sensitive(apply))
            capture(w, "cad-error");
        require(gtk_widget_get_sensitive(apply), "Design draft never became ready");
        return apply;
    };
    auto apply = [&] {
        require(gtk_widget_activate(ready()), "Could not activate Apply");
        pump(550);
        wait(w);
        require(!visible(), "Unexpected dialog after Apply");
    };
    auto box_span = [&] {
        ready();
        pump(350);
        auto area = descendant(GTK_WIDGET(visible()), GTK_TYPE_GL_AREA);
        return double(silhouette(area, 40).width) / gtk_widget_get_height(area);
    };
    auto check_camera = [&](bool custom) {
        // A thin square the size of the Kobra 4 bed should have the same perspective as the bed.
        number("Width (mm)", 260);
        number("Depth (mm)", 260);
        number("Height (mm)", 1);
        ready();
        pump(300);
        auto area = descendant(GTK_WIDGET(visible()), GTK_TYPE_GL_AREA);
        auto home = silhouette(area, 40);
        auto top  = icon_button(GTK_WIDGET(visible()), "view-app-grid-symbolic");
        require(top && gtk_widget_activate(top), "Missing design top view");
        pump(400);
        auto above = silhouette(area, 40);
        // A 45° yaw presents the diagonal. A 45° tilt foreshortens it by a factor of sqrt(2).
        require(std::abs(home.width - std::sqrt(2.) * above.width) < 3 && std::abs(double(home.height) / above.width - 1) < .04,
                "Add Shape did not open at the plate's home angle");
        require(std::abs(above.taper - 1) < .01, "Add Shape top view has perspective");
        orbit_from_top(area, custom ? 3 : 1);
        capture(w, custom ? "cad-orthographic" : "cad-tilt");
        auto tilted = silhouette(area, 40);
        require(std::abs(tilted.width - above.width) <= 2, "Tilting changed Add Shape zoom");
        require(std::abs(double(tilted.height) / above.height - std::cos(1.008)) < .03, "Add Shape did not follow the orbit gesture");
        require(custom ? std::abs(tilted.taper - 1) < .01 : tilted.taper > 1.10 && tilted.taper < 1.17,
                "Add Shape ignored the plate projection");
        g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(area);
        gboolean handled                  = false;
        for (unsigned i = 0; i < g_list_model_get_n_items(controllers); ++i) {
            g_autoptr(GObject) controller = G_OBJECT(g_list_model_get_item(controllers, i));
            if (GTK_IS_EVENT_CONTROLLER_SCROLL(controller))
                g_signal_emit_by_name(controller, "scroll", 0., -1., &handled);
        }
        pump(250);
        double factor = double(silhouette(area, 40).width) / tilted.width;
        require(handled && std::abs(factor - (custom ? 1 / 1.13 : 1.13)) < .03, "Add Shape ignored scroll direction");
    };
    check_menus(w);
    act("about");
    require(ADW_IS_ABOUT_DIALOG(visible()), "Missing About dialog");
    auto about = ADW_ABOUT_DIALOG(visible());
    require(g_str_equal(adw_about_dialog_get_application_name(about), "Slicer Klein") && *adw_about_dialog_get_version(about) &&
                g_str_equal(adw_about_dialog_get_application_icon(about), "io.github.ckornacker.SlicerKlein") &&
                g_str_equal(adw_about_dialog_get_comments(about), "Prepare models for Anycubic 3D printers") &&
                adw_about_dialog_get_license_type(about) == GTK_LICENSE_GPL_3_0,
            "Incorrect application identity");
    auto theme = gtk_icon_theme_get_for_display(gtk_widget_get_display(GTK_WIDGET(about)));
    require(gtk_icon_theme_has_icon(theme, adw_about_dialog_get_application_icon(about)), "Missing embedded app icon");
    capture(w, "about");
    adw_dialog_close(visible());
    pump(400);
    require(!g_action_group_get_action_enabled(map, "hole"), "Hole requires a base");
    require(!gtk_widget_get_mapped(w.widget("open")) && gtk_widget_get_mapped(w.widget("start")), "Duplicate Open on empty plate");
    capture(w, "cad-empty");
    inspect_menu(w, GTK_MENU_BUTTON(w.widget("create-model")), "cad-create-menu");
    act("shape");
    pump(550);
    auto initial_box = box_span();
    check_camera(false);
    auto home = icon_button(GTK_WIDGET(visible()), "view-restore-symbolic");
    require(home && gtk_widget_activate(home), "Cannot reset tilted shape");
    number("Width (mm)", 20);
    number("Depth (mm)", 20);
    number("Height (mm)", 20);
    require(std::abs(box_span() - initial_box) < .02, "Reset View did not restore the initial framing");
    choose("Shape", unsigned(App::Structure::Sphere));
    ready();
    capture(w, "cad-base-warning");
    auto sphere  = descendant(GTK_WIDGET(visible()), GTK_TYPE_GL_AREA);
    auto outline = silhouette(sphere, 40);
    require(outline.width > .8 * std::min(gtk_widget_get_width(sphere), gtk_widget_get_height(sphere)) &&
                std::abs(outline.height - outline.width) <= 2,
            "The sphere should fill the preview and stay round");
    choose("Shape", unsigned(App::Structure::Tag));
    auto width = field("Width (mm)");
    ready();
    gtk_editable_set_text(GTK_EDITABLE(width), "0");
    pump(300);
    require(!gtk_widget_get_sensitive(adw_dialog_get_default_widget(visible())), "Typed dimensions left a stale draft");
    gtk_editable_set_text(GTK_EDITABLE(width), "60");
    ready();
    capture(w, "cad-tag");
    require(w.project().plate().parts.empty(), "Preview edited empty plate");
    apply();
    auto& plate = w.project().plate();
    require(plate.parts.size() == 1 && plate.parts.front().bounds().sizes().isApprox(App::Vec(60, 18, 3)), "Key tag dimensions failed");
    auto original = plate.parts.front().mesh;
    auto menu     = GTK_MENU_BUTTON(w.widget("design"));
    require(gtk_widget_get_mapped(GTK_WIDGET(menu)), "Design menu hidden");
    require(gtk_widget_get_mapped(w.widget("open")) && !gtk_widget_get_mapped(w.widget("start")), "Missing header Open");
    inspect_menu(w, menu, "cad-menu");
    for (auto key : {"parts", "separate", "drop-bed", "place-on"})
        require(!g_action_group_get_action_enabled(map, key), "A single solid enabled assembly commands");
    auto z = ADW_SPIN_ROW(row(w.widget("models"), "Bottom Z (mm)"));
    require(z && adw_spin_row_get_digits(z) == 2, "Missing precise Z placement");
    adw_spin_row_set_value(z, 2.25);
    require(w.project().plate().parts.front().position.z() == 2.25 && !g_action_group_get_action_enabled(map, "slice") &&
                adw_banner_get_revealed(ADW_BANNER(w.get("notice"))),
            "Floating tag allowed");
    act("drop-bed");
    require(adw_spin_row_get_value(z) == 0 && g_action_group_get_action_enabled(map, "slice"), "Drop to Bed failed");
    act("undo");
    require(adw_spin_row_get_value(z) == 2.25, "Z undo failed");
    act("undo");
    adw_toggle_group_set_active(ADW_TOGGLE_GROUP(w.get("panel")), 1);
    auto split = ADW_OVERLAY_SPLIT_VIEW(w.get("split"));
    adw_overlay_split_view_set_show_sidebar(split, true);
    capture(w, "build-plate", 550);
    check_plate_name(w);
    act("duplicate");
    auto first     = w.project().plate().parts.front().position;
    auto placement = button_named(w.widget("models"), "Place on Model…");
    require(placement && gtk_widget_grab_focus(placement), "Place on Model button is unavailable");
    capture(w, "transform");
    require(gtk_widget_get_mapped(placement) && gtk_widget_activate(placement), "Cannot activate Place on Model");
    pump(550);
    ready();
    number("X (mm)", 90);
    pump(600);
    require(!gtk_widget_get_sensitive(adw_dialog_get_default_widget(visible())), "Placement allowed a floating model");
    capture(w, "place-miss");
    auto pick_base = button_named(GTK_WIDGET(visible()), "Pick Face");
    require(pick_base && gtk_widget_activate(pick_base), "Cannot pick a base face");
    pump(650);
    auto base_view = descendant(GTK_WIDGET(visible()), GTK_TYPE_GL_AREA);
    click_surface(base_view, gtk_widget_get_width(base_view) * .5, gtk_widget_get_height(base_view) * .5);
    ready();
    require(adw_combo_row_get_selected(ADW_COMBO_ROW(field("Position"))) == 1, "Placement ignored picked face");
    choose("Position", 0);
    number("X (mm)", 2);
    ready();
    capture(w, "place-model");
    require(w.project().plate().parts.back().position.z() == 0, "Draft moved the model");
    apply();
    require(w.project().plate().parts.size() == 2 && w.project().plate().parts.front().position == first &&
                w.project().plate().parts.back().position.isApprox(first + App::Vec(2, 0, 3)) && adw_spin_row_get_value(z) == 3 &&
                g_action_group_get_action_enabled(map, "slice"),
            "Position did not match preview");
    capture(w, "transform-stack");
    if (adw_overlay_split_view_get_collapsed(split))
        adw_overlay_split_view_set_show_sidebar(split, false);
    adw_toggle_group_set_active(ADW_TOGGLE_GROUP(w.get("panel")), 0);
    act("lock");
    require(!gtk_widget_is_sensitive(row(w.widget("models"), "Plate name")), "Locked plate allowed renaming");
    require(!g_action_group_get_action_enabled(map, "drop-bed") && !g_action_group_get_action_enabled(map, "place-on") &&
                !gtk_widget_is_sensitive(GTK_WIDGET(z)),
            "Locked placement controls");
    act("undo");
    act("undo");
    require(w.project().plate().parts.back().position.z() == 0, "Placement should be one undo step");
    act("undo");
    act("lettering");
    ready();
    require(!row(GTK_WIDGET(visible()), "Operation") && !row(GTK_WIDGET(visible()), "Face"), "Standalone text offers surface edits");
    adw_dialog_close(visible());
    pump(450);
    act("emboss");
    gtk_editable_set_text(GTK_EDITABLE(field("Text")), "Kobra 4");
    number("Horizontal offset (mm)", 5);
    number("Letter height (mm)", 7);
    ready();
    capture(w, "cad-emboss");
    apply();
    require(w.project().plate().parts.at(0).bounds().sizes().z() == 4, "Emboss height failed");
    require(w.project().plate().parts.front().volumes.empty() && w.project().plate().parts.front().slot == 1, "Saved preview colors");
    act("slice");
    wait(w);
    require(w.preview() && w.preview()->layers.back().z == 4, "Embossed model did not slice");
    capture(w, "cad-sliced");
    adw_toggle_group_set_active(ADW_TOGGLE_GROUP(w.get("mode")), 0);
    act("undo");
    require(w.project().plate().parts.at(0).mesh == original, "Emboss was not a single undo");
    act("emboss");
    choose("Operation", 1);
    gtk_editable_set_text(GTK_EDITABLE(field("Text")), "PLA");
    number("Horizontal offset (mm)", 5);
    ready();
    capture(w, "cad-engrave");
    apply();
    require(App::analyze(w.project().plate().parts.front()).volume < App::analyze(App::Part("original", original)).volume,
            "Engraving did not remove material");
    act("undo");
    act("hole");
    number("Horizontal offset (mm)", 500);
    pump(600);
    require(!gtk_widget_get_sensitive(adw_dialog_get_default_widget(visible())), "An invalid draft can be applied");
    capture(w, "cad-miss");
    auto pick = button_named(GTK_WIDGET(visible()), "Pick Face");
    require(pick && gtk_widget_activate(pick), "Cannot pick a face");
    pump(650);
    choose("Operation", 1);
    pump(350);
    require(!gtk_widget_get_sensitive(adw_dialog_get_default_widget(visible())), "Changing operation silently chose a face");
    choose("Operation", 0);
    pump(350);
    auto area = descendant(GTK_WIDGET(visible()), GTK_TYPE_GL_AREA);
    click_surface(area, gtk_widget_get_width(area) * .5, gtk_widget_get_height(area) * .5);
    ready();
    capture(w, "cad-hole");
    apply();
    require(App::analyze(w.project().plate().parts.front()).volume < App::analyze(App::Part("original", original)).volume - 50,
            "Hole did not go through");
    act("undo");
    act("shape");
    pump(550);
    require(std::abs(box_span() - initial_box) < .02, "Selection changed the camera for a standalone shape");
    capture(w, "cad-box-selected");
    auto reset = icon_button(GTK_WIDGET(visible()), "view-restore-symbolic");
    require(reset && gtk_widget_activate(reset), "Cannot reset Add Shape preview");
    require(std::abs(box_span() - initial_box) < .02, "Add Shape opened at a different angle from Reset View");
    choose("Shape", unsigned(App::Structure::Tube));
    choose("Operation", 1);
    number("Diameter (mm)", 9);
    number("Height (mm)", 6);
    ready();
    capture(w, "cad-tube");
    apply();
    require(w.project().plate().parts.size() == 1 && w.project().plate().parts.front().bounds().sizes().z() == 9, "Tube not joined");
    act("undo");
    act("plane-cut");
    choose("Direction", 0);
    choose("Method", 1);
    number("Number of pieces", 3);
    ready();
    capture(w, "cad-slices");
    apply();
    require(w.project().plate().parts.size() == 3 && w.project().plate().issue(App::Vec(260, 260, 260)).empty(), "Sections do not fit");
    act("undo");
    act("duplicate");
    act("select-all");
    act("combine");
    ready();
    number("Z (mm)", 2);
    pump(500);
    require(!gtk_widget_get_sensitive(adw_dialog_get_default_widget(visible())), "Disconnected join accepted");
    number("Z (mm)", 0);
    ready();
    capture(w, "cad-combine");
    apply();
    require(w.project().plate().parts.size() == 1 && w.project().plate().parts.front().bounds().sizes().z() == 6, "Stacked union missing");
    act("undo");
    act("undo");
    act("slice");
    wait(w);
    require(w.preview() && w.preview()->layers.size() == 15, "Tag did not slice");
    adw_toggle_group_set_active(ADW_TOGGLE_GROUP(w.get("mode")), 0);
    auto preview  = w.preview();
    auto notice   = ADW_BANNER(w.get("notice"));
    auto title    = [&] { return std::string(adw_banner_get_title(notice)); };
    auto canvas   = w.widget("canvas");
    auto selected = w.project().plate().selected;
    act("measure");
    act("fit");
    act("top");
    pump(400);
    require(title().find("point A") != std::string::npos && !gtk_widget_get_can_target(w.widget("guides")), "Missing point A prompt");
    // On the fitted 60 × 18 × 3 mm tag the two surface hits are 24 mm apart.
    double x = gtk_widget_get_width(canvas) * .5, y = gtk_widget_get_height(canvas) * .5;
    double offset = 12 * std::min(2 * x / 1.53, 2 * y / 1.28) / App::Vec(60, 18, 3).norm();
    click_surface(canvas, x - offset, y);
    capture(w, "measure-first");
    require(title().find("point B") != std::string::npos && marked(w, x - offset, y) && !marked(w, x, y), "First marker missing");
    click_surface(canvas, x, 20);
    require(title().find("point B") != std::string::npos, "Empty space counted as a point");
    click_surface(canvas, x + offset, y);
    capture(w, "measure-pair");
    auto distance = title();
    require(!visible() && distance.find("24.00 mm") == 0 && distance.find("X 24.00   Y 0.00   Z 0.00") != std::string::npos,
            "Bad measurement: " + distance);
    y = gtk_widget_get_height(canvas) * .5;
    require(marked(w, x - offset, y) && marked(w, x, y) && marked(w, x + offset, y), "Missing marker or dimension line");
    act("zoom-in");
    require(marked(w, x + offset * 1.25, y) && !marked(w, x + offset * 1.25 + 45, y), "Measurement did not follow zoom");
    act("fit");
    capture(w, "measure-angle");
    require(title() == distance, "Camera changed measurement");
    // At 45° yaw and pitch, the two hits on the top face sit at different depths.
    // Project the known points independently, then pick them again in perspective.
    for (double dx : {-12., 12.}) {
        double half_height   = gtk_widget_get_height(canvas) * .5;
        double unit          = std::min(2 * x / 1.53, 2 * half_height / 1.28) / App::Vec(60, 18, 3).norm();
        double z             = 1.5 / std::sqrt(2.);
        double magnification = unit * 1000 / (1000 - z + dx / 2);
        double px            = x + magnification * dx / std::sqrt(2.);
        double py            = half_height - magnification * (z + dx / 2);
        if (dx < 0)
            require(marked(w, px, py), "Marker did not follow perspective");
        click_surface(canvas, px, py);
    }
    require(title() == distance, "Perspective picking changed measurement: " + title());
    act("perspective");
    require(title() == distance, "Projection changed measurement");
    act("perspective");
    act("top");
    click_surface(canvas, x, y);
    require(title().find("point B") != std::string::npos && !marked(w, x + offset, y), "Third click kept old markers");
    click_surface(canvas, x + 5, gtk_widget_get_height(canvas) * .5);
    capture(w, "measure-short");
    g_signal_emit_by_name(notice, "button-clicked");
    pump(500);
    require(!g_action_group_get_action_enabled(map, "cancel") && !marked(w, x, gtk_widget_get_height(canvas) / 2), "Done kept markers");
    act("measure");
    click_surface(canvas, x, gtk_widget_get_height(canvas) * .5);
    adw_toggle_group_set_active(ADW_TOGGLE_GROUP(w.get("mode")), 1);
    adw_toggle_group_set_active(ADW_TOGGLE_GROUP(w.get("mode")), 0);
    require(!g_action_group_get_action_enabled(map, "cancel"), "Preview kept measurement active");
    require(w.preview() == preview && w.project().plate().selected == selected && w.project().plate().parts.front().mesh == original,
            "Measurement changed selection, mesh or slice");
    act("emboss");
    gtk_editable_set_text(GTK_EDITABLE(field("Text")), "Cancelled");
    adw_dialog_close(visible());
    pump(650);
    require(w.preview() == preview && w.project().plate().parts.front().mesh == original, "Cancel invalidated the slice");
    act("hole");
    apply();
    require(!w.preview(), "Design edit left stale G-code");
    act("preferences");
    adw_switch_row_set_active(ADW_SWITCH_ROW(field("Swap orbit and pan buttons")), true);
    adw_switch_row_set_active(ADW_SWITCH_ROW(field("Reverse scroll to zoom")), true);
    adw_switch_row_set_active(ADW_SWITCH_ROW(field("Perspective projection")), false);
    require(gtk_widget_activate(adw_dialog_get_default_widget(visible())), "Cannot apply camera preferences");
    pump(550);
    act("shape");
    check_camera(true);
    adw_dialog_close(visible());
    pump(500);
    act("lock");
    for (auto key : {"shape", "lettering", "emboss", "hole", "plane-cut", "combine"})
        require(!g_action_group_get_action_enabled(map, key), "Design allowed a locked plate edit");
    act("measure");
    act("cancel");
    require(!g_action_group_get_action_enabled(map, "cancel"), "Escape left measurement active on a locked plate");
    std::cout << "CAD checks passed" << std::endl;
}

GtkWindow* window_named(const char* title)
{
    auto windows = gtk_window_get_toplevels();
    for (unsigned i = 0; i < g_list_model_get_n_items(windows); ++i) {
        g_autoptr(GtkWindow) win = GTK_WINDOW(g_list_model_get_item(windows, i));
        if (!g_strcmp0(gtk_window_get_title(win), title))
            return win;
    }
    return nullptr;
}

void exercise_monitor_ui(Window& w, Test::MockPrinter& lan)
{
    using namespace App::Lan;
    auto menu    = GTK_MENU_BUTTON(w.get("printer-button"));
    auto actions = GTK_MENU_BUTTON(w.get("printer-actions"));
    auto popup   = w.widget("printer-selector");
    auto visible = [&](const char* id) { return gtk_widget_get_visible(w.widget(id)); };
    auto text    = [&](const char* id) { return std::string(gtk_label_get_text(GTK_LABEL(w.get(id)))); };
    auto click   = [&](const char* id) {
        auto button = w.widget(id);
        require(gtk_widget_get_mapped(button) && gtk_widget_is_sensitive(button), std::string("Unavailable button: ") + id);
        g_signal_emit_by_name(button, "clicked");
        pump(350);
    };
    auto dialog = [&] { return adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window())); };
    auto open   = [&] {
        gtk_menu_button_popup(menu);
        wait(w);
        require(gtk_widget_get_mapped(popup) && !dialog(), "Status popover interrupted work");
    };
    auto map          = G_ACTION_GROUP(w.window());
    auto progress     = w.widget("monitor-progress");
    auto pause        = w.widget("monitor-pause");
    auto stop         = w.widget("monitor-stop");
    auto job_hidden   = [&] { return !visible("monitor-progress") && !visible("monitor-pause") && !visible("monitor-stop"); };
    auto camera       = w.widget("monitor-camera");
    auto light        = GTK_TOGGLE_BUTTON(w.get("monitor-light"));
    auto light_ready  = [&] { return gtk_widget_get_mapped(GTK_WIDGET(light)) && gtk_widget_is_sensitive(GTK_WIDGET(light)); };
    auto open_actions = [&] {
        gtk_menu_button_popup(actions);
        pump(350);
        require(gtk_widget_get_mapped(w.widget("printer-actions-menu")) && !has_text(w.widget("printer-actions-menu"), "°C"),
                "Printer actions contain status details");
    };
    const bool playback     = Gnome::PrinterMonitor::video_available();
    auto camera_ready = [&] { return gtk_widget_get_mapped(camera) && gtk_widget_is_sensitive(camera); };
    require(gtk_widget_get_mapped(GTK_WIDGET(menu)) && gtk_widget_get_mapped(camera) && !camera_ready() &&
                text("printer-state") == "Offline" && !light_ready() && !lan.checks && job_hidden(),
            "Automatic printer connection");
    require(gtk_widget_is_ancestor(w.widget("printer-button"), w.widget("header")) && gtk_widget_is_ancestor(camera, w.widget("monitor")) &&
                gtk_widget_is_ancestor(GTK_WIDGET(light), w.widget("monitor")) && !w.get("printer-popover"),
            "Printer controls in the wrong toolbar");
    require(!g_strcmp0(gtk_button_get_icon_name(GTK_BUTTON(camera)), "camera-video-symbolic") &&
                !g_strcmp0(gtk_button_get_icon_name(GTK_BUTTON(light)), "display-brightness-symbolic"),
            "Expected icon-only camera and light buttons");
    gtk_test_accessible_assert_property(camera, GTK_ACCESSIBLE_PROPERTY_LABEL, "Printer Camera");
    gtk_test_accessible_assert_property(light, GTK_ACCESSIBLE_PROPERTY_LABEL, "Camera Light");
    check_tooltip(w, "monitor-camera", "No printer connected");
    check_tooltip(w, "monitor-light", "No printer connected");
    open();
    auto saved = row(popup, lan.address().c_str());
    require(saved && has_text(saved, "Not connected") && !has_text(saved, "°C") && !lan.checks, "Saved address implied a live connection");
    gtk_menu_button_popdown(menu);
    pump(300);
    auto idle    = lan.sample();
    auto job     = idle;
    job.status   = Status::Printing;
    job.task     = "mock-task";
    job.job      = "Tray.gcode";
    job.progress = 35;
    job.minutes  = 23;
    job.layer    = 70;
    job.total    = 200;
    job.nozzle   = 210;
    job.bed      = 60;
    lan.publish(job);
    g_action_group_activate_action(map, "sample", nullptr);
    g_action_group_activate_action(map, "printer-status", nullptr);
    wait(w);
    auto studio = row(popup, "Studio");
    require(lan.checks == 1 && lan.watching && !lan.streams && studio && has_text(studio, job.firmware) && has_text(studio, "210 °C") &&
                has_text(studio, "60 °C") && has_text(studio, "Busy") && has_text(studio, lan.address()),
            "Incomplete printer summary");
    require(gtk_widget_get_mapped(popup) && (camera_ready() == playback) && light_ready() && !w.get("printer-last") &&
                !button_named(popup, "Full Status") && !icon_button(popup, "display-brightness-symbolic"),
            "Duplicated monitor controls");
    capture(w, "printer-selector", 150, popup);
    lan.publish(idle);
    require(has_text(studio, "Free") && has_text(studio, "26 °C") && !has_text(studio, "210 °C") && !has_text(studio, "min left"),
            "Stale print readings in the list");
    gtk_menu_button_popdown(menu);
    pump(300);
    require(job_hidden() && !gtk_toggle_button_get_active(light) && lan.changes.empty(), "Unexpected idle controls");
    check_tooltip(w, "monitor-camera", playback ? "Show Printer Camera" : "This version of Slicer Klein can’t show the printer camera.");
    check_tooltip(w, "monitor-light", "Turn Printer Light On");
    click("monitor-light");
    require(lan.changes == std::vector<bool>{true} && !light_ready() && !lan.streams && !gtk_toggle_button_get_active(light),
            "Light should wait for confirmation without starting video");
    check_tooltip(w, "monitor-light", "Waiting for printer…");
    lan.confirm_light(true);
    require(light_ready() && gtk_toggle_button_get_active(light), "Missing toolbar light confirmation");
    check_tooltip(w, "monitor-light", "Turn Printer Light Off");
    capture(w, "printer-light");
    click("monitor-light");
    lan.confirm_light(false);
    require(light_ready() && gtk_toggle_button_get_active(light) && lan.changes == std::vector<bool>{true, false},
            "Refusal changed the light");
    adw_toast_overlay_dismiss_all(ADW_TOAST_OVERLAY(w.get("toasts")));
    lan.accessory(CameraAvailability::Present, {});
    require(!light_ready() && !gtk_toggle_button_get_active(light) && (camera_ready() == playback),
            "Absent light disabled camera or left toggle on");
    lan.publish(idle);
    require(light_ready() && lan.changes.size() == 2, "Synchronizing toolbar echoed a light change");
    capture(w, "printer-idle");
    auto check_layout = [&] {
        auto            root = GTK_WIDGET(w.window());
        graphene_rect_t bounds;
        require(gtk_widget_compute_bounds(camera, root, &bounds) && bounds.origin.x + bounds.size.width <= gtk_widget_get_width(root) &&
                    bounds.origin.y + bounds.size.height <= gtk_widget_get_height(root),
                "Camera outside the workspace");
        for (auto id : {"printer-selection", "printer-state", "monitor-value", "monitor-time"})
            if (gtk_widget_get_mapped(w.widget(id)))
                require(!pango_layout_is_ellipsized(gtk_label_get_layout(GTK_LABEL(w.get(id)))),
                        "Clipped " + std::string(id) + " " + text(id));
        for (auto id : {"monitor-progress", "monitor-pause", "monitor-stop", "monitor-light", "printer-actions"})
            if (visible(id))
                require(gtk_widget_compute_bounds(w.widget(id), root, &bounds) && bounds.origin.x >= 0 &&
                            bounds.origin.x + bounds.size.width <= gtk_widget_get_width(root),
                        "Printer action outside the workspace");
        if (visible("layer-bar"))
            require(gtk_widget_compute_bounds(w.widget("live"), root, &bounds) &&
                        bounds.origin.x + bounds.size.width <= gtk_widget_get_width(root) && gtk_widget_get_width(w.widget("layers")) > 80,
                    "Live clipped the layer controls");
        // A slice can still be cached after switching back to Prepare.
        auto            action = w.widget(visible("print") ? "print" : "primary");
        graphene_rect_t selector, primary;
        require(gtk_widget_compute_bounds(w.widget("printer-button"), root, &selector) &&
                    gtk_widget_compute_bounds(action, root, &primary) && selector.origin.x + selector.size.width <= primary.origin.x &&
                    primary.origin.x - selector.origin.x - selector.size.width < 18,
                "Printer selector separated from primary action");
    };
    check_layout();
    require(lan.watching && (camera_ready() == playback) && text("printer-state") == "Free" && text("printer-selection") == "Studio",
            "Idle status or selection lost");
    auto busy   = idle;
    busy.status = Status::Busy;
    lan.publish(busy);
    require(text("printer-state") == "Busy" && job_hidden(), "A busy printer implied an active print");
    auto unknown_job = job;
    unknown_job.task.clear();
    lan.publish(unknown_job);
    require(visible("monitor-progress") && !gtk_widget_is_sensitive(pause) && !gtk_widget_is_sensitive(stop),
            "Unidentified job enabled printer commands");
    lan.publish(job);
    pump(200);
    require(camera_ready() == playback, "Camera disappeared when a job started");
    require(!GTK_IS_BUTTON(progress) && gtk_widget_get_next_sibling(progress) == pause && gtk_widget_get_next_sibling(pause) == stop &&
                gtk_widget_get_next_sibling(stop) == camera && gtk_widget_get_mapped(pause) && gtk_widget_get_mapped(stop) &&
                gtk_widget_is_sensitive(pause) && gtk_widget_is_sensitive(stop),
            "Expected inline pause and stop before the camera");
    require(!g_strcmp0(gtk_button_get_icon_name(GTK_BUTTON(pause)), "media-playback-pause-symbolic") &&
                !g_strcmp0(gtk_button_get_icon_name(GTK_BUTTON(stop)), "media-playback-stop-symbolic"),
            "Missing print control icons");
    gtk_test_accessible_assert_property(pause, GTK_ACCESSIBLE_PROPERTY_LABEL, "Pause");
    gtk_test_accessible_assert_property(stop, GTK_ACCESSIBLE_PROPERTY_LABEL, "Stop Print");
    check_tooltip(w, "monitor-pause", "Pause…");
    check_tooltip(w, "monitor-stop", "Stop Print…");
    check_tooltip(w, "monitor-progress", "Studio\nPrinting  ·  35%  ·  Layer 70 / 200  ·  23 min left\nTray.gcode");
    auto printing = [&](const std::string& percent, double fraction) {
        return text("printer-state") == "Busy" && text("monitor-value") == percent && visible("monitor-bar") &&
               gtk_progress_bar_get_fraction(GTK_PROGRESS_BAR(w.get("monitor-bar"))) == fraction;
    };
    require(!dialog() && lan.watching && visible("monitor") && printing("35%", 0.35) && visible("monitor-progress"),
            "Missing live print progress");
    auto tip = gtk_widget_get_tooltip_text(w.widget("printer-button"));
    require(gtk_widget_is_ancestor(progress, w.widget("monitor")) && gtk_widget_get_mapped(w.widget("monitor-time")) &&
                has_text(w.widget("monitor"), visible("compact-header") ? "23 min" : "23 min left") &&
                (!tip || (!g_strstr_len(tip, -1, "35%") && !g_strstr_len(tip, -1, "min left") && !g_strstr_len(tip, -1, "Layer"))) &&
                !w.get("printer-time"),
            "Job monitoring belongs in the bottom toolbar");
    require(gtk_widget_get_mapped(w.widget("monitor-bar")), "Missing toolbar progress bar");
    capture(w, "printer-prepare");
    check_layout();
    g_action_group_activate_action(map, "slice", nullptr);
    wait(w);
    require(w.preview() && lan.watching && printing("35%", 0.35) && text("summary").find("layers") != std::string::npos,
            "Preview replaced the live print");
    auto live      = GTK_CHECK_BUTTON(w.get("live"));
    auto single    = GTK_CHECK_BUTTON(w.get("isolate"));
    auto layers    = GTK_RANGE(w.get("layers"));
    auto following = [&] { return gtk_check_button_get_active(live); };
    auto available = [&] { return gtk_widget_is_sensitive(GTK_WIDGET(live)); };
    auto layer     = [&] { return gtk_range_get_value(layers); };
    job.layer      = 5;
    lan.publish(job);
    require(!available() && !following(), "Live offered for a different layer count");
    job.total         = w.preview()->layers.size();
    auto other_model  = job;
    other_model.model = "Anycubic Kobra S1";
    lan.publish(other_model);
    require(!available() && !following(), "Live offered for a different printer model");
    unknown_job.layer.reset();
    unknown_job.total = 0;
    lan.publish(unknown_job);
    require(available() && !following(), "Cannot enable Live during warm-up");
    require(gtk_widget_grab_focus(GTK_WIDGET(live)) && gtk_widget_activate(GTK_WIDGET(live)), "Cannot activate Live from the keyboard");
    require(following() && layer() == *job.total, "Live moved the slider before the first layer report");
    capture(w, "printer-live-waiting");
    lan.publish(job);
    require(following() && layer() == 5 && text("layer-text").find("Layer 5 · ") == 0, "Live missed the first reported layer");
    capture(w, "printer-preview");
    capture(w, "toolbar-printing", 0, w.widget("monitor"));
    check_layout();
    gtk_check_button_set_active(single, true);
    job.layer     = 6;
    auto paused   = job;
    paused.status = Status::Paused;
    lan.publish(paused);
    require(following() && gtk_check_button_get_active(single) && layer() == 6, "Paused layer did not follow in Single layer");
    require(!g_strcmp0(gtk_button_get_icon_name(GTK_BUTTON(pause)), "media-playback-start-symbolic") && gtk_widget_is_sensitive(stop),
            "Paused job did not offer resume and stop");
    gtk_test_accessible_assert_property(pause, GTK_ACCESSIBLE_PROPERTY_LABEL, "Resume");
    check_tooltip(w, "monitor-pause", "Resume…");
    capture(w, "printer-paused");
    capture(w, "toolbar-paused", 0, w.widget("monitor"));
    check_layout();
    g_action_group_activate_action(map, "printer-status", nullptr);
    require(!dialog() && gtk_window_get_focus(w.window()) == pause && lan.checks == 1, "Status shortcut did not focus Resume");
    lan.publish(job);
    GtkWindow* viewer = nullptr;
    GtkWidget* bar    = nullptr;
    if (playback) {
        click("monitor-camera");
        viewer = camera_window();
        require(viewer && lan.streaming && !visible("printer-selector"), "Toolbar did not open camera");
        bar = descendant(GTK_WIDGET(viewer), GTK_TYPE_PROGRESS_BAR);
        require(bar && gtk_widget_get_mapped(bar) && gtk_progress_bar_get_fraction(GTK_PROGRESS_BAR(bar)) == 0.35,
                "Missing camera progress");
        capture(w, "printer-camera", 650, GTK_WIDGET(viewer));
    }
    job.progress = 42;
    job.minutes  = 20;
    job.layer    = 7;
    lan.publish(job);
    require(following() && layer() == 7 && (!playback || gtk_progress_bar_get_fraction(GTK_PROGRESS_BAR(bar)) == 0.42) &&
                printing("42%", 0.42) &&
                text("monitor-time").find(visible("compact-header") ? "20 min" : "20 min left") != std::string::npos,
            "Live views disagree");
    w.present();
    pump(350);
    gtk_range_set_value(layers, 2);
    job.layer = 8;
    lan.publish(job);
    require(!following() && layer() == 2, "Printer update overrode manual layer selection");
    gtk_check_button_set_active(live, true);
    lan.change_task();
    require(!following() && layer() == 8, "Live followed a replacement job");
    unknown_job.total.reset();
    unknown_job.layer = 7;
    lan.publish(unknown_job);
    gtk_check_button_set_active(live, true);
    require(following() && layer() == 7, "Cannot follow a job without a task ID");
    unknown_job.job   = "Next.gcode";
    unknown_job.layer = 1;
    lan.publish(unknown_job);
    require(!following() && layer() == 7, "Live followed a different file without a task ID");
    job.total.reset();
    lan.publish(job);
    require(available(), "Live required an optional layer total");
    gtk_check_button_set_active(live, true);
    for (double invalid : {0., 2.5, double(w.preview()->layers.size() + 1)}) {
        auto bad  = job;
        bad.layer = invalid;
        lan.publish(bad);
        require(available() && following() && layer() == 8, "Invalid layer interrupted Live or moved the slider");
    }
    lan.publish(job);
    adw_toggle_group_set_active(ADW_TOGGLE_GROUP(w.get("mode")), 0);
    require(!following(), "Live left active outside Preview");
    if (playback) {
        click("monitor-camera");
        require(camera_window() == viewer && lan.streams == 1 && lan.checks == 1, "Duplicate stream");
        auto strip = gtk_widget_get_ancestor(bar, GTK_TYPE_BUTTON);
        require(strip && gtk_widget_activate(strip), "Missing camera shortcut");
        pump(650);
        require(!dialog() && gtk_window_get_focus(w.window()) == pause && lan.controls.empty(), "Camera did not return to the toolbar");
        gtk_window_close(viewer);
        pump(350);
        require(!camera_window() && !lan.streaming && lan.watching && visible("monitor"), "Camera close lost the print");
    }
    job.status = Status::Paused;
    lan.publish(job);
    require(printing("Paused  42%", 0.42) && (camera_ready() == playback), "Paused job lost progress or the camera");
    adw_toggle_group_set_active(ADW_TOGGLE_GROUP(w.get("mode")), 1);
    gtk_check_button_set_active(live, true);
    job.progress.reset();
    job.layer.reset();
    job.minutes.reset();
    job.nozzle.reset();
    job.camera = CameraAvailability::Missing;
    lan.publish(job);
    require(available() && following() && layer() == 8, "Missing layer interrupted Live or moved the slider");
    open();
    studio = row(popup, "Studio");
    require(text("printer-state") == "Busy" && text("monitor-value") == "Paused" && !visible("monitor-bar") && !visible("monitor-time") &&
                text("monitor-time").empty() && studio && has_text(studio, "Nozzle  —") && gtk_widget_get_mapped(camera) &&
                !camera_ready() && light_ready(),
            "Missing reports left stale metrics or video controls");
    require(lan.watching, "Paused job lost its watch");
    job.error = 17;
    lan.publish(job);
    require(text("printer-state") == (visible("compact-header") ? "Error 17" : "Printer error 17") && has_text(studio, "Printer error 17"),
            "Printer error was hidden");
    job.layer = 9;
    lan.publish(job);
    require(following() && layer() == 9, "Live did not resume when layer reports returned");
    lan.disconnect();
    require(!available() && !following() && layer() == 9, "Live stayed on after connection loss");
    require(!lan.watching && text("printer-state") == (visible("compact-header") ? "Offline" : "Connection Lost") &&
                gtk_widget_has_css_class(w.widget("printer-state"), "error") && gtk_widget_get_mapped(camera) && !camera_ready(),
            "Stale connection");
    require(has_text(studio, "Connection Lost") && !has_text(studio, "°C") && !light_ready() && job_hidden(),
            "Stale readings or controls after disconnect");
    gtk_menu_button_popdown(menu);
    pump(350);
    open_actions();
    require(lan.checks == 1 && !visible("printer-spools"), "Unexpected automatic reconnect");
    job.error = 0;
    lan.publish(job);
    click("printer-reconnect");
    wait(w);
    require(lan.checks == 2 && lan.watching && text("printer-state") == "Busy" && text("monitor-value") == "Paused" &&
                !gtk_widget_has_css_class(w.widget("printer-state"), "error"),
            "Cannot reconnect");
    require(available() && !following(), "Reconnect silently resumed Live");
    gtk_check_button_set_active(live, true);
    lan.publish(idle);
    require(!available() && !following() && layer() == 9, "Live did not stop when the job ended");
    lan.publish(job);
    open_actions();
    click("printer-disconnect");
    require(!lan.watching && text("printer-state") == "Offline" && !camera_ready() && lan.controls.empty() && lan.changes.size() == 2,
            "Disconnect sent a command");
    lan.publish(idle);
    open_actions();
    require(!lan.watching && lan.checks == 2, "Opening details reconnected");
    click("printer-reconnect");
    wait(w);
    require(lan.watching && text("printer-state") == "Free" && (camera_ready() == playback), "Idle printer unavailable");
    if (playback) {
        click("monitor-camera");
        require(camera_window() && lan.streaming && lan.watching, "Idle camera did not retain the session");
        gtk_window_close(camera_window());
        pump(400);
        require(lan.watching && !lan.streaming && camera_ready(), "Idle camera did not close cleanly");
    }
    open_actions();
    capture(w, "printer-actions", 200, w.widget("printer-actions-menu"));
    click("printer-spools");
    require(dialog() && lan.watching && !visible("printer-actions-menu"), "Mapping did not retain the session");
    auto apply   = button_named(GTK_WIDGET(dialog()), "Apply Colors");
    auto mapping = descendant(GTK_WIDGET(dialog()), ADW_TYPE_COMBO_ROW);
    require(apply && mapping && !gtk_widget_is_sensitive(apply), "Missing spool mapping");
    adw_combo_row_set_selected(ADW_COMBO_ROW(mapping), 1);
    require(gtk_widget_is_sensitive(apply), "Mapping a color did not enable Apply");
    auto changed                = idle;
    changed.slots.front().color = "#000000";
    lan.publish(changed);
    require(!gtk_widget_is_sensitive(apply) && !gtk_widget_is_sensitive(mapping), "Stale spools are still actionable");
    adw_dialog_close(dialog());
    pump(550);
    require(lan.watching && (camera_ready() == playback), "Spool dialog dropped the printer");
    open_actions();
    click("printer-disconnect");
    require(!lan.watching && !lan.selected && !camera_ready() && !dialog(), "Disconnected session leaked");
}

void exercise_monitor(Window& w, Test::MockPrinter& lan)
{
    using namespace App::Lan;
    auto map = G_ACTION_GROUP(w.window());
    auto act = [&](const char* command) {
        require(g_action_group_get_action_enabled(map, command), command);
        g_action_group_activate_action(map, command, nullptr);
        pump(450);
    };
    // GtkButton activation delays the click and can lose it during a dialog transition.
    auto click = [](GtkWidget* button, const char* message) {
        require(GTK_IS_BUTTON(button) && wait_until([&] { return gtk_widget_get_mapped(button) && gtk_widget_is_sensitive(button); }),
                message);
        g_signal_emit_by_name(button, "clicked");
    };
    require(!g_action_group_get_action_enabled(map, "printer-status") && !lan.checks, "First use tried to open a printer");
    auto button = GTK_MENU_BUTTON(w.get("printer-button"));
    gtk_menu_button_popup(button);
    click(w.widget("printer-setup"), "First use did not offer printer setup");
    auto dialog = [&] { return adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window())); };
    require(wait_until(dialog) && !lan.checks, "Expected printer setup before connecting");
    auto hosts = row(GTK_WIDGET(dialog()), "Printer IP addresses");
    require(GTK_IS_EDITABLE(hosts), "Missing IP field");
    gtk_editable_set_text(GTK_EDITABLE(hosts), lan.address().c_str());
    click(adw_dialog_get_default_widget(dialog()), "Cannot check address");
    require(wait_until([&] { return lan.watching; }) && lan.checks == 1, "Did not connect to the selected printer");
    auto popup = w.widget("printer-selector");
    auto open  = w.widget("monitor-camera");
    require(wait_until([&] { return !dialog() && !gtk_widget_get_mapped(popup); }), "Printer setup stayed open");
    require(wait_until([&] { return gtk_widget_get_mapped(open); }), "Missing camera shortcut");
    auto open_camera = [&] {
        require(gtk_widget_get_mapped(open) && gtk_widget_is_sensitive(open), "Camera unavailable");
        g_signal_emit_by_name(open, "clicked");
    };
    std::string address;
    std::ifstream(Gnome::config_directory() / "last-printer") >> address;
    require(address == lan.address(), "Wrong saved printer");
    lan.accessory(CameraAvailability::Unknown, {});
    require(!gtk_widget_is_sensitive(open), "Unknown camera enabled");
    lan.accessory(CameraAvailability::Missing, {});
    require(!gtk_widget_is_sensitive(open) && gtk_widget_get_mapped(open), "Missing camera enabled or hidden");
    capture(w, "lan-no-camera");
    lan.accessory(CameraAvailability::Present, {});
    if (g_getenv("SLICER_TEST_NO_VIDEO"))
        require(!Gnome::PrinterMonitor::video_available(), "Expected the GTK fallback player");
#ifdef __APPLE__
    else
        require(Gnome::PrinterMonitor::video_available(), "Mac camera player unavailable");
#endif
    if (!Gnome::PrinterMonitor::video_available()) {
        require(!gtk_widget_is_sensitive(open), "Camera enabled without video playback");
        check_tooltip(w, "monitor-camera", "This version of Slicer Klein can’t show the printer camera.");
        g_signal_emit_by_name(open, "clicked");
        require(!camera_window() && !lan.streams && lan.watching, "Unavailable camera started streaming or lost the printer");
        capture(w, "no-video");
        return;
    }
    require(gtk_widget_is_sensitive(open), "Camera still disabled");
    capture(w, "lan-status");
    open_camera();
    pump(500);
    auto win = camera_window();
    require(win && !gtk_window_get_modal(win) && gtk_window_get_resizable(win), "Camera not detachable");
    auto video = GTK_WIDGET(win);
    require(!descendant(video, GTK_TYPE_DROP_DOWN), "Unexpected camera playback setting");
    require(lan.streams == 1, "Opening the camera should start one stream");
    auto picture  = GTK_PICTURE(descendant(video, GTK_TYPE_PICTURE));
    auto wait_for = [](auto ready, const char* message, int seconds = 8) {
        auto deadline = g_get_monotonic_time() + seconds * G_TIME_SPAN_SECOND;
        while (!ready() && g_get_monotonic_time() < deadline)
            pump(25);
        require(ready(), message);
    };
    auto playing = [](GtkPicture* view) {
        auto image = gtk_picture_get_paintable(view);
        if (!GTK_IS_MEDIA_FILE(image))
            return false;
        auto stream = GTK_MEDIA_STREAM(image);
        return gtk_media_stream_is_prepared(stream) && gtk_media_stream_get_playing(stream) && gtk_media_stream_has_video(stream) &&
               gtk_media_stream_get_muted(stream) && gdk_paintable_get_intrinsic_width(image) == 1280 &&
               gdk_paintable_get_intrinsic_height(image) == 720 && gtk_widget_get_mapped(GTK_WIDGET(view)) &&
               gtk_picture_get_content_fit(view) == GTK_CONTENT_FIT_CONTAIN;
    };
    wait_for([&] { return playing(picture); }, "GTK did not play the native camera stream");
    g_autoptr(GtkMediaStream) original = GTK_MEDIA_STREAM(g_object_ref(gtk_picture_get_paintable(picture)));
    require(gtk_media_file_get_input_stream(GTK_MEDIA_FILE(original)), "Camera bypassed the checked stream");
    wait_for([&] { return gtk_media_stream_get_timestamp(original) > 0; }, "Camera video did not advance");
    auto light = GTK_TOGGLE_BUTTON(icon_button(video, "display-brightness-symbolic"));
    require(light && !gtk_widget_is_sensitive(GTK_WIDGET(light)), "Unreported light enabled");
    lan.accessory(CameraAvailability::Present, false);
    require(!gtk_toggle_button_get_active(light) && gtk_widget_is_sensitive(GTK_WIDGET(light)), "Initial light mismatch");
    gtk_toggle_button_set_active(light, true);
    require(!gtk_widget_is_sensitive(GTK_WIDGET(light)) && lan.changes == std::vector<bool>{true}, "Light change was not serialized");
    lan.confirm_light(true);
    require(gtk_toggle_button_get_active(light) && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(w.get("monitor-light"))),
            "Light on state missing from toolbar or viewer");
    capture(w, "lan-camera", 350, video);
    gtk_toggle_button_set_active(light, false);
    lan.confirm_light(false);
    require(gtk_toggle_button_get_active(light), "Refused light state retained");
    gtk_toggle_button_set_active(light, false);
    lan.confirm_light(true);
    require(!gtk_toggle_button_get_active(light), "Light off state missing");
    lan.accessory(CameraAvailability::Present, true);
    require(gtk_toggle_button_get_active(light) && lan.changes == std::vector<bool>{true, false, false}, "Remote update echoed a command");
    // The kiosk compositor forces every toplevel fullscreen. With a normal
    // desktop compositor exercise the full round trip as well.
    auto toggle = [&](GtkWidget* button, [[maybe_unused]] bool enter) {
#ifdef __APPLE__
        return mac_toggle_fullscreen(win, button, enter);
#else
        if (!gtk_widget_activate(button))
            return false;
        pump(550);
        return true;
#endif
    };
    bool kiosk = gtk_window_is_fullscreen(win);
    if (!kiosk) {
        auto fullscreen = icon_button(video, "view-fullscreen-symbolic");
        require(fullscreen && toggle(fullscreen, true), "Missing fullscreen");
    }
    auto restore = icon_button(video, "view-restore-symbolic");
    require(gtk_window_is_fullscreen(win) && restore && toggle(restore, false), "Cannot restore camera");
    if (!kiosk)
        require(!gtk_window_is_fullscreen(win), "Failed to leave fullscreen");

    w.present();
    pump(600);
    act("sample");
    require(w.project().plate().parts.size() == 1 && lan.streaming && lan.watching, "Camera blocked Prepare or closed with status");
    act("printer-status");
    require(lan.checks == 1 && lan.streams == 1 && camera_window() == win, "Reopened a live session");
    require(gtk_widget_get_mapped(popup) && !icon_button(popup, "display-brightness-symbolic"), "Duplicated light control");
    open_camera();
    pump(500);
    require(lan.streams == 1 && camera_window() == win, "Second camera opened");

    auto status     = ADW_STATUS_PAGE(descendant(video, ADW_TYPE_STATUS_PAGE));
    auto retry      = button_named(video, "Try Again");
    auto diagnostic = [&](const char* title, int seconds = 8) {
        wait_for([&] { return !g_strcmp0(adw_status_page_get_title(status), title); }, title, seconds);
        require(!gtk_picture_get_paintable(picture) && !lan.streaming && gtk_widget_get_visible(retry), "A failed stream remained active");
    };
    auto restart = [&] {
        auto count = lan.streams;
        require(gtk_widget_activate(retry), "Cannot retry camera");
        wait_for([&] { return lan.streams == count + 1; }, "Retry did not start one stream");
    };
    lan.end_video();
    diagnostic("Video Interrupted");
    require(!gtk_media_file_get_input_stream(GTK_MEDIA_FILE(original)), "Ended player kept the stream");
    capture(w, "lan-interrupted", 300, video);
    for (auto [error, title] :
         std::initializer_list<std::pair<CameraError, const char*>>{{CameraError::Missing, "Camera Not Detected"},
                                                                    {CameraError::Stream, "Video Unavailable"},
                                                                    {CameraError::Connection, "Cannot Reach Camera"},
                                                                    {CameraError::NoDecoder, "Video Playback Unavailable"}}) {
        lan.camera_error = error;
        restart();
        diagnostic(title);
    }
    lan.camera_error.reset();
    lan.invalid_video = true;
    restart();
    diagnostic("Cannot Play Video");
    capture(w, "lan-decoder", 400, video);
    lan.invalid_video = false;
    restart();
    wait_for([&] { return playing(picture); }, "Retry did not resume live playback");
    g_object_notify(G_OBJECT(original), "ended");
    require(playing(picture), "Stale notification stopped the new stream");
    // No EOF this time. A frozen picture must not stay on screen as live video.
    diagnostic("Video Interrupted", 23);
    restart();
    wait_for([&] { return playing(picture); }, "No video after a stall");
    lan.disconnect();
    require(!g_strcmp0(adw_status_page_get_title(status), "Connection Lost") && !gtk_widget_get_visible(retry) &&
                !gtk_widget_is_sensitive(GTK_WIDGET(light)) && gtk_widget_has_css_class(w.widget("printer-state"), "error"),
            "Lost connection left stale controls");
    pump(500);
    gtk_window_close(win);
    pump(400);
    require(!camera_window() && !lan.watching && lan.releases == 1, "Camera leaked its session");
    gtk_menu_button_popup(GTK_MENU_BUTTON(w.get("printer-actions")));
    pump(350);
    require(gtk_widget_get_mapped(w.widget("printer-reconnect")) && gtk_widget_activate(w.widget("printer-reconnect")), "Cannot reconnect");
    pump(480);
    wait(w);
    require(lan.checks == 2 && lan.watching, "Direct status did not reconnect");
    open_camera();
    pump(450);
    require(lan.streaming && camera_window(), "Missing camera after reconnect");
    auto reconnected = GTK_PICTURE(descendant(GTK_WIDGET(camera_window()), GTK_TYPE_PICTURE));
    wait_for([&] { return playing(reconnected); }, "No video after reconnect");
    pump(3500); // Leave the writer open after the last encoded frame.
    require(playing(reconnected), "Writer closed before the stall test");
    auto before = g_get_monotonic_time();
    gtk_window_close(camera_window());
    require(g_get_monotonic_time() - before < 2 * G_TIME_SPAN_SECOND, "Stalled stream blocked close");
    pump(550);
    require(!camera_window() && !lan.streaming && lan.watching && lan.releases == 1, "Camera dismissal disconnected the printer");
    act("printer-status");
    wait(w);
    if (!kiosk)
        capture(w, "lan-after-camera");
    open_camera();
    pump(450);
    require(lan.streaming && camera_window(), "Missing camera before shutdown");
    // Leave the viewer open to exercise shutdown via the main window.
}

GtkWidget* label_named(GtkWidget* root, const std::string& text)
{
    if (GTK_IS_LABEL(root) && text == gtk_label_get_text(GTK_LABEL(root)))
        return root;
    for (GtkWidget* child = gtk_widget_get_first_child(root); child; child = gtk_widget_get_next_sibling(child))
        if (auto match = label_named(child, text))
            return match;
    return nullptr;
}

// GTK runs application accelerators before the focused widget. A key that also
// edits text must wait until a text field has declined it.
void check_text_shortcuts(Window& w)
{
    std::map<std::string, std::string> bubbling;
    g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(GTK_WIDGET(w.window()));
    for (unsigned i = 0; i < g_list_model_get_n_items(controllers); ++i) {
        g_autoptr(GObject) item = G_OBJECT(g_list_model_get_item(controllers, i));
        if (!GTK_IS_SHORTCUT_CONTROLLER(item) || gtk_event_controller_get_propagation_phase(GTK_EVENT_CONTROLLER(item)) != GTK_PHASE_BUBBLE)
            continue;
        for (unsigned j = 0; j < g_list_model_get_n_items(G_LIST_MODEL(item)); ++j) {
            g_autoptr(GtkShortcut) shortcut = GTK_SHORTCUT(g_list_model_get_item(G_LIST_MODEL(item), j));
            auto action                     = gtk_shortcut_get_action(shortcut);
            if (!GTK_IS_NAMED_ACTION(action))
                continue;
            g_autofree char* trigger = gtk_shortcut_trigger_to_string(gtk_shortcut_get_trigger(shortcut));
            bubbling[gtk_named_action_get_action_name(GTK_NAMED_ACTION(action))] = trigger;
        }
    }
    auto app = gtk_window_get_application(w.window());
    for (auto [action, key] : std::initializer_list<std::pair<const char*, const char*>>{{"win.delete", "Delete"},
                                                                                         {"win.home", "Home"},
                                                                                         {"win.select-all", "<Control>a"},
                                                                                         {"win.copy", "<Control>c"},
                                                                                         {"win.cut", "<Control>x"},
                                                                                         {"win.paste", "<Control>v"},
                                                                                         {"win.undo", "<Control>z"},
                                                                                         {"win.redo", "<Shift><Control>z"}}) {
        g_auto(GStrv) global = gtk_application_get_accels_for_action(app, action);
        std::string expected = key;
#ifdef __APPLE__
        if (auto pos = expected.find("<Control>"); pos != std::string::npos)
            expected.replace(pos, 9, "<Meta>");
        if (expected == "Delete")
            expected = "BackSpace|Delete";
#endif
        require(!global[0] && bubbling[action] == expected, std::string("Shortcut takes a key from text fields: ") + action);
    }
}

// Closing waits for work in flight and must not hide a failure.
void exercise_lifecycle(Window& w, Test::MockPrinter& lan)
{
    auto map    = G_ACTION_GROUP(w.window());
    auto dialog = [&] { return adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window())); };
    auto act    = [&](const char* name) {
        require(g_action_group_get_action_enabled(map, name), std::string("Disabled: ") + name);
        g_action_group_activate_action(map, name, nullptr);
        wait(w);
    };
    auto dismiss = [&] {
        require(dialog(), "No dialog to dismiss");
        adw_dialog_close(dialog());
        require(wait_until([&] { return !dialog(); }), "Dialog did not close");
        pump(300);
    };
    check_text_shortcuts(w);

    // Names come from files and printers. They are not markup.
    const std::string name = "Nut & <Bolt>.stl";
    auto              file = App::fs::path(g_get_user_config_dir()) / name;
    App::write_stl(file, App::sample_part());
    w.open({file});
    wait(w);
    act("details");
    require(label_named(GTK_WIDGET(dialog()), name), "Model name was parsed as markup");
    dismiss();

    // A saved project closes without questions, so an error is easy to lose.
    auto saved = App::fs::path(g_get_user_config_dir()) / "saved.3mf";
    App::save_project(saved, w.project());
    act("undo");
    w.open({saved});
    wait(w);
    act("slice");
    require(w.preview() && g_strcmp0(gtk_window_get_title(w.window()), "saved.3mf — Slicer Klein") == 0, "Expected a clean sliced project");
    auto expect_error = [&](const std::string& body) {
        wait(w);
        require(gtk_window_get_application(w.window()), "Window closed over an unread error: " + body);
        require(ADW_IS_ALERT_DIALOG(dialog()) &&
                    std::string(adw_alert_dialog_get_body(ADW_ALERT_DIALOG(dialog()))).find(body) != std::string::npos,
                "Missing error: " + body);
    };
    w.export_result(App::fs::path(g_get_user_config_dir()) / "missing" / "out.gcode");
    require(w.working(), "Export did not start");
    gtk_window_close(w.window());
    expect_error("missing");
    dismiss();

    auto reconnect = [&] {
        act("printer-status");
        gtk_menu_button_popdown(GTK_MENU_BUTTON(w.get("printer-button")));
        pump(300);
    };
    reconnect();
    lan.load_color(App::Lan::slice_paints(w.preview()->gcode).front().color);
    lan.publish(lan.sample());
    act("print");
    require(wait_until([&] { return dialog() != nullptr; }), "Missing print review");
    auto review = GTK_WIDGET(dialog());
    adw_switch_row_set_active(ADW_SWITCH_ROW(row(review, "Bed clear, nozzle and spools checked")), true);
    adw_combo_row_set_selected(ADW_COMBO_ROW(descendant(review, ADW_TYPE_COMBO_ROW)), 1);
    lan.defer_command = true;
    lan.print_error   = App::Lan::Error::Uncertain;
    require(gtk_widget_activate(button_named(review, "Start Print")), "Cannot start the simulated print");
    require(wait_until([&] { return w.working() && lan.print_attempts == 1; }), "Transfer not in flight");
    gtk_window_close(w.window());
    pump(300);
    require(gtk_window_get_application(w.window()) && w.working(), "Closing abandoned a transfer");
    lan.finish_command();
    expect_error("The job may already be running");
    capture(w, "close-unconfirmed");
    require(lan.print_attempts == 1, "Retried an uncertain print");
    dismiss();

    // The mock started printing despite the missing acknowledgement.
    // A close request during Pause must also leave a failed command visible.
    reconnect();
    lan.defer_command = true;
    require(gtk_widget_activate(w.widget("monitor-pause")), "Cannot pause after reconnect");
    require(wait_until([&] { return ADW_IS_ALERT_DIALOG(dialog()); }), "Missing pause confirmation");
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(dialog()), "apply");
    dismiss();
    require(w.working(), "Pause did not start");
    gtk_window_close(w.window());
    lan.finish_command();
    expect_error("No confirmation from the printer");
    require(!lan.watching && !gtk_widget_get_mapped(w.widget("monitor-pause")) &&
                lan.controls == std::vector<App::Lan::Action>{App::Lan::Action::Pause},
            "Unconfirmed pause was retried or left stale controls");
    dismiss();

    // Without a failure the postponed close still happens.
    w.export_result(App::fs::path(g_get_user_config_dir()) / "out.gcode");
    gtk_window_close(w.window());
    wait(w);
    require(!gtk_window_get_application(w.window()), "Window stayed open after the work finished");
}

#ifdef __APPLE__
// Run in the relocated bundle too. These streams bypass the transport, so
// exercise malformed FLV tags as well as a real VideoToolbox decode.
void exercise_mac_camera()
{
    auto play = [](const std::string& data) {
        g_autoptr(GBytes) bytes       = g_bytes_new(data.data(), data.size());
        g_autoptr(GInputStream) input = g_memory_input_stream_new_from_bytes(bytes);
        auto player                   = Gnome::mac_camera(input);
        gtk_media_stream_play(player);
        return player;
    };
    auto rejects = [&](const std::string& data, GIOErrorEnum reason = G_IO_ERROR_INVALID_DATA) {
        g_autoptr(GtkMediaStream) player = play(data);
        require(wait_until([&] { return gtk_media_stream_get_error(player); }) &&
                    g_error_matches(gtk_media_stream_get_error(player), G_IO_ERROR, reason),
                "Unexpected camera diagnostic for malformed input");
    };
    using namespace std::string_literals;
    const auto header = "FLV\x01\x01\0\0\0\x09\0\0\0\0"s;
    auto       video  = [&](const std::string& payload) {
        return header + "\x09\0\0"s + char(payload.size()) + std::string(7, '\0') + payload + std::string(3, '\0') +
               char(11 + payload.size());
    };
    rejects(header + "\x09\xff\xff\xff"s + std::string(7, '\0'));    // Oversize tag.
    rejects(video("\x17\x00\0\0\0\x01\x42\0\x1f\xff\xe1\xff\xff"s)); // Truncated parameter set.
    rejects(video("\x17\x01\0\0\0\0\0\0\x01\x65"s));                 // No sequence header.
    rejects(video("\x12\0\0\0\0"s), G_IO_ERROR_NOT_SUPPORTED);

    std::ifstream file(TEST_DATA_DIR "/camera.flv", std::ios::binary);
    std::string   clip(std::istreambuf_iterator<char>(file), {});
    // Repeat the sequence header, as a camera can do before a key frame.
    auto config = clip.find("\x17\0\0\0\0\x01"s);
    auto sample = clip.find("\x17\x01\0\0\0"s, config);
    require(config != std::string::npos && config >= 11 && sample != std::string::npos, "Missing AVC fixture");
    auto invalid = clip;
    invalid.replace(sample + 5, 4, 4, char(0xff)); // NAL unit longer than the packet.
    rejects(invalid);

    // Join between key frames, then damage a frame. Both resume with the key
    // frame of the repeated clip and reach its last frame at 2.9 s.
    auto recovers = [&](std::string data, const char* message) {
        data += clip.substr(header.size());
        g_autoptr(GtkMediaStream) player = play(data);
        require(wait_until([&] { return gtk_media_stream_get_ended(player) || gtk_media_stream_get_error(player); }) &&
                    !gtk_media_stream_get_error(player) && gtk_media_stream_get_timestamp(player) == 2900000,
                message);
    };
    auto delta = clip.find("\x27\x01\0\0\0"s, sample);
    require(delta != std::string::npos, "Missing delta frame in AVC fixture");
    auto joined = clip;
    joined.erase(sample - 11, delta - sample);
    recovers(joined, "Camera did not recover from joining between key frames");
    auto damaged = clip;
    damaged.replace(delta + 10, 100, 100, char(0xff));
    recovers(damaged, "Camera did not recover from a damaged frame");

    clip.insert(sample - 11, clip.substr(config - 11, sample - config));
    g_autoptr(GtkMediaStream) player = play(clip);
    require(wait_until([&] { return gtk_media_stream_get_timestamp(player) >= 200000; }), "Mac camera did not advance");
    require(gtk_media_stream_is_prepared(player) && gdk_paintable_get_intrinsic_width(GDK_PAINTABLE(player)) == 1280,
            "Missing native camera image");
    gtk_media_file_clear(GTK_MEDIA_FILE(player));
    pump(150);
    require(!gtk_media_stream_is_prepared(player) && !gtk_media_stream_get_error(player) &&
                gdk_paintable_get_intrinsic_width(GDK_PAINTABLE(player)) == 0,
            "A cancelled decoder updated the cleared player");
}

void exercise_mac_menus(GtkApplication* app)
{
    g_object_set(gtk_settings_get_default(), "gtk-enable-animations", false, nullptr);
    Gnome::Session session(app);
    g_application_activate(G_APPLICATION(app));
    pump(550);
    auto w = session.current();
    require(w, "No project window");
    check_text_shortcuts(*w);
    auto menu = [w](const char* title, const char* item, const char* key, bool run = false) {
        auto surface = gtk_native_get_surface(GTK_NATIVE(w->window()));
        require(mac_menu_item(surface, title, item, key, run), std::string("Unavailable native command or shortcut: ") + item);
    };
    menu("File", "Open…", "o");
    menu("File", "Save Project", "s");
    menu("File", "Export G-code…", "e");
    menu("File", "Print…", "p");
    menu("Edit", "Copy", "c");
    menu("View", "Fit Models", "0");
    menu("Design", "Add Shape…", nullptr);
    menu("Plate", "Slice Plate", nullptr);
    require(!g_strrstr(gtk_widget_get_tooltip_text(w->widget("open")), "Ctrl"), "Wrong modifier in tooltip");
    auto dialog  = [&] { return adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w->window())); };
    auto dismiss = [&] {
        require(wait_until([&] { return dialog() != nullptr; }), "Expected an open dialog");
        adw_dialog_close(dialog());
        require(wait_until([&] { return !dialog(); }), "Dialog did not close");
    };
    menu(nullptr, "Settings…", ",", true);
    dismiss();
    menu("Help", "Keyboard Shortcuts", nullptr, true);
    require(wait_until([&] { return ADW_IS_SHORTCUTS_DIALOG(dialog()); }), "Missing shortcuts");
    capture(*w, "mac-shortcuts");
    dismiss();
    auto group = G_ACTION_GROUP(w->window());
    g_action_group_activate_action(group, "sample", nullptr);
    require(w->project().plate().parts.size() == 1 && g_action_group_get_action_enabled(group, "undo"), "Sample did not enable Undo");
    menu("Edit", "Undo", "z", true);
    require(wait_until([&] { return w->project().plate().parts.empty(); }), "Edit → Undo did not undo the model");
    menu("Edit", "Redo", "z", true);
    require(wait_until([&] { return w->project().plate().parts.size() == 1; }), "Edit → Redo did not restore the model");
    auto form  = adw_dialog_new();
    auto entry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(entry), "Key Tag");
    adw_dialog_set_child(form, entry);
    adw_dialog_present(form, GTK_WIDGET(w->window()));
    require(wait_until([&] { return gtk_widget_get_mapped(entry); }) && gtk_widget_grab_focus(entry), "Cannot focus the text field");
    gtk_editable_set_position(GTK_EDITABLE(entry), -1);
    menu("Edit", "Select All", "a", true);
    int start, end;
    require(wait_until([&] { return gtk_editable_get_selection_bounds(GTK_EDITABLE(entry), &start, &end) && start == 0 && end == 7; }),
            "Model selection stole Select All");
    dismiss();
    menu("File", "Close", "w", true);
    require(wait_until([&] { return ADW_IS_ALERT_DIALOG(dialog()); }), "Close lost unsaved work");
    dismiss();
    Window second(app);
    second.present();
    g_action_group_activate_action(G_ACTION_GROUP(second.window()), "sample", nullptr);
    wait(second);
    g_action_group_activate_action(G_ACTION_GROUP(app), "quit", nullptr);
    pump(450);
    AdwDialog* other = nullptr;
    require(wait_until([&] {
                other = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(second.window()));
                return ADW_IS_ALERT_DIALOG(dialog()) && ADW_IS_ALERT_DIALOG(other);
            }),
            "Quit lost unsaved work");
    adw_dialog_close(other);
    gtk_window_destroy(second.window());
    dismiss();
    require(session.current() == w && !w->project().plate().parts.empty(), "Cancelling Quit closed the project");
    gtk_window_destroy(w->window());
    pump(250);
}

void exercise_setup(GtkApplication* app, const App::fs::path& vendor)
{
    Gnome::Session session(app);
    auto           folder  = Gnome::config_directory();
    auto           invalid = folder / "Wrong.app";
    App::fs::create_directories(invalid);
    std::ofstream(folder / "anycubic-app") << invalid.string();
    // Ignore an installation on the computer that runs the test.
    static const auto applications = (folder / "Applications").string();
    App::Anycubic::applications    = applications.c_str();

    auto mesh = folder / "Key tag.stl";
    App::write_stl(mesh, App::sample_part());
    g_autoptr(GFile) file = g_file_new_for_path(mesh.c_str());
    g_application_open(G_APPLICATION(app), &file, 1, "");
    g_application_activate(G_APPLICATION(app));
    pump(550);
    auto setup = GTK_WIDGET(gtk_application_get_active_window(app));
    require(setup && !session.current() && g_list_length(gtk_application_get_windows(app)) == 1, "Missing or duplicate setup window");
    bool german = g_getenv("SLICER_TEST_GERMAN") != nullptr;
    require(has_text(setup, german ? "Ordner „Programme“" : "drag it to Applications"), "Missing installation instructions");
    if (auto dir = g_getenv("SLICER_SCREENSHOTS")) {
        g_autoptr(GdkTexture) image = snapshot_widget(setup, "first-launch");
        auto path                   = App::fs::path(dir) / (german ? "de-first-launch.png" : "first-launch.png");
        require(gdk_texture_save_to_png(image, path.c_str()), "Cannot save setup screenshot");
    }
    auto choose = button_named(setup, german ? "Anycubic Slicer Next auswählen…" : "Choose Anycubic Slicer Next…");
    auto retry  = button_named(setup, german ? "Erneut versuchen" : "Try Again");
    require(choose && retry && gtk_widget_activate(choose) && wait_until(mac_app_picker), "No native app picker");
    mac_finish_picker(false);
    require(wait_until([] { return !mac_app_picker(); }) && !session.current(), "Cancelling chose an application");
    auto error = german ? "Druckerprofile nicht laden" : "couldn’t load Anycubic Slicer Next";
    require(gtk_widget_activate(retry) && wait_until([&] { return has_text(setup, error); }),
            "Retry did not explain the missing installation");
    require(!App::Anycubic::remember(invalid) && !App::Anycubic::ready(), "Accepted an unrelated app");
    require(gtk_widget_activate(choose) && wait_until(mac_app_picker), "Cannot reopen the application picker");
    mac_select_application(vendor.c_str());
    mac_finish_picker(true);
    require(wait_until([&] { return session.current(); }), "Choosing the app did not open the editor");
    require(App::Anycubic::engine() == vendor / "Contents/MacOS/Test Engine", "Did not remember the selected installation");
    require(!App::Anycubic::remember(invalid) && App::Anycubic::ready(), "A bad selection replaced a working installation");
    auto current = session.current();
    wait(*current);
    require(current->project().plate().parts.size() == 1 && current->project().plate().parts.front().source == mesh,
            "Lost the initial open request during setup");
    gtk_window_destroy(current->window());
    pump(250);

    // The saved app breaks, then the user installs it again in Applications.
    auto damaged = folder / "Damaged.app";
    auto copy    = [&](const App::fs::path& to) { App::fs::copy(vendor, to, App::fs::copy_options::recursive); };
    copy(damaged);
    require(App::Anycubic::remember(damaged) && App::Anycubic::ready(), "Cannot choose the second app");
    App::fs::remove_all(damaged / "Contents/Resources");
    require(!App::Anycubic::ready(), "Accepted an app without profiles");
    auto installed = App::fs::path(applications) / "AnycubicSlicerNext.app";
    App::fs::create_directories(installed.parent_path());
    copy(installed);
    require(App::Anycubic::ready() && App::Anycubic::engine() == installed / "Contents/MacOS/Test Engine",
            "A damaged app hides the one in Applications");
    App::Anycubic::applications = "/Applications";
}
#endif

void exercise_open(GtkApplication* app)
{
    Gnome::Session session(app);
    auto           folder   = App::fs::path(g_get_user_config_dir());
    auto           first    = folder / "Key tag.3mf";
    auto           second   = folder / "Cube & stand.3MF";
    auto           mesh     = folder / "Key tag.STL";
    auto           cube     = folder / "Cube.stl";
    auto           original = App::Profiles(App::Anycubic::profiles()).defaults();
    original.plate().parts.push_back(App::sample_part());
    original.plate().parts.front().place(130, 130);
    original.overrides["wall_loops"] = "3";
    App::save_project(first, original);
    auto incoming                        = original;
    incoming.plate().parts               = {App::load_mesh(App::fs::path(TEST_DATA_DIR) / "20mm_cube.obj")};
    incoming.plate().parts.front().scale = 1.5;
    incoming.plates.push_back({"Other", {App::sample_part()}, 0});
    incoming.overrides["wall_loops"]         = "5";
    incoming.commands["machine_start_gcode"] = "; from incoming project";
    incoming.plate().custom[1]               = "; layer action";
    App::save_project(second, incoming);
    App::write_stl(mesh, original.plate().parts.front());
    App::write_stl(cube, incoming.plate().parts.front());
    auto send = [&](const App::fs::path& path) {
        g_autoptr(GFile) file = g_file_new_for_path(path.c_str());
        g_application_open(G_APPLICATION(app), &file, 1, "");
        pump(420);
    };
    send(first);
    auto current = session.current();
    require(current, "No project window for the initial desktop open");
    wait(*current);
    auto actions = G_ACTION_GROUP(current->window());
    auto act     = [&](const char* name) { g_action_group_activate_action(actions, name, nullptr); };
    auto dialog  = [&] {
        auto d = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(current->window()));
        require(ADW_IS_ALERT_DIALOG(d), "Expected a dialog in the current window");
        return ADW_ALERT_DIALOG(d);
    };
    auto respond = [&](const char* response) {
        auto d = dialog();
        require(adw_alert_dialog_get_response_enabled(d, response), "Disabled dialog response");
        adw_alert_dialog_set_close_response(d, response);
        adw_dialog_close(ADW_DIALOG(d));
        pump(500);
    };
    require(!g_strcmp0(gtk_window_get_title(current->window()), "• Untitled — Slicer Klein") &&
                !g_action_group_get_action_enabled(actions, "undo") && current->project().plate().parts.size() == 1,
            "Initial open did not start an unsaved project");
    // Dispatch the real recovery timer without waiting two minutes between edits.
    auto backup = [&](bool expected) {
        auto timer = g_main_context_find_source_by_user_data(nullptr, current);
        require(timer, "Missing recovery timer");
        g_source_set_ready_time(timer, 0);
        while (g_source_get_ready_time(timer) == 0)
            g_main_context_iteration(nullptr, false);
        require(current->working() == expected, expected ? "Skipped a needed backup" : "Repeated an unchanged backup");
        if (expected)
            wait(*current);
    };
    backup(true);
    App::fs::path recovery;
    for (auto& entry : App::fs::directory_iterator(Gnome::config_directory()))
        if (entry.path().filename().string().rfind("backup-", 0) == 0)
            recovery = entry.path();
    require(!recovery.empty(), "Missing recovery copy");
    backup(false);
    App::fs::remove(recovery);
    backup(true);
    require(App::open_project(recovery, {}).project.plate().parts.size() == 1, "Missing model in recreated recovery copy");
    act("rotate");
    backup(true);
    auto restored = App::open_project(recovery, {}).project;
    require(restored.plate().parts.front().rotation == current->project().plate().parts.front().rotation,
            "The recovery copy missed an edit");
    backup(false);
    auto before = current->project();
    send(second);
    capture(*current, "open-3mf");
    require(!g_strcmp0(adw_alert_dialog_get_close_response(dialog()), "cancel"), "Closing the dialog must cancel");
    respond("cancel");
    require(before.same_slice(current->project(), 0), "Cancel changed the project");
    act("lock");
    send(second);
    require(!adw_alert_dialog_get_response_enabled(dialog(), "add"), "Allowed import onto a locked plate");
    respond("cancel");
    act("undo");
    send(second);
    respond("add");
    wait(*current);
    const auto& merged = current->project();
    require(merged.plates.size() == 1 && merged.plate().parts.size() == 3 && merged.plate().parts[1].scale == 1.5 &&
                merged.plate().parts.front().mesh == before.plate().parts.front().mesh,
            "Add did not keep existing models and import all incoming plates");
    require(merged.overrides == before.overrides && merged.commands.empty() && merged.plate().custom.empty(),
            "Add copied project settings or commands");
    capture(*current, "added-3mf");
    act("undo");
    require(before.same_slice(current->project(), 0), "Adding models did not undo as one edit");
    send(mesh);
    capture(*current, "open-stl");
    respond("add");
    wait(*current);
    require(current->project().plate().parts.size() == 2 && current->project().plate().parts.back().source == mesh &&
                current->project().overrides == before.overrides,
            "STL did not join the current plate with its print setup");
    act("undo");
    require(before.same_slice(current->project(), 0), "Cannot undo adding an STL");
    // A STEP import failure must leave the entire selection uncommitted.
    auto step = folder / "part.STP";
    std::ofstream(step) << "ISO-10303-21;";
    current->open({mesh, step});
    wait(*current);
    require(before.same_slice(current->project(), 0), "Failed STEP import left a partial import");
#ifdef KLEIN_NO_STEP
    const auto expected = "can’t open STEP files";
#else
    const auto helper   = App::program_directory() / "slicer-klein-step";
    const auto expected = App::fs::exists(helper) ? "Could not convert this STEP file" : "Install the slicer-klein-step package";
#endif
    require(g_strstr_len(adw_alert_dialog_get_body(dialog()), -1, expected), "Incorrect STEP import guidance");
    capture(*current, "optional-step");
    respond("close");
    // A bad file in a multi-selection must not leave the first project's models behind.
    g_autoptr(GFile) good    = g_file_new_for_path(second.c_str());
    g_autoptr(GFile) missing = g_file_new_for_path((folder / "missing.3mf").c_str());
    GFile* batch[]           = {good, missing};
    g_application_open(G_APPLICATION(app), batch, 2, "");
    pump(420);
    respond("add");
    wait(*current);
    require(before.same_slice(current->project(), 0), "Failed batch partially modified the plate");
    respond("close");
    g_autoptr(GFile) tag = g_file_new_for_path(mesh.c_str());
    batch[1]             = tag;
    g_application_open(G_APPLICATION(app), batch, 2, "");
    pump(420);
    respond("add");
    wait(*current);
    require(current->project().plate().parts.size() == 4 && current->project().plate().parts.back().source == mesh,
            "Mixed 3MF and STL selection lost models");
    act("undo");
    require(before.same_slice(current->project(), 0), "Mixed selection did not undo as one edit");
    send(second);
    respond("new");
    auto other = session.current();
    require(other && other != current && g_list_length(gtk_application_get_windows(app)) == 2, "New Project reused the current window");
    wait(*other);
    require(other->project().plates.size() == 2 && other->project().overrides == incoming.overrides &&
                !other->project().commands_approved && before.same_slice(current->project(), 0),
            "New Project changed the previous project or lost its own setup");
    gtk_window_destroy(other->window());
    pump(350);
    require(session.current() == current, "Closing a project lost the previous window");
    send(mesh);
    respond("new");
    auto stl = session.current();
    require(stl && stl != current, "New Project reused the current window for an STL");
    wait(*stl);
    require(stl->project().plate().parts.size() == 1 && stl->project().plate().parts.front().source == mesh &&
                !g_strcmp0(gtk_window_get_title(stl->window()), "• Untitled — Slicer Klein") &&
                !g_action_group_get_action_enabled(G_ACTION_GROUP(stl->window()), "undo") && before.same_slice(current->project(), 0),
            "STL did not create an independent unsaved project");
    gtk_window_destroy(stl->window());
    gtk_window_destroy(current->window());
    pump(350);
    require(!session.current(), "Closed projects are still active");

    g_autoptr(GFile) block = g_file_new_for_path(cube.c_str());
    GFile* meshes[]        = {tag, block};
    g_application_open(G_APPLICATION(app), meshes, 2, "");
    pump(420);
    stl = session.current();
    require(stl && g_list_length(gtk_application_get_windows(app)) == 1, "STL batch did not open together");
    wait(*stl);
    const auto& parts = stl->project().plate().parts;
    require(parts.size() == 2 && parts[0].source == mesh && parts[1].source == cube, "Initial STL batch lost models");
    gtk_window_destroy(stl->window());
    pump(350);
}

void exercise(Window& w, Test::MockPrinter& lan)
{
    auto map = G_ACTION_GROUP(w.window());
    auto act = [&](const char* name) {
        require(g_action_group_get_action_enabled(map, name), std::string("Disabled: ") + name);
        g_action_group_activate_action(map, name, nullptr);
        pump(80);
    };
    auto activate_at = [&](GtkWidget* control, double fraction, const char* message) {
        // Hit-test the window so that an overlay blocking the button also fails the test.
        auto            root = GTK_WIDGET(w.window());
        graphene_rect_t bounds;
        require(control && gtk_widget_compute_bounds(control, root, &bounds), message);
        auto hit    = gtk_widget_pick(root, bounds.origin.x + bounds.size.width * fraction, bounds.origin.y + bounds.size.height * 0.5,
                                      GTK_PICK_DEFAULT);
        auto button = hit ? gtk_widget_get_ancestor(hit, GTK_TYPE_BUTTON) : nullptr;
        require(button && (button == control || gtk_widget_is_ancestor(button, control)) && gtk_widget_activate(button), message);
        pump(350);
    };
    auto mode             = ADW_TOGGLE_GROUP(w.get("mode"));
    auto preview          = ADW_TOGGLE(w.get("preview-toggle"));
    auto activate_preview = [&] {
        require(adw_toggle_get_enabled(preview), "Preview disabled on a printable plate");
        activate_at(GTK_WIDGET(mode), 0.75, "Preview is not clickable");
    };
    auto rotate = [&] {
        auto button = gtk_widget_get_first_child(w.widget("tools"));
        while (button && g_strcmp0(gtk_actionable_get_action_name(GTK_ACTIONABLE(button)), "win.rotate"))
            button = gtk_widget_get_next_sibling(button);
        require(button && g_strcmp0(gtk_button_get_icon_name(GTK_BUTTON(button)), "object-rotate-left-symbolic") == 0,
                "Rotate arrow must point counterclockwise");
        activate_at(button, 0.5, "Rotate is not clickable");
    };
    auto split   = ADW_OVERLAY_SPLIT_VIEW(w.get("split"));
    auto sidebar = [&](bool show) {
        if (!adw_overlay_split_view_get_collapsed(split))
            return;
        if (adw_overlay_split_view_get_show_sidebar(split) != show) {
            act("sidebar");
            pump(480);
        }
    };
    auto theme = gtk_icon_theme_get_for_display(gtk_widget_get_display(GTK_WIDGET(w.window())));
    for (auto icon : {"package-x-generic-symbolic", "sidebar-show-symbolic", "edit-undo-symbolic", "edit-redo-symbolic",
                      "object-rotate-left-symbolic", "zoom-fit-best-symbolic", "view-restore-symbolic", "view-app-grid-symbolic"})
        require(gtk_icon_theme_has_icon(theme, icon), std::string("Icon unavailable: ") + icon);
    capture(w, "empty");
    sidebar(true);
    require(!GTK_IS_EDITABLE(w.widget("primary")) && !GTK_IS_EDITABLE(w.widget("plates")), "Editable action control");
    require(gtk_widget_child_focus(w.widget("setup"), GTK_DIR_TAB_FORWARD), "Cannot navigate setup with Tab");
    require(!g_action_group_get_action_enabled(map, "slice"), "Empty plate enabled slicing");
    require(!adw_toggle_get_enabled(preview), "Empty plate enabled Preview");
    require(!g_action_group_get_action_enabled(map, "print"), "Empty plate enabled LAN print");
    for (auto key : {"Printer model", "Nozzle", "Filament", "Print profile"}) {
        auto choice = row(w.widget("setup"), key);
        require(choice && ADW_IS_COMBO_ROW(choice) && !GTK_IS_EDITABLE(choice), key);
        require(gtk_accessible_get_accessible_role(GTK_ACCESSIBLE(choice)) == GTK_ACCESSIBLE_ROLE_COMBO_BOX, "Invalid dropdown role");
        require(gtk_widget_grab_focus(choice), "Inaccessible selection");
    }
    auto nozzle = ADW_COMBO_ROW(row(w.widget("setup"), "Nozzle"));
    gtk_widget_grab_focus(GTK_WIDGET(nozzle));
    adw_action_row_activate(ADW_ACTION_ROW(nozzle));
    pump(350);
    auto popup = descendant(GTK_WIDGET(nozzle), GTK_TYPE_POPOVER);
    require(popup && gtk_widget_get_visible(popup), "Nozzle popup did not open");
    gtk_popover_popdown(GTK_POPOVER(popup));
    pump(300);
    require(!gtk_widget_get_visible(popup), "Nozzle popup did not close");
    adw_combo_row_set_selected(nozzle, 3);
    require(w.project().machine == "Anycubic Kobra 4 0.8 nozzle", "Nozzle not applied");
    act("undo");
    require(w.project().machine == "Anycubic Kobra 4 0.4 nozzle", "Nozzle undo failed");
    sidebar(false);
    activate_at(w.widget("sample"), .5, "Try a Key Tag is not clickable");
    require(w.project().plate().parts.size() == 1 && w.project().plate().parts.front().bounds().sizes().isApprox(App::Vec(60, 18, 3)),
            "The starter should be a 60 × 18 × 3 mm key tag");
    auto check_angle = [&](int degrees) {
        auto expected = "Z rotation " + std::to_string(degrees) + "°";
        require(gtk_widget_get_mapped(w.widget("rotation")) && gtk_label_get_text(GTK_LABEL(w.get("rotation"))) == expected,
                "Missing rotation feedback for " + expected);
        auto spin = ADW_SPIN_ROW(row(w.widget("models"), "Rotate Z (°)"));
        require(spin && adw_spin_row_get_value(spin) == degrees, "Models panel disagrees with the rotation readout");
    };
    capture(w, "prepare");
    check_angle(0);
    auto     settings = gtk_widget_get_settings(w.widget("canvas"));
    gboolean animations;
    g_object_get(settings, "gtk-enable-animations", &animations, nullptr);
    g_object_set(settings, "gtk-enable-animations", false, nullptr);
    rotate();
    capture(w, "tag-rotated");
    require(w.project().plate().parts.front().rotation.z() == 90, "Rotate did not turn the sample");
    check_angle(90);
    act("undo");
    check_angle(0);
    g_object_set(settings, "gtk-enable-animations", true, nullptr);
    w.open({App::fs::path(TEST_DATA_DIR) / "tablet-stand.obj"});
    wait(w);
    require(w.project().plate().selected == 1, "Stand was not selected");
    auto stand = w.project().plate().parts.back();
    capture(w, "stand-before");
    rotate();
    capture(w, "stand-after");
    const auto& rotated     = w.project().plate().parts.back();
    App::Vec    size_before = stand.bounds().sizes();
    require(rotated.position == stand.position &&
                rotated.bounds().sizes().isApprox(App::Vec(size_before.y(), size_before.x(), size_before.z())),
            "Rotate did not swap the footprint of the selected model in place");
    require(rotated.transform().linear().col(0).isApprox(App::Vec::UnitY()), "Rotate did not turn counterclockwise viewed from above");
    require(w.project().plate().parts.front().rotation.z() == 0, "Rotate changed the other model");
    act("rotate");
    capture(w, "stand-turning", 65);
    check_angle(180);
    act("rotate");
    check_angle(270);
    act("rotate");
    check_angle(0);
    require(w.project().plate().parts.back().transform().isApprox(stand.transform()), "Four turns changed the model");
    for (int angle : {270, 180, 90, 0}) {
        act("undo");
        check_angle(angle);
    }
    require(w.project().plate().parts.back().transform().isApprox(stand.transform()), "Rotate did not undo as one edit");
    act("undo");
    g_object_set(settings, "gtk-enable-animations", animations, nullptr);
    act("fit");
    auto canvas                       = w.widget("canvas");
    g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(canvas);
    for (unsigned i = 0; i < g_list_model_get_n_items(controllers); ++i) {
        g_autoptr(GObject) controller = G_OBJECT(g_list_model_get_item(controllers, i));
        if (GTK_IS_GESTURE_DRAG(controller) && gtk_gesture_single_get_button(GTK_GESTURE_SINGLE(controller)) == 1) {
            g_signal_emit_by_name(controller, "drag-begin", gtk_widget_get_width(canvas) * 0.5, gtk_widget_get_height(canvas) * 0.5);
            g_signal_emit_by_name(controller, "drag-update", 32.0, 12.0);
            pump(200);
            g_signal_emit_by_name(controller, "drag-end", 32.0, 12.0);
            break;
        }
    }
    require(w.project().plate().parts.front().position.x() != 130, "Dragging did not move the model");
    act("undo");
    require(w.project().plate().parts.front().position.x() == 130, "Dragging did not undo as one edit");
    act("duplicate");
    require(w.project().plate().parts.size() == 2, "Missing copy");
    act("undo");
    act("redo");
    act("delete");
    act("add-plate");
    w.open({App::fs::path(TEST_DATA_DIR) / "20mm_cube.obj"});
    wait(w);
    require(w.project().plate().parts.size() == 1, "Import failed");
    adw_toggle_group_set_active(ADW_TOGGLE_GROUP(w.get("panel")), 1);
    sidebar(true);
    auto size = ADW_SPIN_ROW(row(w.widget("models"), "Scale (%)"));
    gtk_widget_grab_focus(GTK_WIDGET(size));
    gtk_editable_set_text(GTK_EDITABLE(size), "200");
    adw_spin_row_update(size);
    require(w.project().plate().parts[0].scale == 2, "Scale failed");
    capture(w, "models");
    adw_toggle_group_set_active(ADW_TOGGLE_GROUP(w.get("panel")), 0);
    auto x = ADW_SPIN_ROW(row(w.widget("models"), "Center X (mm)"));
    adw_spin_row_set_value(x, 0);
    require(!g_action_group_get_action_enabled(map, "slice"), "Out-of-volume model can be sliced");
    require(!adw_toggle_get_enabled(preview), "Out-of-volume model enabled Preview");
    adw_spin_row_set_value(x, 100);
    adw_combo_row_set_selected(nozzle, 3);
    require(w.project().plate().parts.front().position.x() == 100, "Nozzle change moved the model");
    act("undo");
    sidebar(false);
    act("advanced");
    pump(700);
    capture(w, "settings");
    auto dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window()));
    require(dialog, "Settings did not open");
    auto search = gtk_widget_get_ancestor(adw_dialog_get_focus(dialog), GTK_TYPE_SEARCH_ENTRY);
    require(search, "Missing settings search");
    gtk_editable_set_text(GTK_EDITABLE(search), "wall loops");
    pump(750);
    capture(w, "search");
    auto loops = row(GTK_WIDGET(dialog), "Wall loops");
    require(loops && gtk_widget_get_visible(loops), "Search hid wall loops");
    require(!gtk_widget_get_visible(row(GTK_WIDGET(dialog), "Layer height (mm)")), "Search did not hide unrelated rows");
    adw_spin_row_set_value(ADW_SPIN_ROW(loops), 3);
    require(!w.project().overrides.count("wall_loops"), "Draft leaked");
    auto apply = adw_dialog_get_default_widget(dialog);
    require(apply && gtk_widget_activate(apply), "Cannot activate Apply");
    pump(800);
    require(w.project().overrides.at("wall_loops") == "3", "Draft was not applied");
    activate_preview();
    wait(w);
    require(w.preview() && w.preview()->layers.size() == 200, "Wrong cube slice");
    require(gtk_widget_get_visible(w.widget("layer-bar")), "Preview did not show layers");
    require(g_action_group_get_action_enabled(map, "export"), "Fresh export disabled");
    g_autofree char* dir = g_dir_make_tmp("slicer-klein-export-XXXXXX", nullptr);
    require(dir, "Cannot create export folder");
    auto output = App::fs::path(dir) / "print.gcode";
    w.export_result(output);
    wait(w);
    std::ifstream input(output, std::ios::binary);
    std::string   contents((std::istreambuf_iterator<char>(input)), {});
    require(contents == w.preview()->gcode && contents.find("wall_loops = 3") != std::string::npos, "Wrong G-code export");
    auto original     = w.preview();
    auto visible      = [&] { return adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window())); };
    auto current_form = [&](const char* title) {
        pump(440);
        auto dialog = visible();
        if (dialog && ADW_IS_ALERT_DIALOG(dialog))
            throw std::runtime_error(adw_alert_dialog_get_body(ADW_ALERT_DIALOG(dialog)));
        require(dialog && !g_strcmp0(adw_dialog_get_title(dialog), title), std::string("Expected dialog ") + title);
        return GTK_WIDGET(dialog);
    };
    act("print");
    auto chooser = w.widget("printer-selector");
    require(gtk_widget_get_mapped(chooser) && gtk_widget_get_mapped(w.widget("printer-find")), "Missing discovery action");
    g_signal_emit_by_name(w.widget("printer-find"), "clicked");
    require(w.working() && g_action_group_get_action_enabled(map, "cancel"), "Cannot cancel discovery");
    g_action_group_activate_action(map, "cancel", nullptr);
    pump(550);
    require(!w.working() && !visible() && !lan.selected, "Cancelled discovery opened a stale dialog");
    auto select_printer = [&] {
        gtk_menu_button_popup(GTK_MENU_BUTTON(w.get("printer-button")));
        pump(350);
        require(gtk_widget_get_mapped(w.widget("printer-setup")), "Missing IP setup");
        g_signal_emit_by_name(w.widget("printer-setup"), "clicked");
        auto setup = current_form("Connect by IP");
        auto hosts = row(setup, "Printer IP addresses");
        require(hosts && GTK_IS_EDITABLE(hosts), "Missing IP address field");
        auto check = adw_dialog_get_default_widget(ADW_DIALOG(setup));
        require(!gtk_widget_get_sensitive(check), "Empty address is actionable");
        gtk_editable_set_text(GTK_EDITABLE(hosts), "192.168.10.42");
        capture(w, "lan-setup");
        require(gtk_widget_activate(check), "Cannot check address");
        pump(400);
        wait(w);
        require(lan.watching && !visible() && !lan.sent, "Connection bypassed review");
    };
    auto review_printer = [&] {
        activate_at(w.widget("print"), 0.5, "Print action inaccessible");
        return current_form("Review Print");
    };
    require(g_action_group_get_action_enabled(map, "print"), "Print disabled after slicing");
    select_printer();
    auto review       = review_printer();
    auto start_button = button_named(review, "Start Print");
    auto ready        = row(review, "Bed clear, nozzle and spools checked");
    require(start_button && !gtk_widget_is_sensitive(start_button) && ready, "Missing readiness check");
    capture(w, "lan-review");
    adw_dialog_close(ADW_DIALOG(review));
    pump(550);
    require(!lan.sent && lan.selected && lan.watching, "Dismissal printed a plate or dropped the session");
    gtk_menu_button_popup(GTK_MENU_BUTTON(w.get("printer-button")));
    pump(300);
    g_signal_emit_by_name(w.widget("printer-find"), "clicked");
    wait(w);
    auto cloud  = row(chooser, "192.168.10.43");
    auto studio = row(chooser, "Studio");
    require(cloud && !gtk_widget_is_sensitive(cloud) && studio, "Incorrect discovery results");
    capture(w, "lan-chooser", 350, chooser);
    require(gtk_widget_activate(studio), "Could not activate printer row");
    wait(w);
    review       = review_printer();
    start_button = button_named(review, "Start Print");
    ready        = row(review, "Bed clear, nozzle and spools checked");
    auto spool   = ADW_COMBO_ROW(descendant(review, ADW_TYPE_COMBO_ROW));
    require(spool && g_list_model_get_n_items(adw_combo_row_get_model(spool)) == 3, "Incompatible spool offered");
    adw_combo_row_set_selected(spool, 0);
    adw_switch_row_set_active(ADW_SWITCH_ROW(ready), true);
    require(!gtk_widget_is_sensitive(start_button), "Missing spool accepted");
    adw_combo_row_set_selected(spool, 1);
    pump(200);
    require(gtk_widget_is_sensitive(start_button) && gtk_widget_activate(start_button), "Cannot send plate");
    pump(490);
    wait(w);
    require(!visible() && gtk_widget_get_mapped(w.widget("monitor")) && lan.watching, "Print start blocked the workspace");
    require(lan.sent && lan.sent.get() == &original->gcode && *lan.sent == contents, "Network did not share the reviewed preview");
    auto pause = w.widget("monitor-pause");
    auto stop  = w.widget("monitor-stop");
    require(gtk_widget_get_mapped(w.widget("monitor-bar")) && gtk_widget_get_mapped(w.widget("monitor-camera")),
            "Missing progress or camera shortcut while printing");
    capture(w, "lan-monitor");
    auto request = [&](GtkWidget* button, const char* heading) {
        activate_at(button, 0.5, "Cannot activate print control");
        require(ADW_IS_ALERT_DIALOG(visible()), "Control did not ask for confirmation");
        auto alert = ADW_ALERT_DIALOG(visible());
        require(!g_strcmp0(adw_alert_dialog_get_heading(alert), heading) &&
                    !g_strcmp0(adw_alert_dialog_get_default_response(alert), "cancel"),
                "Incorrect print confirmation or unsafe default");
        if (button == stop)
            require(adw_alert_dialog_get_response_appearance(alert, "apply") == ADW_RESPONSE_DESTRUCTIVE, "Stop lost destructive styling");
    };
    request(pause, "Pause This Print?");
    adw_dialog_close(visible());
    pump(550);
    require(!visible() && lan.controls.empty() && lan.watching && !lan.streaming, "Dismissal sent a command or left a dialog open");
    auto control = [&](GtkWidget* button, const char* heading) {
        request(button, heading);
        lan.defer_command = true;
        adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(visible()), "apply");
        adw_dialog_close(visible());
        pump(550);
        require(!visible() && w.working() && !gtk_widget_is_sensitive(pause) && !gtk_widget_is_sensitive(stop) &&
                    !gtk_widget_is_sensitive(w.widget("monitor-light")),
                "Pending control allowed a second command");
        lan.finish_command();
        wait(w);
        require(!visible() && lan.watching, "Control replaced the monitor");
    };
    control(pause, "Pause This Print?");
    check_tooltip(w, "monitor-pause", "Resume…");
    control(pause, "Resume This Print?");
    check_tooltip(w, "monitor-pause", "Pause…");
    control(stop, "Stop This Print?");
    require(!gtk_widget_get_mapped(pause) && !gtk_widget_get_mapped(stop) && !gtk_widget_get_mapped(w.widget("monitor-progress")),
            "Stop left active job controls");
    require(w.preview() == original, "Printing changed the active slice");
    using App::Lan::Action;
    require(lan.controls == std::vector<Action>{Action::Pause, Action::Resume, Action::Stop}, "Unexpected or repeated control");
    require(lan.watching && lan.selected, "Monitor dropped the idle connection");
    gtk_menu_button_popup(GTK_MENU_BUTTON(w.get("printer-actions")));
    pump(350);
    require(gtk_widget_get_mapped(w.widget("printer-history")), "Missing LAN history");
    g_signal_emit_by_name(w.widget("printer-history"), "clicked");
    auto history_form = current_form("Print History");
    require(!row(history_form, "No local prints yet"), "Accepted job missing from history");
    capture(w, "lan-history");
    adw_dialog_close(ADW_DIALOG(history_form));
    pump(480);
    review = review_printer();
    adw_dialog_close(ADW_DIALOG(review));
    pump(480);

    w.open({output});
    wait(w);
    pump(700);
    auto viewer = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window()));
    require(viewer && descendant(GTK_WIDGET(viewer), GTK_TYPE_GL_AREA), "Missing G-code viewer");
    require(!gtk_gl_area_get_error(GTK_GL_AREA(descendant(GTK_WIDGET(viewer), GTK_TYPE_GL_AREA))), "G-code viewer failed to render");
    capture(w, "viewer");
    adw_dialog_close(viewer);
    pump(700);
    require(w.preview() == original, "Inspection replaced the current slice");
    require(g_action_group_get_action_enabled(map, "export-package"), "No sliced 3MF available");
    auto package = App::fs::path(dir) / "print.gcode.3mf";
    w.export_result(package);
    wait(w);
    auto imported = App::open_project(package, {});
    require(imported.project.plate().parts.size() == 1, "Sliced project did not reopen");
    App::fs::remove(package);
    App::fs::remove(output);
    App::fs::remove(dir);
    pump(3000);
    gtk_range_set_value(GTK_RANGE(w.get("layers")), 115);
    adw_toggle_group_set_active(mode, 0);
    require(!gtk_widget_get_visible(w.widget("layer-bar")), "Prepare kept the layer controls");
    require(!g_action_group_get_action_enabled(map, "print"), "Prepare enabled send without review");
    activate_preview();
    require(!w.working() && w.preview() == original && gtk_widget_get_visible(w.widget("layer-bar")) &&
                gtk_range_get_value(GTK_RANGE(w.get("layers"))) == 115,
            "Reopening Preview did not reuse the selected layer");
    capture(w, "preview");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(w.get("isolate")), true);
    act("top");
    capture(w, "layer");
    auto plates = GTK_DROP_DOWN(w.get("plates"));
    gtk_drop_down_set_selected(plates, 0);
    require(!w.preview() && !g_action_group_get_action_enabled(map, "export") && !g_action_group_get_action_enabled(map, "export-package"),
            "Switching plates kept a stale job");
    require(w.project().plate().parts.front().name == "Key tag", "First plate lost its model");
    gtk_drop_down_set_selected(plates, 1);
    require(w.project().plate().parts.front().scale == 2, "Second plate lost its transforms");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(w.get("isolate")), false);
    act("slice");
    wait(w);
    require(w.preview() && w.preview()->layers.size() == 200, "Slicing after changing plates failed");
    sidebar(true);
    adw_spin_row_set_value(ADW_SPIN_ROW(row(w.widget("setup"), "Infill (%)")), 33);
    require(!w.preview() && !g_action_group_get_action_enabled(map, "export") && !g_action_group_get_action_enabled(map, "export-package"),
            "Outdated export enabled");
    require(adw_toggle_group_get_active(mode) == 0 && adw_toggle_get_enabled(preview), "Cannot preview updated settings");
    sidebar(false);
    act("remove-plate");
    act("home");
    adw_style_manager_set_color_scheme(adw_style_manager_get_default(), ADW_COLOR_SCHEME_FORCE_DARK);
    pump(400);
    capture(w, "dark");
    activate_preview();
    require(!gtk_widget_is_sensitive(GTK_WIDGET(mode)), "Preview enabled while slicing");
    act("cancel");
    wait(w);
    require(!w.preview() && adw_toggle_group_get_active(mode) == 0 && !g_action_group_get_action_enabled(map, "export"),
            "Cancelling Preview did not restore Prepare");
    pump(1800);
    activate_preview();
    wait(w);
    require(w.preview() && !w.preview()->paths.empty() && w.preview()->layers.back().z == 3, "Key tag slice failed");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(w.get("isolate")), false);
    gtk_range_set_value(GTK_RANGE(w.get("layers")), w.preview()->layers.size() * 0.8);
    act("fit");
    capture(w, "tag-preview");
    g_autofree char* folder = g_dir_make_tmp("slicer-klein-project-XXXXXX", nullptr);
    require(folder, "Cannot create project folder");
    auto project = App::fs::path(folder) / "reopen.3mf";
    App::save_project(project, w.project());
    w.open({project});
    pump(800);
    auto confirm = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window()));
    require(confirm && ADW_IS_ALERT_DIALOG(confirm), "Missing unsaved changes prompt");
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(confirm), "discard");
    adw_dialog_close(confirm);
    pump(800);
    wait(w);
    require(!w.preview() && w.project().plate().parts.size() == 1, "Reopening project failed");
    act("rotate");
    act("save");
    wait(w);
    require(App::open_project(project, {}).project.plate().parts.front().rotation.z() == 90, "Saved rotation missing");
    App::fs::remove(project);
    App::fs::remove(folder);
    act("save-setup");
    act("new");
    require(w.project().plate().parts.empty() && w.project().overrides.at("sparse_infill_density") == "33",
            "New project lost the chosen print setup");
    act("shortcuts");
    pump(700);
    auto shortcuts = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window()));
    require(ADW_IS_SHORTCUTS_DIALOG(shortcuts), "Missing keyboard shortcuts");
    adw_dialog_close(shortcuts);
    pump(450);
    auto form = [&](const char* name, const char* snapshot, bool apply) {
        act(name);
        pump(360);
        auto dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window()));
        require(dialog && !ADW_IS_ALERT_DIALOG(dialog), std::string("Missing form ") + name);
        if (auto combo = descendant(GTK_WIDGET(dialog), ADW_TYPE_COMBO_ROW)) {
            const char* text = adw_action_row_get_subtitle(ADW_ACTION_ROW(combo));
            require(text && *text, std::string("Empty dropdown in ") + name);
        }
        if (snapshot)
            capture(w, snapshot);
        if (apply) {
            auto button = adw_dialog_get_default_widget(dialog);
            require(button && gtk_widget_activate(button), std::string("Cannot apply ") + name);
        } else
            adw_dialog_close(dialog);
        pump(650);
        wait(w);
        require(!adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window())), std::string("Failed form ") + name);
    };
    form("shape", "shape", true);
    require(w.project().plate().parts.size() == 1, "Shape creation failed");
    form("slots", "slots", true);
    form("variable-layers", "adaptive", true);
    require(!w.project().plate().parts.front().curve.empty(), "Missing adaptive height curve");
    act("undo");
    form("output", "output", false);
    act("duplicate");
    act("select-all");
    act("compare-models");
    pump(400);
    auto table = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window()));
    require(table, "Missing model comparison");
    auto first_spin = descendant(GTK_WIDGET(table), ADW_TYPE_SPIN_ROW);
    require(first_spin, "Missing model setting");
    adw_spin_row_set_value(ADW_SPIN_ROW(first_spin), 22);
    capture(w, "comparison");
    gtk_widget_activate(adw_dialog_get_default_widget(table));
    pump(750);
    require(w.project().plate().parts[0].overrides.at("sparse_infill_density") == "22", "Model override not applied");
    require(w.project().plate().parts[1].overrides.empty(), "Model override leaked to a different object");
    act("undo");
    act("select-all");
    form("assemble", "assemble", true);
    require(w.project().plate().parts.at(0).volumes.size() == 2, "Assembly lost a part");
    inspect_menu(w, GTK_MENU_BUTTON(w.widget("design")), "assembly-menu");
    form("parts", "parts", true);
    auto original_triangles = w.project().plate().parts.front().mesh->size();
    form("refine", nullptr, true);
    require(w.project().plate().parts.front().mesh->size() == original_triangles * 4, "Refinement failed");
    act("undo");
    act("separate");
    wait(w);
    require(w.project().plate().parts.size() == 2, "Cannot separate assembly");
    act("select-all");
    act("delete");
    form("shape", nullptr, true);
    form("resize", "dimensions", true);
    form("plane-cut", "cut", true);
    require(w.project().plate().parts.size() == 2, "Cut failed");
    act("undo");
    require(w.project().plate().parts.size() == 1, "Geometry undo failed");
    act("copy");
    act("add-plate");
    act("paste");
    require(w.project().plate().parts.size() == 1, "Clipboard failed");
    act("lock");
    require(!g_action_group_get_action_enabled(map, "delete"), "Can edit locked plate");
    act("lock");
    auto slot = ADW_COMBO_ROW(row(w.widget("models"), "Filament slot"));
    adw_combo_row_set_selected(slot, 1);
    act("order");
    pump(400);
    auto order = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window()));
    require(order, "Missing order dialog");
    gtk_editable_set_text(GTK_EDITABLE(row(GTK_WIDGET(order), "First layer")), "2 1");
    gtk_editable_set_text(GTK_EDITABLE(row(GTK_WIDGET(order), "Slot order")), "1 2");
    capture(w, "order");
    gtk_widget_activate(adw_dialog_get_default_widget(order));
    pump(730);
    require(w.project().plate().layer_orders.size() == 1, "Layer order missing");
    require(w.project().plate().first_order.front() == 2, "First layer order missing");
    act("undo");
    act("undo");
    form("object-options", "local-settings", false);
    form("paint", "paint", false);
    form("calibrate", "calibration", true);
    require(w.project().plates.size() == 5 && w.project().active == 2, "Calibration plates missing");
    auto key   = w.project().plate().overrides.begin()->first;
    auto value = [&](size_t i) { return std::stod(w.project().plates.at(i).overrides.at(key)); };
    require(value(2) < value(3) && value(3) < value(4), "Calibration did not vary the requested parameter");
    act("undo");
    require(w.project().plates.size() == 2 && w.project().active == 1, "Calibration was not one undo step");
    form("preferences", nullptr, false);
    act("versions");
    wait(w);
    auto versions = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window()));
    require(versions && row(GTK_WIDGET(versions), "Printer profiles"), "Missing profile version");
    capture(w, "versions");
    adw_dialog_close(versions);
    pump(480);
    form("printers", "printers", false);
    act("slice-all");
    wait(w);
    require(w.preview() && w.preview()->layers.size() == 100, "Batch slice failed");
    auto second = w.preview();
    gtk_drop_down_set_selected(plates, 0);
    pump(200);
    require(w.preview() && w.preview() != second, "First plate slice missing");
    gtk_drop_down_set_selected(plates, 1);
    pump(200);
    require(w.preview() == second, "Second plate did not reuse cached result");
    act("diagnostics");
    pump(400);
    auto options = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window()));
    require(options, "Preview options did not open");
    adw_combo_row_set_selected(ADW_COMBO_ROW(row(GTK_WIDGET(options), "Color by")), 2);
    capture(w, "diagnostics");
    gtk_widget_activate(adw_dialog_get_default_widget(options));
    pump(730);
    require(gtk_widget_get_visible(w.widget("scale-key")) &&
                std::string(gtk_label_get_text(GTK_LABEL(w.get("scale-text")))).find("300 mm/s") != std::string::npos,
            "Wrong speed legend");
    act("trace");
    require(gtk_widget_get_visible(w.widget("trace-bar")), "Missing trace controls");
    gtk_range_set_value(GTK_RANGE(w.get("moves")), 2);
    require(*gtk_label_get_text(GTK_LABEL(w.get("move-code"))), "Trace command missing");
    capture(w, "trace");
    require(!g_action_group_get_action_enabled(map, "trace"), "Trace menu command still available while tracing");
    activate_at(w.widget("close-trace"), .5, "Close Trace is not clickable");
    require(!gtk_widget_get_visible(w.widget("trace-bar")), "Cannot close trace");
    form("statistics", "statistics", false);
    form("layer-action", "actions", true);
    require(!w.preview() && !w.project().plate().changes.empty(), "Layer action did not invalidate results");
    gtk_drop_down_set_selected(plates, 0);
    pump(230);
    require(w.preview(), "Editing the other plate discarded this result");
    adw_toggle_group_set_active(mode, 0);
    act("fit");
    act("top");
    form("paint", nullptr, true);
    require(g_action_group_get_action_enabled(map, "cancel"), "Paint stopped because a preview was cached");
    auto before     = w.project().plate().parts.front().position;
    auto drag_model = [&] {
        for (unsigned i = 0; i < g_list_model_get_n_items(controllers); ++i) {
            g_autoptr(GObject) controller = G_OBJECT(g_list_model_get_item(controllers, i));
            if (!GTK_IS_GESTURE_DRAG(controller) || gtk_gesture_single_get_button(GTK_GESTURE_SINGLE(controller)) != 1)
                continue;
            g_signal_emit_by_name(controller, "drag-begin", gtk_widget_get_width(canvas) * .5 - 12, gtk_widget_get_height(canvas) * .5 - 4);
            g_signal_emit_by_name(controller, "drag-update", 24., 8.);
            g_signal_emit_by_name(controller, "drag-end", 24., 8.);
            wait(w);
            return;
        }
        throw std::runtime_error("Missing primary drag handler");
    };
    drag_model();
    require(!w.preview() && !w.project().plate().parts.front().facets.empty(), "Paint gesture did not mark a surface");
    require(w.project().plate().parts.front().position == before, "Painting moved the model");
    capture(w, "painted");
    g_signal_emit_by_name(w.get("notice"), "button-clicked");
    require(!g_action_group_get_action_enabled(map, "cancel"), "Done kept paint enabled");
    act("undo");
    require(w.project().plate().parts.front().facets.empty(), "Undo did not remove the stroke");
    act("fit");
    act("top");
    act("handles");
    act("labels");
    capture(w, "handles");
    for (unsigned i = 0; i < g_list_model_get_n_items(controllers); ++i) {
        g_autoptr(GObject) controller = G_OBJECT(g_list_model_get_item(controllers, i));
        if (!GTK_IS_GESTURE_DRAG(controller) || gtk_gesture_single_get_button(GTK_GESTURE_SINGLE(controller)) != 1)
            continue;
        g_signal_emit_by_name(controller, "drag-begin", gtk_widget_get_width(canvas) * .5 + 68, gtk_widget_get_height(canvas) * .5);
        g_signal_emit_by_name(controller, "drag-update", 22., 16.);
        g_signal_emit_by_name(controller, "drag-end", 22., 16.);
        break;
    }
    auto after = w.project().plate().parts.front().position;
    require(after.x() > before.x() && after.y() == before.y(), "X handle did not constrain movement");
    act("undo");
    act("fit");
    capture(w, "xyz-handles");
    for (unsigned i = 0; i < g_list_model_get_n_items(controllers); ++i) {
        g_autoptr(GObject) controller = G_OBJECT(g_list_model_get_item(controllers, i));
        if (!GTK_IS_GESTURE_DRAG(controller) || gtk_gesture_single_get_button(GTK_GESTURE_SINGLE(controller)) != 1)
            continue;
        g_signal_emit_by_name(controller, "drag-begin", gtk_widget_get_width(canvas) * .5, gtk_widget_get_height(canvas) * .5 - 68);
        g_signal_emit_by_name(controller, "drag-update", 12., -26.);
        g_signal_emit_by_name(controller, "drag-end", 12., -26.);
        break;
    }
    after = w.project().plate().parts.front().position;
    require(after.z() > 0 && after.x() == before.x() && after.y() == before.y(), "Z handle did not constrain movement");
    act("undo");
    act("top");
    act("handles");
    act("labels");
    act("measure");
    drag_model();
    require(w.project().plate().parts.front().position == before, "Measuring moved the model");
    act("cancel");
    require(!g_action_group_get_action_enabled(map, "cancel"), "Escape kept measurement enabled");
    auto output_settings = [&](bool reset) {
        act("output");
        pump(400);
        auto dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window()));
        require(dialog, "Missing output settings");
        auto root = GTK_WIDGET(dialog);
        if (!reset) {
            auto editor = descendant(root, GTK_TYPE_TEXT_VIEW);
            require(editor, "Missing editable command");
            gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(editor)), "; test only", -1);
        }
        auto toggle = row(root, reset ? "Restore printer defaults" : "I have reviewed all custom commands");
        adw_switch_row_set_active(ADW_SWITCH_ROW(toggle), true);
        gtk_widget_activate(adw_dialog_get_default_widget(dialog));
        pump(740);
    };
    output_settings(false);
    require(w.project().commands_approved && w.project().commands.at("machine_start_gcode") == "; test only", "Command review failed");
    output_settings(true);
    require(!w.project().commands_approved && w.project().commands.empty(), "Reset retained commands");
    std::cout << "UI and engine checks passed" << std::endl;
}
} // namespace

int main()
{
    g_set_prgname("gnome_ui_tests");
    // Never use the developer's saved setup, icon extensions or custom GTK styles.
    g_autofree char* config = g_dir_make_tmp("slicer-klein-config-XXXXXX", nullptr);
    if (!config)
        return 1;
    g_setenv("XDG_CONFIG_HOME", config, true);
    if (g_getenv("SLICER_TEST_GERMAN")) {
        App::fs::path folder = App::fs::path(config) / "slicer-klein";
        App::fs::create_directories(folder);
        std::ofstream(folder / "language") << "de";
    }
    Gnome::setup_language();
    if (!gtk_init_check()) {
        std::cerr << "No GTK display available. On Linux use scripts/test-gnome-wayland.sh.\n";
        return 77;
    }
    if (!g_getenv("SLICER_TEST_SETUP") && (!App::fs::exists(App::Anycubic::profiles()) || !App::fs::exists(App::Anycubic::engine())))
        return 77;
    g_autoptr(AdwApplication) app = adw_application_new("io.github.ckornacker.SlicerKlein",
                                                        GApplicationFlags(G_APPLICATION_NON_UNIQUE | G_APPLICATION_HANDLES_OPEN));
    if (!g_application_register(G_APPLICATION(app), nullptr, nullptr))
        return 1;
    g_object_set(gtk_settings_get_default(), "gtk-icon-theme-name", "Adwaita", "gtk-decoration-layout", ":minimize,maximize,close", nullptr);
    adw_style_manager_set_color_scheme(adw_style_manager_get_default(), ADW_COLOR_SCHEME_FORCE_LIGHT);
    try {
        if (auto bundle = g_getenv("SLICER_TEST_BUNDLE"))
            check_bundle(bundle);
#ifdef __APPLE__
        if (g_getenv("SLICER_TEST_SMOKE"))
            exercise_mac_camera();
        if (g_getenv("SLICER_TEST_MENUS")) {
            exercise_mac_menus(GTK_APPLICATION(app));
            App::fs::remove_all(config);
            return 0;
        }
        if (auto vendor = g_getenv("SLICER_TEST_SETUP")) {
            exercise_setup(GTK_APPLICATION(app), vendor);
            App::fs::remove_all(config);
            return 0;
        }
#endif
        if (g_getenv("SLICER_TEST_OPEN")) {
            exercise_open(GTK_APPLICATION(app));
            App::fs::remove_all(config);
            return 0;
        }
        auto  mock = std::make_unique<Test::MockPrinter>();
        auto& lan  = *mock;
        if (g_getenv("SLICER_TEST_MCP") || g_getenv("SLICER_TEST_MONITOR_UI") || g_getenv("SLICER_TEST_GERMAN") ||
            g_getenv("SLICER_TEST_LIFECYCLE")) {
            App::fs::create_directories(Gnome::config_directory());
            std::ofstream(Gnome::config_directory() / "last-printer") << lan.address();
        }
        Window w(GTK_APPLICATION(app), std::move(mock));
        // Headless Weston cannot supply a pointer serial for a popup grab.
        gtk_popover_set_autohide(GTK_POPOVER(w.get("printer-actions-menu")), false);
        gtk_popover_set_autohide(GTK_POPOVER(w.get("printer-selector")), false);
        w.present();
        pump(450);
        require(g_str_has_suffix(gtk_window_get_title(w.window()), " — Slicer Klein"), "Incorrect window title");
        if (g_getenv("SLICER_TEST_SMOKE")) {
            auto actions = G_ACTION_GROUP(w.window());
            g_action_group_activate_action(actions, "sample", nullptr);
            require(wait_until([&] { return gtk_widget_get_mapped(w.widget("canvas")); }), "Missing build plate");
            capture(w, "smoke-plate");
            require(gtk_gl_area_get_context(GTK_GL_AREA(w.get("canvas"))), "Missing OpenGL context");
            g_action_group_activate_action(actions, "slice", nullptr);
            wait(w);
            require(w.preview() && w.preview()->warning == "test warning", "Missing test slice");
            require(adw_banner_get_revealed(ADW_BANNER(w.get("notice"))), "Missing engine warning");
            require(g_action_group_get_action_enabled(actions, "slice"), "A warning blocked slicing again");
            capture(w, "smoke-preview");
        } else if (g_getenv("SLICER_TEST_GERMAN")) {
            require(row(w.widget("setup"), "Druckermodell"), "Missing German C++ translation");
            require(g_strcmp0(adw_toggle_get_label(ADW_TOGGLE(w.get("preview-toggle"))), "Vorschau") == 0,
                    "Missing German builder translation");
            require(!g_strcmp0(gtk_button_get_label(GTK_BUTTON(w.widget("sample"))), "Schlüsselanhänger ausprobieren"),
                    "Missing German key tag button");
            g_action_group_activate_action(G_ACTION_GROUP(w.window()), "sample", nullptr);
            require(w.project().plate().parts.front().name == "Schlüsselanhänger", "Missing German key tag name");
            capture(w, "de");
            adw_toggle_group_set_active(ADW_TOGGLE_GROUP(w.get("panel")), 1);
            require(row(w.widget("models"), "Unterkante Z (mm)") && button_named(w.widget("models"), "Auf Modell setzen…"),
                    "Missing German Transform controls");
            adw_overlay_split_view_set_show_sidebar(ADW_OVERLAY_SPLIT_VIEW(w.get("split")), true);
            capture(w, "de-transform", 900);
            adw_toggle_group_set_active(ADW_TOGGLE_GROUP(w.get("panel")), 0);
            require(g_strcmp0(gtk_menu_button_get_label(GTK_MENU_BUTTON(w.widget("design"))), "Entwerfen") == 0,
                    "Missing German Design menu");
            g_action_group_activate_action(G_ACTION_GROUP(w.window()), "shape", nullptr);
            capture(w, "de-design");
            auto dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window()));
            require(dialog && row(GTK_WIDGET(dialog), "Breite (mm)"), "Missing German shape dimensions");
            adw_dialog_close(dialog);
            pump(400);
            g_action_group_activate_action(G_ACTION_GROUP(w.window()), "printer-status", nullptr);
            wait(w);
            auto popup = w.widget("printer-selector");
            require(gtk_widget_get_mapped(popup) && has_text(popup, "Frei") && has_text(popup, "Druckbett"),
                    "Missing German printer details");
            capture(w, "de-printer", 350, popup);
            gtk_menu_button_popdown(GTK_MENU_BUTTON(w.get("printer-button")));
            pump(400);
            gtk_menu_button_popup(GTK_MENU_BUTTON(w.get("printer-actions")));
            pump(350);
            require(button_named(w.widget("printer-actions-menu"), "Eingelegte Spulen…"), "Missing German printer actions");
            check_tooltip(w, "monitor-camera",
                          Gnome::PrinterMonitor::video_available() ? "Druckerkamera anzeigen" :
                                                                     "Diese Version von Slicer Klein kann das Kamerabild nicht anzeigen.");
            check_tooltip(w, "monitor-light", "Druckerlicht einschalten");
            gtk_menu_button_popdown(GTK_MENU_BUTTON(w.get("printer-actions")));
            require(lan.watching, "Idle printer no longer connected");
            auto split = ADW_OVERLAY_SPLIT_VIEW(w.get("split"));
            if (adw_overlay_split_view_get_collapsed(split))
                adw_overlay_split_view_set_show_sidebar(split, false);
            auto job     = lan.sample();
            job.status   = App::Lan::Status::Paused;
            job.task     = "mock-task";
            job.minutes  = 23;
            job.progress = 35;
            lan.publish(job);
            check_tooltip(w, "monitor-pause", "Fortsetzen…");
            check_tooltip(w, "monitor-stop", "Druck abbrechen…");
            capture(w, "de-printer-paused", 650);
            require(!pango_layout_is_ellipsized(gtk_label_get_layout(GTK_LABEL(w.get("monitor-time")))),
                    "Clipped remaining time in German");
            g_action_group_activate_action(G_ACTION_GROUP(w.window()), "slice", nullptr);
            wait(w);
            job.layer = 5;
            lan.publish(job);
            check_tooltip(w, "live", "Der aktuellen Schicht des Druckers folgen. Zum Beenden den Regler verschieben.");
            gtk_check_button_set_active(GTK_CHECK_BUTTON(w.get("live")), true);
            capture(w, "de-live");
        } else if (g_getenv("SLICER_TEST_MONITOR"))
            exercise_monitor(w, lan);
        else if (g_getenv("SLICER_TEST_MONITOR_UI"))
            exercise_monitor_ui(w, lan);
        else if (g_getenv("SLICER_TEST_LIFECYCLE"))
            exercise_lifecycle(w, lan);
        else if (g_getenv("SLICER_TEST_PLATE"))
            exercise_plate(w);
        else if (g_getenv("SLICER_TEST_PRINTERS"))
            exercise_printers(w, lan);
#ifdef KLEIN_MCP
        else if (g_getenv("SLICER_TEST_MCP"))
            exercise_mcp(w, lan);
#endif
        else if (g_getenv("SLICER_TEST_DESIGN"))
            exercise_design(w);
        else
            exercise(w, lan);
        gtk_window_destroy(w.window());
        require(!camera_window() && !lan.watching, "Main window left a camera running");
        if (g_getenv("SLICER_TEST_MONITOR")) {
            // Reload the selection independently of the manually entered list.
            std::ofstream(Gnome::config_directory() / "printers") << "192.168.10.43 192.168.10.42";
            auto   mock  = std::make_unique<Test::MockPrinter>();
            auto&  again = *mock;
            Window reopened(GTK_APPLICATION(app), std::move(mock));
            gtk_popover_set_autohide(GTK_POPOVER(reopened.get("printer-selector")), false);
            reopened.present();
            pump(400);
            auto map = G_ACTION_GROUP(reopened.window());
            require(again.checks == 0 && g_action_group_get_action_enabled(map, "printer-status"),
                    "Startup did not remember the selection");
            g_action_group_activate_action(map, "printer-status", nullptr);
            wait(reopened);
            require(again.watching && again.checks == 1, "Did not contact the selected printer");
            auto popup = reopened.widget("printer-selector");
            require(wait_until([&] { return gtk_widget_get_mapped(popup); }), "Reconnecting did not show the printer selector");
            require(row(popup, "192.168.10.43") && row(popup, "Studio") && again.checks == 1,
                    "Reconnecting hid another saved printer or probed it without permission");
            gtk_window_destroy(reopened.window());
        }
        App::fs::remove_all(config);
    } catch (const std::exception& e) {
        std::cerr << e.what() << std::endl;
        return 1;
    }
}
