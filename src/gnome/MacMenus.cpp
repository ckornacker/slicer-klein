// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Session.hpp"
#include <glib/gi18n.h>

namespace SlicerKlein::Gnome {
namespace {
void application_command(GSimpleAction* action, GVariant*, GtkApplication* app)
{
    auto name   = g_action_get_name(G_ACTION(action));
    auto active = gtk_application_get_active_window(app);
    if (!active)
        return;
    if (g_str_equal(name, "close"))
        return gtk_window_close(active);
    if (g_str_equal(name, "quit")) {
        // Closing a project may prompt to save, cancel a job, or remove other
        // windows. Never bypass those handlers by quitting GApplication.
        std::vector<std::shared_ptr<GtkWindow>> windows;
        for (auto item = gtk_application_get_windows(app); item; item = item->next)
            windows.emplace_back(GTK_WINDOW(g_object_ref(item->data)), g_object_unref);
        for (auto& window : windows)
            if (gtk_window_get_application(window.get()))
                gtk_window_close(window.get());
        return;
    }
    for (auto item = gtk_application_get_windows(app); item; item = item->next)
        if (GTK_IS_APPLICATION_WINDOW(item->data) && g_action_group_has_action(G_ACTION_GROUP(item->data), name))
            return g_action_group_activate_action(G_ACTION_GROUP(item->data), name, nullptr);
}
} // namespace

void Session::bind_mac_actions()
{
    // GTK supplies the application menu, including Services and Hide.
    for (auto name : {"preferences", "about", "close", "quit"}) {
        g_autoptr(GSimpleAction) command = g_simple_action_new(name, nullptr);
        g_signal_connect_object(command, "activate", G_CALLBACK(application_command), app, G_CONNECT_DEFAULT);
        g_action_map_add_action(G_ACTION_MAP(app), G_ACTION(command));
    }
    const char* close[] = {"<Meta>w", nullptr};
    gtk_application_set_accels_for_action(app, "app.close", close);
}

void Window::bind_mac_menus()
{
    // GTK routes the native Edit commands to the focused widget first.
    // Reuse the model actions as fallbacks outside text fields.
    auto edits = [this](const char* prefix, std::initializer_list<const char*> names) {
        g_autoptr(GSimpleActionGroup) group = g_simple_action_group_new();
        for (auto name : names)
            g_action_map_add_action(G_ACTION_MAP(group), g_action_map_lookup_action(G_ACTION_MAP(window()), name));
        gtk_widget_insert_action_group(widget("window"), prefix, G_ACTION_GROUP(group));
    };
    edits("text", {"undo", "redo"});
    edits("clipboard", {"cut", "copy", "paste"});
    edits("selection", {"select-all", "delete"});

    // The in-window model menu has explicit accelerators for editing keys.
    for (auto id : {"selection-menu", "clipboard-menu"}) {
        auto menu = G_MENU_MODEL(get(id));
        for (int i = 0; i < g_menu_model_get_n_items(menu); ++i) {
            g_autofree char* action = nullptr;
            if (!g_menu_model_get_item_attribute(menu, i, G_MENU_ATTRIBUTE_ACTION, "s", &action) || !text_accels.count(action))
                continue;
            g_autoptr(GMenuItem) item = g_menu_item_new_from_model(menu, i);
            g_menu_item_set_attribute(item, "accel", "s", text_accels.at(action).c_str());
            g_menu_remove(G_MENU(menu), i);
            g_menu_insert_item(G_MENU(menu), i, item);
        }
    }

    if (gtk_application_get_menubar(app))
        return;
    g_autoptr(GMenu) bar = g_menu_new();
    auto submenu         = [&](const char* title) {
        g_autoptr(GMenu) menu = g_menu_new();
        g_menu_append_submenu(bar, title, G_MENU_MODEL(menu));
        return menu;
    };
    auto section = [this](GMenu* menu, const char* id) { g_menu_append_section(menu, nullptr, G_MENU_MODEL(get(id))); };

    auto file = submenu(_("File"));
    g_menu_append(file, _("New Project"), "win.new");
    g_menu_append(file, _("Open…"), "win.open");
    g_menu_append(file, _("Open Recent…"), "win.recent");
    g_menu_append(file, _("Close"), "app.close");
    g_menu_append(file, _("Save Project"), "win.save");
    g_menu_append(file, _("Save Project As…"), "win.save-as");
    section(file, "export-menu");
    g_menu_append(file, _("Export G-code…"), "win.export");
    g_menu_append(file, _("Print…"), "win.print");

    auto edit = submenu(_("Edit"));
    g_menu_append(edit, _("Undo"), "text.undo");
    g_menu_append(edit, _("Redo"), "text.redo");
    g_menu_append(edit, _("Cut"), "clipboard.cut");
    g_menu_append(edit, _("Copy"), "clipboard.copy");
    g_menu_append(edit, _("Paste"), "clipboard.paste");
    g_menu_append(edit, _("Remove"), "selection.delete");
    g_menu_append(edit, _("Select All"), "selection.select-all");
    g_menu_append(edit, _("Duplicate"), "win.duplicate");

    auto view = submenu(_("View"));
    g_menu_append(view, _("Toggle Sidebar"), "win.sidebar");
    g_menu_append(view, _("Reset View"), "win.home");
    g_menu_append(view, _("Fit Models"), "win.fit");
    g_menu_append(view, _("Zoom In"), "win.zoom-in");
    g_menu_append(view, _("Zoom Out"), "win.zoom-out");
    section(view, "camera-menu");
    g_menu_append_submenu(bar, _("Design"), G_MENU_MODEL(get("design-menu")));
    auto models = submenu(_("Models"));
    g_menu_append(models, _("Rotate Model 90° Around Z"), "win.rotate");
    g_menu_append(models, _("Arrange"), "win.arrange");
    g_menu_append(models, _("Print This Model First"), "win.earlier");
    g_menu_append(models, _("Copies and Fill…"), "win.copies");
    section(models, "replace-menu");
    g_menu_append_submenu(models, _("Geometry"), G_MENU_MODEL(get("geometry-menu")));
    g_menu_append_submenu(models, _("Orientation"), G_MENU_MODEL(get("orientation-menu")));
    section(models, "surface-menu");
    g_menu_append(models, _("Model Details…"), "win.details");
    auto plate = submenu(_("Plate"));
    g_menu_append(plate, _("Add Plate"), "win.add-plate");
    g_menu_append(plate, _("Slice Plate"), "win.slice");
    section(plate, "plate-menu");
    section(plate, "preview-menu");
    auto print = submenu(_("Printing"));
    g_menu_append(print, _("Printer Status"), "win.printer-status");
    g_menu_append(print, _("Advanced Settings"), "win.advanced");
    section(print, "setups-menu");
    section(print, "output-menu");

    g_autoptr(GMenu) windows  = g_menu_new();
    g_autoptr(GMenuItem) item = g_menu_item_new_submenu(_("Window"), G_MENU_MODEL(windows));
    g_menu_item_set_attribute(item, "gtk-macos-special", "s", "window-submenu");
    g_menu_append_item(bar, item);
    auto help = submenu(_("Help"));
    g_menu_append(help, _("Keyboard Shortcuts"), "win.shortcuts");
    g_menu_append(help, _("Help and Diagnostics"), "win.help");
    g_menu_append(help, _("Installation and Updates"), "win.versions");
    gtk_application_set_menubar(app, G_MENU_MODEL(bar));
}
} // namespace SlicerKlein::Gnome
