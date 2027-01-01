// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "application/Controller.hpp"
#include "Window.hpp"
#include "config.h"
#include "application/Anycubic.hpp"
#include "application/Geometry.hpp"
#include <algorithm>
#include <cstring>
#include <utility>
#include <glib/gi18n.h>
#include <stdexcept>

namespace SlicerKlein::Gnome {
using namespace App;
namespace {
void destroy_action(gpointer data, GClosure*) { delete static_cast<Action*>(data); }
void invoke(Action* fn)
{
    // A handler may close the dialog that owns its closure.
    auto copy = *fn;
    try {
        copy();
    } catch (const std::exception& e) {
        // Never unwind through GLib. Edits work on copies, so the project is intact.
        g_critical("Unhandled error in a signal handler: %s", e.what());
    } catch (...) {
        g_critical("Unhandled error in a signal handler");
    }
}
GtkWidget* tool(GtkWidget* box, const char* icon, const char* title, const char* action)
{
    auto button = gtk_button_new_from_icon_name(icon);
    gtk_widget_set_tooltip_text(button, title);
    gtk_actionable_set_action_name(GTK_ACTIONABLE(button), action);
    gtk_box_append(GTK_BOX(box), button);
    return button;
}
void setup_plate_selector(GtkDropDown* plates)
{
    // Keep GTK's checked list in the popup. Only the toolbar needs a bounded label.
    gtk_drop_down_set_list_factory(plates, gtk_drop_down_get_factory(plates));
    g_autoptr(GtkListItemFactory) factory = gtk_signal_list_item_factory_new();
    g_signal_connect(factory, "setup", G_CALLBACK(+[](GtkSignalListItemFactory*, GtkListItem* item, gpointer) {
                         auto label = gtk_label_new(nullptr);
                         gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_MIDDLE);
                         gtk_label_set_max_width_chars(GTK_LABEL(label), 22);
                         gtk_list_item_set_child(item, label);
                     }),
                     nullptr);
    g_signal_connect(factory, "bind", G_CALLBACK(+[](GtkSignalListItemFactory*, GtkListItem* item, gpointer) {
                         auto name = gtk_string_object_get_string(GTK_STRING_OBJECT(gtk_list_item_get_item(item)));
                         gtk_label_set_text(GTK_LABEL(gtk_list_item_get_child(item)), name);
                     }),
                     nullptr);
    gtk_drop_down_set_factory(plates, factory);
}
std::string extension(const fs::path& path)
{
    auto ext = path.extension().string();
    for (char& c : ext)
        c = g_ascii_tolower(c);
    return ext;
}
std::vector<fs::path> paths_for(GListModel* files)
{
    std::vector<fs::path> paths;
    for (unsigned i = 0; i < g_list_model_get_n_items(files); ++i) {
        g_autoptr(GFile) file = G_FILE(g_list_model_get_item(files, i));
        g_autofree char* path = g_file_get_path(file);
        if (path)
            paths.emplace_back(path);
    }
    return paths;
}
} // namespace

void on_response(AdwAlertDialog* dialog, const char* response, Action fn)
{
    g_signal_connect_data(dialog, (std::string("response::") + response).c_str(),
                          G_CALLBACK(+[](AdwAlertDialog*, const char*, Action* fn) { invoke(fn); }), new Action(std::move(fn)),
                          destroy_action, G_CONNECT_DEFAULT);
}
void fired(gpointer object, const char* signal, Action fn)
{
    g_signal_connect_data(object, signal, G_CALLBACK(+[](GObject*, Action* fn) { invoke(fn); }), new Action(std::move(fn)), destroy_action,
                          G_CONNECT_DEFAULT);
}
void clicked(GtkWidget* widget, Action fn) { fired(widget, "clicked", std::move(fn)); }
void changed(gpointer object, const char* property, Action fn)
{
    g_signal_connect_data(object, ("notify::" + std::string(property)).c_str(),
                          G_CALLBACK(+[](GObject*, GParamSpec*, Action* fn) { invoke(fn); }), new Action(std::move(fn)), destroy_action,
                          G_CONNECT_DEFAULT);
}

Window::Window(GtkApplication* application, std::unique_ptr<Lan::PrinterService> service)
    : app(application)
    , builder(gtk_builder_new_from_resource(APP_RESOURCES "/Window.ui"), g_object_unref)
    , view(GTK_GL_AREA(get("canvas")))
    , profiles(std::make_shared<Profiles>(Anycubic::profiles()))
    , engine(Anycubic::engine())
    , printers(std::move(service))
{
    initial = profiles->defaults();
    std::string setup_error;
    if (fs::exists(setup_file)) {
        try {
            initial = profiles->load_setup(setup_file);
        } catch (const std::exception& e) {
            setup_error = e.what();
        }
    }
    gtk_window_set_application(window(), app);
    history.open(initial);
    view.attach_guides(GTK_DRAWING_AREA(get("guides")));
    text_shortcuts = GTK_SHORTCUT_CONTROLLER(gtk_shortcut_controller_new());
    gtk_widget_add_controller(widget("window"), GTK_EVENT_CONTROLLER(text_shortcuts));
    bind_actions();
    setup();
    bind_editor();
    bind_design();
    bind_files();
    bind_profiles();
    bind_preview();
    bind_printers();
#ifdef __APPLE__
    bind_mac_menus();
#endif
    fired(window(), "unrealize", [this] {
        printer_dialog = nullptr;
        printers.monitor.reset();
    });
    g_object_bind_property(get("split"), "show-sidebar", get("sidebar-toggle"), "active",
                           GBindingFlags(G_BINDING_BIDIRECTIONAL | G_BINDING_SYNC_CREATE));
    auto sidebar = adw_breakpoint_new(adw_breakpoint_condition_parse("max-width: 930sp"));
    adw_breakpoint_add_setters(sidebar, get("split"), "collapsed", true, get("split"), "show-sidebar", false, nullptr);
    adw_application_window_add_breakpoint(ADW_APPLICATION_WINDOW(window()), sidebar);

    // Space for the toolbars depends on the sidebar's actual width and visibility.
    auto layout = ADW_BREAKPOINT_BIN(get("workspace-layout"));
    auto narrow = adw_breakpoint_new(adw_breakpoint_condition_parse("max-width: 780sp"));
    adw_breakpoint_add_setters(narrow, get("undo"), "visible", false, get("redo"), "visible", false, nullptr);
    adw_breakpoint_bin_add_breakpoint(layout, narrow);
    auto small = adw_breakpoint_new(adw_breakpoint_condition_parse("max-width: 680sp"));
    adw_breakpoint_add_setters(small, get("undo"), "visible", false, get("redo"), "visible", false, get("bed-info"), "visible", false,
                               get("compact-header"), "visible", true, get("printer-icon"), "visible", false, get("layer-text"),
                               "width-chars", 10, get("monitor-compact"), "visible", true, get("monitor-divider"), "visible", false,
                               get("printer-selection"), "max-width-chars", 10, get("printer-state"), "max-width-chars", 12, get("bottom"),
                               "spacing", 2, get("summary"), "margin-end", 0, nullptr);
    // Keep the same controls and focus targets as the two toolbars wrap.
    auto relocate = [this, small](const char* wide, const char* compact) {
        auto move = [](AdwBin* source, AdwBin* target) {
            g_autoptr(GtkWidget) child = GTK_WIDGET(g_object_ref(adw_bin_get_child(source)));
            adw_bin_set_child(source, nullptr);
            adw_bin_set_child(target, child);
        };
        auto from = ADW_BIN(get(wide));
        auto to   = ADW_BIN(get(compact));
        fired(small, "apply", [=] { move(from, to); });
        fired(small, "unapply", [=] { move(to, from); });
    };
    relocate("file-header", "file-toolbar");
    relocate("mode-header", "mode-toolbar");
    relocate("monitor-inline", "monitor-compact");
#ifdef KLEIN_MCP
    bind_sharing(small);
#endif
    bind_monitor();
    adw_breakpoint_bin_add_breakpoint(layout, small);
    tool(widget("tools"), "edit-copy-symbolic", _("Duplicate Model"), "win.duplicate");
    auto rotate = tool(widget("tools"), "object-rotate-left-symbolic", _("Rotate Model 90° Counterclockwise Around Z"), "win.rotate");
    for (auto button : {widget("open"), widget("export-button"), widget("print"), widget("undo"), widget("redo"), rotate}) {
        auto action           = gtk_actionable_get_action_name(GTK_ACTIONABLE(button));
        g_auto(GStrv) keys    = gtk_application_get_accels_for_action(app, action);
        auto            local = text_accels.find(action);
        auto            key   = local == text_accels.end() ? keys[0] : local->second.c_str();
        guint           value;
        GdkModifierType modifiers;
        if (key && gtk_accelerator_parse(key, &value, &modifiers)) {
            g_autofree char* label = gtk_accelerator_get_label(value, modifiers);
            auto             text  = std::string(gtk_widget_get_tooltip_text(button)) + " (" + label + ")";
            gtk_widget_set_tooltip_text(button, text.c_str());
        }
    }
    tool(widget("tools"), "view-grid-symbolic", _("Arrange Models"), "win.arrange");
    tool(widget("tools"), "edit-delete-symbolic", _("Remove Model"), "win.delete");
    tool(widget("zoom"), "zoom-out-symbolic", _("Zoom Out"), "win.zoom-out");
    tool(widget("zoom"), "zoom-in-symbolic", _("Zoom In"), "win.zoom-in");
    tool(widget("zoom"), "zoom-fit-best-symbolic", _("Fit Models"), "win.fit");
    tool(widget("zoom"), "view-restore-symbolic", _("Reset View"), "win.home");
    auto menu_button = [this](const char* parent, const char* id, const char* label) {
        auto button = gtk_menu_button_new();
        gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(button), G_MENU_MODEL(get(id)));
        gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(button), "view-more-symbolic");
        gtk_widget_set_tooltip_text(button, label);
        gtk_box_append(GTK_BOX(get(parent)), button);
    };
    menu_button("tools", "model-menu", _("Model Tools"));
    menu_button("zoom", "camera-menu", _("View Options"));
    view.select = [this](int i, bool extend, int face, Vec point) {
        if (busy)
            return;
        if (view.measurement) {
            view.measurement->place(point);
            show_measurement();
        } else if (surface_tool) {
            auto tool = std::exchange(surface_tool, {});
            refresh();
            gtk_widget_set_cursor_from_name(widget("canvas"), nullptr);
            try {
                tool(i, face, point);
            } catch (const std::exception& e) {
                info(_("Model Tool"), e.what());
            }
        } else
            select(i, extend);
    };
    view.move = [this](int index, Vec position) {
        if (busy)
            return;
        auto next = project();
        if (next.plate().locked)
            return;
        if (!next.plate().includes(index))
            next.plate().choose(index);
        next.plate().move_selection(position - next.plate().parts.at(index).position);
        edit(std::move(next));
    };
    view.failure = [this](auto message) { info(_("3D View Unavailable"), message); };
    setup_plate_selector(GTK_DROP_DOWN(get("plates")));
    changed(get("plates"), "selected", [this] {
        if (syncing || busy)
            return;
        auto id = gtk_drop_down_get_selected(GTK_DROP_DOWN(get("plates")));
        if (id >= project().plates.size() || id == project().active)
            return;
        switch_plate(id);
        view.fit(bool(result));
    });
    changed(get("mode"), "active", [this] {
        if (syncing || busy)
            return;
        if (!result && adw_toggle_group_get_active(ADW_TOGGLE_GROUP(get("mode"))) == 1)
            g_action_group_activate_action(G_ACTION_GROUP(window()), "slice", nullptr);
        else
            refresh();
    });
    fired(get("notice"), "button-clicked", [this] {
        clear_tools();
        refresh();
    });
    g_signal_connect(window(), "close-request", G_CALLBACK(+[](GtkWindow*, Window* self) -> gboolean { return self->close(); }), this);
    auto drop = gtk_drop_target_new(GDK_TYPE_FILE_LIST, GDK_ACTION_COPY);
    g_signal_connect(drop, "drop", G_CALLBACK(+[](GtkDropTarget*, const GValue* value, double, double, Window* self) -> gboolean {
                         if (self->busy || adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(self->window())))
                             return false;
                         auto                  list = static_cast<GdkFileList*>(g_value_get_boxed(value));
                         std::vector<fs::path> paths;
                         for (auto it = gdk_file_list_get_files(list); it; it = it->next) {
                             g_autofree char* file = g_file_get_path(G_FILE(it->data));
                             if (file)
                                 paths.emplace_back(file);
                         }
                         self->open(paths);
                         return !paths.empty();
                     }),
                     this);
    gtk_widget_add_controller(widget("window"), GTK_EVENT_CONTROLLER(drop));
    refresh();
    gtk_window_set_focus(window(), widget("start"));
    if (!setup_error.empty())
        info(_("Saved Setup Unavailable"),
             setup_error + "\n" + initial.machine + "\n" +
                 _("Review the printer defaults before slicing. You can save a replacement setup from the main menu."));
}

Window::~Window()
{
#ifdef KLEIN_MCP
    sharing.reset();
#endif
    if (backup_timer)
        g_source_remove(backup_timer);
    printer_dialog = nullptr;
    printers.monitor.reset();
    printers.service.reset();
    std::error_code ec;
    fs::remove(recovery, ec);
    builder.reset();
}

void Window::present() { gtk_window_present(window()); }

void Window::action(const char* name, const char* shortcut, Action fn)
{
    g_autoptr(GSimpleAction) item = g_simple_action_new(name, nullptr);
    g_signal_connect_data(item, "activate", G_CALLBACK(+[](GSimpleAction*, GVariant*, Action* fn) { invoke(fn); }),
                          new Action([this, name, fn = std::move(fn)] {
                              if ((busy && g_strcmp0(name, "cancel") != 0) ||
                                  adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(window())))
                                  return;
                              try {
                                  fn();
                              } catch (const std::exception& e) {
                                  info(_("Action Failed"), e.what());
                              }
                          }),
                          destroy_action, G_CONNECT_DEFAULT);
    g_action_map_add_action(G_ACTION_MAP(window()), G_ACTION(item));
    if (!shortcut)
        return;
    // GTK runs application accelerators before the focused widget sees a key.
    // Handle keys that also edit text after it, or Delete would do nothing in
    // the Transform fields. Menus show these with an accel attribute.
    static const std::set<std::string> editing  = {"Delete",     "Home",       "<Control>a", "<Control>c",
                                                   "<Control>x", "<Control>v", "<Control>z", "<Control><Shift>z"};
    const auto                         detailed = "win." + std::string(name);
    bool                               after_text = editing.count(shortcut);
#ifdef __APPLE__
    if (g_str_equal(name, "preferences"))
        return; // GTK assigns Command-comma to app.preferences.
    std::string mac_key = shortcut;
    if (g_str_has_prefix(shortcut, "<Control>"))
        mac_key.replace(0, strlen("<Control>"), "<Meta>");
    // The delete key of a Mac sends BackSpace. Delete is fn+delete.
    if (mac_key == "Delete")
        mac_key = "BackSpace";
    shortcut = mac_key.c_str();
#endif
    if (after_text) {
        text_accels[detailed] = shortcut;
#ifdef __APPLE__
        if (mac_key == "BackSpace")
            shortcut = "BackSpace|Delete";
#endif
        gtk_shortcut_controller_add_shortcut(text_shortcuts, gtk_shortcut_new(gtk_shortcut_trigger_parse_string(shortcut),
                                                                              gtk_named_action_new(detailed.c_str())));
        return;
    }
    const char* keys[] = {shortcut, nullptr};
    gtk_application_set_accels_for_action(app, detailed.c_str(), keys);
}
void Window::enable(const char* name, bool on)
{
    auto a = g_action_map_lookup_action(G_ACTION_MAP(window()), name);
    g_simple_action_set_enabled(G_SIMPLE_ACTION(a), on);
}

void Window::bind_actions()
{
    for (auto name : {"labels", "handles"}) {
        g_autoptr(GSimpleAction) toggle = g_simple_action_new_stateful(name, nullptr, g_variant_new_boolean(false));
        g_signal_connect(toggle, "change-state", G_CALLBACK(+[](GSimpleAction* action, GVariant* value, Window* self) {
                             auto& flag = g_str_equal(g_action_get_name(G_ACTION(action)), "labels") ? self->view.labels :
                                                                                                       self->view.handles;
                             flag       = g_variant_get_boolean(value);
                             g_simple_action_set_state(action, value);
                             gtk_widget_queue_draw(self->widget("guides"));
                         }),
                         this);
        g_action_map_add_action(G_ACTION_MAP(window()), G_ACTION(toggle));
    }
    action("open", "<Control>o", [this] { choose(FileAction::Open); });
    action("new", "<Control>n", [this] {
        ask_to_save([this] {
            std::error_code ec;
            fs::remove(recovery, ec);
            history.open(initial);
            file.clear();
            invalidate();
        });
    });
    action("save-setup", nullptr, [this] {
        profiles->save_setup(project(), setup_file);
        initial = profiles->load_setup(setup_file);
        toast(_("New projects will use this print setup"));
    });
    action("save", "<Control>s", [this] {
        if (file.empty())
            choose(FileAction::Save);
        else
            save(file);
    });
    action("save-as", "<Control><Shift>s", [this] { choose(FileAction::Save); });
    action("export-package", nullptr, [this] { choose(FileAction::Package); });
    action("export", "<Control>e", [this] { choose(FileAction::Gcode); });
    action("sample", nullptr, [this] {
        add({sample_part()});
        view.fit(true);
    });
    action("undo", "<Control>z", [this] {
        history.undo();
        invalidate();
    });
    action("redo", "<Control><Shift>z", [this] {
        history.redo();
        invalidate();
    });
    action("sidebar", "F9", [this] {
        auto split = ADW_OVERLAY_SPLIT_VIEW(get("split"));
        adw_overlay_split_view_set_show_sidebar(split, !adw_overlay_split_view_get_show_sidebar(split));
    });
    action("advanced", "<Control>f", [this] { advanced(); });
    action("reset", nullptr, [this] {
        auto p = project();
        p.overrides.clear();
        edit(std::move(p));
    });
    action("add-plate", "<Control>t", [this] {
        auto p = project();
        append_plate(p, std::string(_("Plate")) + " " + std::to_string(p.plates.size() + 1));
        edit(std::move(p));
    });
    action("remove-plate", nullptr, [this] {
        auto p = project();
        remove_plate(p);
        edit(std::move(p));
    });
    action("duplicate", "<Control>d", [this] { add(project().plate().chosen()); });
    action("delete", "Delete", [this] {
        auto  p     = project();
        auto& plate = p.plate();
        plate.remove_selected();
        edit(std::move(p));
    });
    action("rotate", "<Control>r", [this] {
        auto p = project();
        for (int i = 0; i < int(p.plate().parts.size()); ++i)
            if (p.plate().includes(i)) {
                auto& angle = p.plate().parts[i].rotation.z();
                angle       = std::fmod(angle + 90, 360.f);
            }
        edit(std::move(p));
        view.animate_quarter_turn();
    });
    action("center", nullptr, [this] {
        auto   p   = project();
        auto   bed = profiles->machine(p).bed;
        Bounds bounds;
        for (auto& part : p.plate().chosen())
            bounds.extend(part.bounds());
        for (int i = 0; i < int(p.plate().parts.size()); ++i)
            if (p.plate().includes(i))
                p.plate().parts[i].position.head<2>() += (bed * .5f - bounds.center()).head<2>();
        edit(std::move(p));
    });
    action("arrange", "<Control><Shift>a", [this] {
        auto p = project();
        p.plate().arrange(profiles->machine(p).bed, spacing, auto_rotate);
        edit(std::move(p));
        view.fit();
    });
    action("home", "Home", [this] { view.fit(); });
    action("fit", "<Control>0", [this] { view.fit(true); });
    action("top", nullptr, [this] { view.top(); });
    action("zoom-in", "<Control>plus", [this] { view.zoom(1.25f); });
    action("zoom-out", "<Control>minus", [this] { view.zoom(0.8f); });
    action("slice", "<Control>Return", [this] { slice(); });
    action("cancel", "Escape", [this] {
        printers.cancel_check();
        if (cancel)
            cancel->store(true);
        if (surface_tool || view.stroke || view.measurement) {
            clear_tools();
            refresh();
        }
    });
    action("shortcuts", "<Control>question", [this] {
        auto dialog  = adw_shortcuts_dialog_new();
        auto section = [&](const char* name, std::initializer_list<std::pair<const char*, const char*>> shortcuts) {
            auto group = adw_shortcuts_section_new(name);
            for (auto& [label, action] : shortcuts) {
                auto text = text_accels.find(action);
                adw_shortcuts_section_add(group, text == text_accels.end() ? adw_shortcuts_item_new_from_action(label, action) :
                                                                             adw_shortcuts_item_new(label, text->second.c_str()));
            }
            adw_shortcuts_dialog_add(ADW_SHORTCUTS_DIALOG(dialog), group);
        };
        section(_("Project"), {{_("New Project"), "win.new"},
                               {_("Open Project or Add Models"), "win.open"},
                               {_("Save Project"), "win.save"},
                               {_("Save Project As"), "win.save-as"},
                               {_("Add Plate"), "win.add-plate"},
                               {_("Undo"), "win.undo"},
                               {_("Redo"), "win.redo"}});
        section(_("Models"), {{_("Duplicate"), "win.duplicate"},
                              {_("Remove"), "win.delete"},
                              {_("Rotate Model 90° Around Z"), "win.rotate"},
                              {_("Arrange"), "win.arrange"}});
        section(_("View"), {{_("Toggle Sidebar"), "win.sidebar"},
                            {_("Reset View"), "win.home"},
                            {_("Fit Models"), "win.fit"},
                            {_("Zoom In"), "win.zoom-in"},
                            {_("Zoom Out"), "win.zoom-out"}});
        section(_("Printing"), {{_("Advanced Settings"), "win.advanced"},
                                {_("Slice Plate"), "win.slice"},
                                {_("Cancel"), "win.cancel"},
                                {_("Export G-code"), "win.export"},
                                {_("Send to Printer"), "win.print"},
                                {_("Printer Status"), "win.printer-status"}});
        adw_dialog_present(dialog, GTK_WIDGET(window()));
    });
    action("about", nullptr, [this] {
        auto dialog = ADW_ABOUT_DIALOG(adw_about_dialog_new());
        adw_about_dialog_set_application_name(dialog, "Slicer Klein");
        adw_about_dialog_set_application_icon(dialog, APP_ID);
        adw_about_dialog_set_version(dialog, APP_VERSION);
        // TRANSLATORS: Replace this with your own name and optional address, one per line.
        adw_about_dialog_set_translator_credits(dialog, _("translator-credits"));
        adw_about_dialog_set_comments(dialog, _("A native GNOME slicer for Anycubic 3D printers"));
        adw_about_dialog_set_license_type(dialog, GTK_LICENSE_GPL_3_0);
        adw_dialog_present(ADW_DIALOG(dialog), GTK_WIDGET(window()));
    });
}

void Window::info(const char* title, const std::string& text)
{
    auto dialog = adw_alert_dialog_new(title, text.c_str());
    adw_alert_dialog_add_response(ADW_ALERT_DIALOG(dialog), "close", _("Close"));
    adw_dialog_present(dialog, GTK_WIDGET(window()));
}
void Window::toast(const std::string& text)
{
    auto message = adw_toast_new(text.c_str());
    adw_toast_set_timeout(message, 2);
    adw_toast_set_use_markup(message, false);
    adw_toast_overlay_add_toast(ADW_TOAST_OVERLAY(get("toasts")), message);
}
void Window::edit(Project next)
{
    if (busy)
        return;
    try {
        if (prepare_edit(*profiles, next))
            toast(_("Filament order reset for the new slot count"));
    } catch (const std::exception& e) {
        refresh();
        info(_("Check Print Settings"), e.what());
        return;
    }
    commit_edit(history, results, std::move(next));
    clear_tools();
    auto it      = results.find(project().active);
    auto current = it == results.end() ? nullptr : it->second;
    if (current != result)
        plate_result(current);
    else
        refresh();
}
void Window::select(int index, bool extend)
{
    if (busy)
        return;
    history.project.plate().choose(index, extend);
    refresh();
    adw_toggle_group_set_active(ADW_TOGGLE_GROUP(get("panel")), 1);
    adw_overlay_split_view_set_show_sidebar(ADW_OVERLAY_SPLIT_VIEW(get("split")), true);
}
void Window::add(std::vector<Part> parts, OpenMode mode)
{
    if (project().plate().locked) {
        toast(_("Unlock this plate before adding models"));
        return;
    }
    auto p     = project();
    auto first = p.plate().parts.size();
    // A copy without its base starts on the bed. Keep relative Z within a copied stack.
    float bottom = parts.empty() ? 0 : parts.front().position.z();
    for (auto& part : parts)
        bottom = std::min(bottom, part.position.z());
    for (auto& part : parts) {
        part.position.z() -= bottom;
        p.plate().parts.push_back(std::move(part));
    }
    p.plate().choose(int(p.plate().parts.size()) - 1);
    p.plate().arrange(profiles->machine(p).bed, spacing, auto_rotate, first);
    if (mode == OpenMode::NewProject) {
        profiles->validate(p);
        history.open(std::move(p), false);
        invalidate();
    } else
        edit(std::move(p));
    view.fit();
}
void Window::invalidate()
{
    clear_tools();
    results.clear();
    result.reset();
    if (!history.dirty()) {
        std::error_code ec;
        fs::remove(recovery, ec);
    }
    refresh();
}
void Window::update_layer()
{
    if (!result)
        return;
    int n = int(gtk_range_get_value(GTK_RANGE(get("layers"))));
    if (n < 1 || size_t(n) > result->layers.size())
        return;
    auto text = std::string(_("Layer")) + " " + std::to_string(n) + " · " + decimal(result->layers[n - 1].z) + " mm";
    gtk_label_set_text(GTK_LABEL(get("layer-text")), text.c_str());
    trace_move(n);
    view.layer(n, gtk_check_button_get_active(GTK_CHECK_BUTTON(get("isolate"))));
}

void Window::refresh()
{
    syncing       = true;
    auto& p       = project();
    auto& plate   = p.plate();
    auto& machine = profiles->machine(p);
    auto  mode    = ADW_TOGGLE_GROUP(get("mode"));
    // A pending Preview request returns to Prepare if slicing fails or is cancelled.
    if (!busy && !result)
        adw_toggle_group_set_active(mode, 0);
    bool empty = plate.parts.empty(), preview = result && adw_toggle_group_get_active(mode) == 1;
    auto title = (file.empty() ? std::string(_("Untitled")) : display_name(file.filename())) + " — Slicer Klein";
    if (history.dirty())
        title = "• " + title;
    gtk_window_set_title(window(), title.c_str());
    sync_settings();
    auto plates = GTK_DROP_DOWN(get("plates"));
    auto model  = gtk_drop_down_get_model(plates);
    bool same   = model && g_list_model_get_n_items(model) == p.plates.size();
    for (size_t i = 0; same && i < p.plates.size(); ++i)
        same = p.plates[i].name == gtk_string_list_get_string(GTK_STRING_LIST(model), i);
    if (!same) {
        g_autoptr(GtkStringList) names = gtk_string_list_new(nullptr);
        for (auto& pl : p.plates)
            gtk_string_list_append(names, pl.name.c_str());
        gtk_drop_down_set_model(plates, G_LIST_MODEL(names));
    }
    gtk_drop_down_set_selected(plates, p.active);
    auto issue = plate.issue(machine.bed);
    if (!g_file_test(engine.c_str(), G_FILE_TEST_IS_EXECUTABLE))
        issue = _("Install AnycubicSlicerNext to slice this plate.");
    const bool can_slice = !empty && issue.empty();
    if (result && !result->warning.empty())
        issue = result->warning;
    adw_banner_set_title(ADW_BANNER(get("notice")), issue.c_str());
    adw_banner_set_revealed(ADW_BANNER(get("notice")), !issue.empty());
    gtk_stack_set_visible_child(GTK_STACK(get("pages")), widget(empty ? "empty" : "scene"));
    gtk_widget_set_visible(widget("open"), !empty && !preview);
    gtk_widget_set_visible(widget("model-toolbar"), !preview);
    gtk_widget_set_visible(widget("design"), !preview);
    gtk_widget_set_visible(widget("rotation"), plate.selected >= 0);
    if (plate.selected >= 0) {
        auto             angle = decimal(plate.parts[plate.selected].rotation.z());
        g_autofree char* text  = g_strdup_printf(_("Z rotation %s°"), angle.c_str());
        gtk_label_set_text(GTK_LABEL(get("rotation")), text);
    }
    show_key(preview);
    if (!preview) {
        gtk_widget_set_visible(widget("trace-bar"), false);
        view.move_limit = 0;
        trace_layer     = 0;
    }
    gtk_widget_set_visible(widget("layer-bar"), preview);
    auto preview_toggle = ADW_TOGGLE(get("preview-toggle"));
    adw_toggle_set_enabled(preview_toggle, result || can_slice);
    adw_toggle_set_tooltip(preview_toggle, result    ? _("Show sliced layers") :
                                           empty     ? _("Add a model to preview layers") :
                                           can_slice ? _("Slice this plate and preview the layers") :
                                                       issue.c_str());
    view.colors = p.colors;
    view.show(plate, machine.bed, preview ? result : nullptr, machine.assets);
    if (preview)
        update_layer();
    for (auto key : {"open", "new", "save", "save-as", "save-setup", "advanced", "add-plate"})
        enable(key, !busy);
    for (auto key : {"duplicate", "delete", "rotate", "center", "arrange"})
        enable(key, !busy && plate.selected >= 0);
    enable("remove-plate", !busy && p.plates.size() > 1);
    enable("undo", !busy && history.can_undo());
    enable("redo", !busy && history.can_redo());
    enable("reset", !busy && !p.overrides.empty());
    enable("slice", !busy && can_slice);
    enable("process-copy", !busy && result != nullptr);
    enable("export-package", !busy && result && result->package);
    enable("export", !busy && result != nullptr);
    for (auto id : {"panels", "plates", "mode"})
        gtk_widget_set_sensitive(widget(id), !busy);
    sync_editor(preview);
    enable("labels", !preview && !empty);
    enable("handles", !preview && !plate.locked && plate.selected >= 0);
    for (auto key : {"statistics", "diagnostics", "toolpaths"})
        enable(key, !busy && preview);
    bool tracing = gtk_widget_get_visible(widget("trace-bar"));
    enable("trace", !busy && preview && !tracing);
    enable("close-trace", !busy && preview && tracing);
    enable("layer-action", !busy && preview && !plate.locked);
    bool printable = preview && !busy && machine.supports_lan_printing();
#ifdef KLEIN_MCP
    enable("share-agent", !busy || sharing);
#endif
    enable("print", printable);
    enable("printers", !busy);
    sync_monitor();
    gtk_widget_set_visible(widget("print"), printable);
    gtk_widget_set_visible(widget("export-button"), printable);
    gtk_widget_set_visible(widget("primary"), !printable && (!busy || cancel != nullptr || printers.checking()));
    gtk_button_set_label(GTK_BUTTON(get("primary")), busy ? _("Cancel") : preview ? _("Export G-code") : _("Slice Plate"));
    gtk_actionable_set_action_name(GTK_ACTIONABLE(get("primary")), busy ? "win.cancel" : preview ? "win.export" : "win.slice");
    gtk_spinner_set_spinning(GTK_SPINNER(get("spinner")), busy);
    gtk_widget_set_visible(widget("spinner"), busy);
    std::string summary;
    if (result) {
        summary = result->duration + "  ·  " + result->grams + " g  ·  " + std::to_string(result->layers.size()) + _(" layers");
    } else if (!empty) {
        summary = std::to_string(plate.parts.size()) + (plate.parts.size() == 1 ? _(" model") : _(" models"));
        if (plate.selected >= 0)
            summary += "  ·  " + plate.parts[plate.selected].name;
    } else
        summary = _("No models on this plate");
    if (!busy)
        gtk_label_set_text(GTK_LABEL(get("summary")), summary.c_str());
    gtk_widget_set_tooltip_text(widget("summary"), busy ? nullptr : summary.c_str());
    syncing = false;
}

void Window::job(const char* status, std::function<Action()> run)
{
    if (busy)
        return;
    busy = true;
    refresh();
    gtk_label_set_text(GTK_LABEL(get("summary")), status);
    struct Task
    {
        Window*                 window;
        std::function<Action()> work;
        Action                  finish;
        std::string             error;
    };
    auto data             = new Task{this, std::move(run), {}, {}};
    g_autoptr(GTask) task = g_task_new(
        nullptr, nullptr,
        [](GObject*, GAsyncResult*, gpointer ptr) {
            std::unique_ptr<Task> task(static_cast<Task*>(ptr));
            auto                  self      = task->window;
            bool                  cancelled = self->cancel && self->cancel->load();
            bool                  failed    = !cancelled && !task->error.empty();
            self->cancel.reset();
            self->busy = false;
            self->refresh();
            if (cancelled)
                self->toast(_("Slicing cancelled"));
            else if (!task->error.empty())
                self->info(_("Could Not Complete the Operation"), task->error);
            else {
                try {
                    task->finish();
                } catch (const std::exception& e) {
                    failed = true;
                    self->info(_("Operation Failed"), e.what());
                }
            }
            self->finish_closing(failed);
        },
        data);
    g_task_set_task_data(task, data, nullptr);
    g_task_run_in_thread(task, [](GTask* task, gpointer, gpointer data, GCancellable*) {
        auto t = static_cast<Task*>(data);
        try {
            t->finish = t->work();
        } catch (const std::exception& e) {
            t->error = e.what();
        }
        g_task_return_boolean(task, true);
    });
}

// Closing waits for work in flight. After a failure, drop the close request.
// Adwaita would close the new error dialog instead of the window, and nobody
// would learn that an unconfirmed print may already be running.
void Window::finish_closing(bool failed)
{
    if (!closing || !gtk_window_get_application(window()))
        return;
    closing = false;
    if (!failed)
        gtk_window_close(window());
}

void Window::offer_projects(std::vector<fs::path> paths, Action create)
{
    g_autofree char* name        = paths.size() == 1 ? g_filename_display_basename(paths.front().c_str()) : nullptr;
    bool             available   = !busy && !adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(window()));
    const char*      description = name ? _("Open a new window, or add the models to the active plate using the current print setup.") :
                                          _("Open each 3MF separately and STL files together, or add all models to the active plate.");
    if (!available)
        description = _("Finish the current operation before adding models to this project.");
    else if (project().plate().locked)
        description = _("Unlock this plate before adding models");
    auto dialog = ADW_ALERT_DIALOG(adw_alert_dialog_new(name ? name : _("Open Files"), description));
    adw_alert_dialog_add_responses(dialog, "cancel", _("Cancel"), "add", _("Add to Current Project"), "new", _("New Project"), nullptr);
    adw_alert_dialog_set_response_enabled(dialog, "add", available && !project().plate().locked);
    adw_alert_dialog_set_close_response(dialog, "cancel");
    adw_alert_dialog_set_default_response(dialog, "new");
    adw_alert_dialog_set_response_appearance(dialog, "new", ADW_RESPONSE_SUGGESTED);
    on_response(dialog, "new", std::move(create));
    on_response(dialog, "add", [this, paths = std::move(paths)] { open(paths, OpenMode::AddModels); });
    adw_dialog_present(ADW_DIALOG(dialog), GTK_WIDGET(window()));
}

void Window::open(std::vector<fs::path> paths, OpenMode mode)
{
    if (busy || paths.empty())
        return;
    if (paths.size() == 1 && extension(paths.front()) == ".gcode") {
        inspect(paths.front());
        return;
    }
    auto project_file = std::find_if(paths.begin(), paths.end(), [](auto& path) { return extension(path) == ".3mf"; });
    if (project_file != paths.end() && mode != OpenMode::AddModels) {
        if (paths.size() != 1) {
            info(_("Open One Project"), _("Open a 3MF project separately from other models."));
            return;
        }
        ask_to_save([this, path = *project_file, mode] {
            auto defaults = profiles->defaults(project().machine);
            job(_("Opening project…"), [this, path, defaults, mode, catalog = profiles] {
                auto doc = open_project(path, defaults, catalog.get());
                catalog->validate(doc.project);
                return [this, doc = std::move(doc), path, mode]() mutable {
                    std::error_code ec;
                    fs::remove(recovery, ec);
                    history.open(std::move(doc.project), mode == OpenMode::Normal);
                    bool native = doc.format == ProjectFormat::Native;
                    file        = native && mode == OpenMode::Normal ? path : fs::path{};
                    if (mode != OpenMode::Recovery)
                        remember(path);
                    invalidate();
                    view.fit();
                    if (doc.format == ProjectFormat::Presets)
                        info(_("Imported 3MF Presets"),
                             _("Matched the printer, filament and print profile. Review the imported settings and placement. Custom "
                               "G-code, split-triangle paint and unsupported options were omitted."));
                    else if (!native)
                        info(_("Imported 3MF Models"), _("Only model geometry was imported. Review placement, printer and material before "
                                                         "slicing. Save a new project to keep your settings."));
                };
            });
        });
        return;
    }
    if (project().plate().locked) {
        toast(_("Unlock this plate before adding models"));
        return;
    }
    job(_("Loading models…"), [this, paths, mode, catalog = profiles, machine = project().machine] {
        std::vector<Part> parts;
        for (auto& path : paths) {
            if (extension(path) == ".3mf") {
                auto doc = open_project(path, catalog->defaults(machine), catalog.get());
                // Only model data crosses projects. Leave the destination setup, commands and layer actions intact.
                auto first = parts.size();
                for (auto& plate : doc.project.plates)
                    for (auto& part : plate.parts)
                        parts.push_back(std::move(part));
                if (parts.size() == first)
                    throw std::runtime_error(_("No models in this 3MF project."));
            } else {
                for (auto& part : import_models(path))
                    parts.push_back(std::move(part));
            }
        }
        return [this, paths, mode, parts = std::move(parts)]() mutable {
            auto count = project().plate().parts.size();
            add(std::move(parts), mode);
            if (project().plate().parts.size() == count)
                return;
            for (auto& path : paths)
                remember(path);
        };
    });
}

void Window::save(fs::path path, Action after)
{
    if (extension(path) != ".3mf") {
        info(_("Check the File Name"), _("Use the .3mf extension for projects."));
        return;
    }
    job(_("Saving project…"), [this, path, after, snapshot = project(), catalog = profiles] {
        save_project(path, snapshot, ProjectFormat::Native, catalog.get());
        return [this, path, after] {
            file = path;
            remember(path);
            std::error_code ec;
            fs::remove(recovery, ec);
            history.mark_saved();
            refresh();
            toast(_("Project saved"));
            if (after)
                after();
        };
    });
}

void Window::choose(FileAction operation, Action after)
{
    bool saving                     = operation != FileAction::Open;
    bool gcode                      = operation == FileAction::Gcode;
    bool package                    = operation == FileAction::Package;
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, !saving ? _("Open Project or Add Models") :
                                      package ? _("Export Sliced 3MF") :
                                      gcode   ? _("Export G-code") :
                                                _("Save Project"));
    g_autoptr(GtkFileFilter) types = gtk_file_filter_new();
    gtk_file_filter_set_name(types, package ? _("Sliced 3MF") :
                                    gcode   ? _("G-code") :
                                    saving  ? _("3MF project") :
                                              _("Models, projects, ZIP and G-code files"));
    gtk_file_filter_add_suffix(types, gcode ? "gcode" : "3mf");
    if (!saving) {
        for (auto suffix : {"stl", "obj", "amf", "svg", "zip", "gcode"})
            gtk_file_filter_add_suffix(types, suffix);
#ifndef KLEIN_NO_STEP
        gtk_file_filter_add_suffix(types, "stp");
        gtk_file_filter_add_suffix(types, "step");
#endif
    }
    g_autoptr(GListStore) filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
    g_list_store_append(filters, types);
    gtk_file_dialog_set_filters(dialog, G_LIST_MODEL(filters));
    if (!saving) {
        ++choosing;
        gtk_file_dialog_open_multiple(
            dialog, window(), nullptr,
            [](GObject* object, GAsyncResult* r, gpointer ptr) {
                std::unique_ptr<std::weak_ptr<Window*>> owner(static_cast<std::weak_ptr<Window*>*>(ptr));
                g_autoptr(GError) error     = nullptr;
                g_autoptr(GListModel) files = gtk_file_dialog_open_multiple_finish(GTK_FILE_DIALOG(object), r, &error);
                auto alive                  = owner->lock();
                if (!alive)
                    return;
                auto self = *alive;
                --self->choosing;
                if (files)
                    self->open(paths_for(files));
                else if (!g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
                    self->info(_("Could Not Open"), error->message);
            },
            new std::weak_ptr<Window*>(lifetime));
        return;
    }
    auto name = file.empty() ? project().plate().name : display_name(file.stem());
    if ((gcode || package) && !file.empty() && project().plates.size() > 1)
        name += "-" + project().plate().name;
    if ((package || gcode) && !filename_pattern.empty())
        name = export_stem(project(), file.empty() ? _("Untitled") : display_name(file.stem()), filename_pattern);
    if (package)
        name += ".gcode";
    for (char& c : name)
        if (c == '/' || c == '\\')
            c = '-';
    gtk_file_dialog_set_initial_name(dialog, (name + (gcode ? ".gcode" : ".3mf")).c_str());
    struct Save
    {
        std::weak_ptr<Window*>  owner;
        std::shared_ptr<Result> output;
        Action                  after;
        bool                    package;
    };
    ++choosing;
    gtk_file_dialog_save(
        dialog, window(), nullptr,
        [](GObject* object, GAsyncResult* r, gpointer ptr) {
            std::unique_ptr<Save> request(static_cast<Save*>(ptr));
            g_autoptr(GError) error = nullptr;
            g_autoptr(GFile) file   = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(object), r, &error);
            auto alive              = request->owner.lock();
            if (!alive)
                return;
            auto self = *alive;
            --self->choosing;
            if (!file) {
                if (!g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
                    self->info(_("Could Not Save"), error->message);
                return;
            }
            g_autofree char* path = g_file_get_path(file);
            if (!path) {
                self->info(_("Could Not Save"), _("Choose a local folder."));
                return;
            }
            if (!request->output) {
                self->save(path, request->after);
                return;
            }
            if (self->result != request->output) {
                self->info(_("Slice Again"), _("The project changed before export."));
                return;
            }
            if (extension(path) != (request->package ? ".3mf" : ".gcode")) {
                self->info(_("Check the File Name"), request->package ? _("Use the .3mf extension.") : _("Use the .gcode extension."));
                return;
            }
            self->export_result(path);
        },
        new Save{lifetime, (gcode || package) ? result : nullptr, std::move(after), package});
}

void Window::export_result(const fs::path& path)
{
    if (!result || busy)
        return;
    bool package = extension(path) == ".3mf";
    if (!package && extension(path) != ".gcode")
        return;
    if (package && !file.empty()) {
        std::error_code ec;
        if (fs::equivalent(path, file, ec)) {
            info(_("Choose a Different File"), _("Keep your editable project separate from the sliced 3MF."));
            return;
        }
    }
    job(_("Exporting…"), [this, path, output = result, package] {
        if (package)
            export_package(path, *output);
        else
            export_gcode(path, *output);
        return [this, package] { toast(package ? _("Sliced 3MF exported") : _("G-code exported")); };
    });
}

void Window::ask_to_save(Action next)
{
    if (!history.dirty()) {
        next();
        return;
    }
    auto confirm = ADW_ALERT_DIALOG(
        adw_alert_dialog_new(_("Save Changes?"), _("Save the project to keep your models and print settings.")));
    adw_alert_dialog_add_responses(confirm, "cancel", _("Cancel"), "discard", _("Discard"), "save", _("Save"), nullptr);
    adw_alert_dialog_set_close_response(confirm, "cancel");
    adw_alert_dialog_set_default_response(confirm, "save");
    adw_alert_dialog_set_response_appearance(confirm, "discard", ADW_RESPONSE_DESTRUCTIVE);
    adw_alert_dialog_set_response_appearance(confirm, "save", ADW_RESPONSE_SUGGESTED);
    auto save_next = [this, next] {
        if (file.empty())
            choose(FileAction::Save, next);
        else
            save(file, next);
    };
    on_response(confirm, "discard", next);
    on_response(confirm, "save", save_next);
    adw_dialog_present(ADW_DIALOG(confirm), GTK_WIDGET(window()));
}

bool Window::close()
{
    if (busy) {
        closing = true;
        printers.cancel_check();
        if (cancel)
            cancel->store(true);
        return true;
    }
    if (!history.dirty())
        return false;
    ask_to_save([this] { gtk_window_destroy(window()); });
    return true;
}
} // namespace SlicerKlein::Gnome
