// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Session.hpp"
#include "application/Anycubic.hpp"
#include "config.h"
#include <glib/gi18n.h>

namespace SlicerKlein::Gnome {
void Session::show_setup()
{
    if (setup)
        return gtk_window_present(setup);
    setup   = GTK_WINDOW(adw_application_window_new(app));
    chooser = std::shared_ptr<GCancellable>(g_cancellable_new(), g_object_unref);
    fired(setup, "unrealize", [this] {
        setup = nullptr;
        pending.clear();
        g_cancellable_cancel(chooser.get());
        chooser.reset();
    });
    gtk_window_set_title(setup, "Slicer Klein");
    gtk_window_set_default_size(setup, 540, 560);
    auto view = ADW_TOOLBAR_VIEW(adw_toolbar_view_new());
    adw_toolbar_view_add_top_bar(view, adw_header_bar_new());
    auto page = ADW_STATUS_PAGE(adw_status_page_new());
    adw_status_page_set_icon_name(page, APP_ID);
    adw_status_page_set_title(page, _("Set Up Anycubic Slicer Next"));
    adw_status_page_set_description(page, _("Slicer Klein uses Anycubic Slicer Next to slice models. Install it in Applications and try "
                                            "again, or choose the app if you already have it."));
    adw_toolbar_view_set_content(view, GTK_WIDGET(page));
    adw_application_window_set_content(ADW_APPLICATION_WINDOW(setup), GTK_WIDGET(view));

    auto actions = GTK_BOX(gtk_box_new(GTK_ORIENTATION_VERTICAL, 12));
    gtk_widget_set_halign(GTK_WIDGET(actions), GTK_ALIGN_CENTER);
    adw_status_page_set_child(page, GTK_WIDGET(actions));
    auto choose = gtk_button_new_with_label(_("Choose Anycubic Slicer Next…"));
    auto retry  = gtk_button_new_with_label(_("Try Again"));
    gtk_widget_add_css_class(choose, "suggested-action");
    gtk_box_append(actions, choose);
    gtk_box_append(actions, retry);
    gtk_box_append(actions,
                   gtk_link_button_new_with_label("https://www.anycubic.com/slicerNextDownload", _("Download Anycubic Slicer Next")));

    auto resume = [this, page](const App::fs::path& selection) {
        if (selection.empty() ? !App::Anycubic::ready() : !App::Anycubic::remember(selection)) {
            adw_status_page_set_description(
                page,
                _("Could not find a working copy of Anycubic Slicer Next with printer profiles. Choose the app or install it again."));
            return;
        }
        // Keep Finder's open requests alive while the setup window closes.
        auto                requests = std::move(pending);
        std::vector<GFile*> files;
        for (auto& file : requests)
            files.push_back(file.get());
        gtk_window_destroy(setup);
        open(files.data(), files.size());
    };
    auto overridden = [](const char* key) {
        auto value = g_getenv(key);
        return value && *value;
    };
    if (overridden("ANYCUBIC_ENGINE") || overridden("ANYCUBIC_PROFILES")) {
        gtk_widget_set_visible(choose, false);
        adw_status_page_set_description(page, _("Check the paths in ANYCUBIC_ENGINE and ANYCUBIC_PROFILES, then try again."));
    }
    clicked(retry, [resume] { resume({}); });
    clicked(choose, [this, resume] {
        mac_panel(
            setup, _("Choose Anycubic Slicer Next"), "/Applications", chooser.get(),
            [resume, cancel = chooser](auto path) {
                if (!path.empty() && !g_cancellable_is_cancelled(cancel.get()))
                    resume(path);
            },
            true);
    });
    gtk_window_present(setup);
}
} // namespace SlicerKlein::Gnome
