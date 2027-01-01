// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Session.hpp"
#ifdef __APPLE__
#include "application/Anycubic.hpp"
#endif
#include <glib/gi18n.h>

namespace SlicerKlein::Gnome {
using namespace App;
Session::Session(GtkApplication* application) : app(application)
{
#ifdef __APPLE__
    bind_mac_actions();
#endif
    g_signal_connect(app, "activate", G_CALLBACK(+[](GtkApplication*, Session* self) {
                         if (auto window = self->current())
                             window->present();
                         else
                             self->open(nullptr, 0);
                     }),
                     this);
    g_signal_connect(app, "open",
                     G_CALLBACK(+[](GtkApplication*, GFile** files, int count, const char*, Session* self) { self->open(files, count); }),
                     this);
    // Let GTK finish the close request and unrealize the window before releasing its controller.
    g_signal_connect(app, "window-removed", G_CALLBACK(+[](GtkApplication*, GtkWindow* window, Session* self) {
                         if (!self->windows.count(window) || self->cleanup)
                             return;
                         self->cleanup = g_idle_add_once(
                             [](gpointer data) {
                                 auto session     = static_cast<Session*>(data);
                                 session->cleanup = 0;
                                 for (auto it = session->windows.begin(); it != session->windows.end();) {
                                     if (!gtk_window_get_application(it->first))
                                         it = session->windows.erase(it);
                                     else
                                         ++it;
                                 }
                             },
                             self);
                     }),
                     this);
}
Session::~Session()
{
    g_signal_handlers_disconnect_by_data(app, this);
    if (cleanup)
        g_source_remove(cleanup);
}

Window* Session::current() const
{
    // GtkApplication lists the most recently focused window first, including auxiliary windows.
    for (auto item = gtk_application_get_windows(app); item; item = item->next) {
        auto it = windows.find(GTK_WINDOW(item->data));
        if (it != windows.end())
            return it->second.get();
    }
    return nullptr;
}

Window* Session::create()
{
    try {
        auto window = std::make_unique<Window>(app);
        auto result = window.get();
        windows.emplace(result->window(), std::move(window));
        result->present();
        return result;
    } catch (const std::exception& e) {
        g_printerr("%s\n", e.what());
        status    = 1;
        auto win  = adw_application_window_new(app);
        auto page = adw_status_page_new();
        adw_status_page_set_icon_name(ADW_STATUS_PAGE(page), "dialog-warning-symbolic");
        adw_status_page_set_title(ADW_STATUS_PAGE(page), _("Could Not Load Printer Profiles"));
        // Status pages parse markup. An error can quote a path or a profile name.
        g_autofree char* details = g_markup_escape_text(e.what(), -1);
        adw_status_page_set_description(ADW_STATUS_PAGE(page),
                                        (std::string(_("Check the installed profiles and saved print setup.")) + "\n" + details).c_str());
        adw_application_window_set_content(ADW_APPLICATION_WINDOW(win), page);
        gtk_window_present(GTK_WINDOW(win));
        return nullptr;
    }
}

void Session::open(GFile** files, int count)
{
#ifdef __APPLE__
    if (!current() && (setup || !Anycubic::ready())) {
        for (int i = 0; i < count; ++i)
            pending.emplace_back(G_FILE(g_object_ref(files[i])), g_object_unref);
        show_setup();
        return;
    }
#endif
    if (!count) {
        create();
        return;
    }
    std::vector<fs::path> projects, stls, others;
    for (int i = 0; i < count; ++i) {
        g_autofree char* path = g_file_get_path(files[i]);
        if (!path)
            continue;
        auto ext = fs::path(path).extension();
        if (g_ascii_strcasecmp(ext.c_str(), ".3mf") == 0)
            projects.emplace_back(path);
        else if (g_ascii_strcasecmp(ext.c_str(), ".stl") == 0)
            stls.emplace_back(path);
        else
            others.emplace_back(path);
    }
    if (!projects.empty() || !stls.empty()) {
        // Each 3MF has its own print setup. A selection of loose meshes shares a plate.
        auto launch = [this, projects, stls] {
            for (const auto& path : projects)
                if (auto window = create())
                    window->open({path}, Window::OpenMode::NewProject);
            if (!stls.empty()) {
                if (auto window = create())
                    window->open(stls, Window::OpenMode::NewProject);
            }
        };
        if (auto window = current()) {
            projects.insert(projects.end(), stls.begin(), stls.end());
            window->present();
            window->offer_projects(std::move(projects), std::move(launch));
        } else
            launch();
    }
    if (!others.empty()) {
        if (auto window = create())
            window->open(std::move(others));
    }
}
} // namespace SlicerKlein::Gnome
