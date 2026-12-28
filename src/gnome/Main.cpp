#include "Window.hpp"
#include <clocale>
#include <glib/gi18n.h>

namespace {
using SlicerKlein::Gnome::Window;

struct Session
{
    std::unique_ptr<Window> window;
    int                     status = 0;
};
void activate(GtkApplication* app, Session* session)
{
    try {
        if (!session->window)
            session->window = std::make_unique<Window>(app);
        session->window->present();
    } catch (const std::exception& e) {
        g_printerr("%s\n", e.what());
        session->status = 1;
        auto win        = adw_application_window_new(app);
        auto page       = adw_status_page_new();
        adw_status_page_set_icon_name(ADW_STATUS_PAGE(page), "dialog-warning-symbolic");
        adw_status_page_set_title(ADW_STATUS_PAGE(page), _("Could Not Load Printer Profiles"));
        adw_status_page_set_description(ADW_STATUS_PAGE(page),
                                        (std::string(_("Check the installed profiles and saved print setup.")) + "\n" + e.what()).c_str());
        adw_application_window_set_content(ADW_APPLICATION_WINDOW(win), page);
        gtk_window_present(GTK_WINDOW(win));
    }
}
} // namespace

int main(int argc, char** argv)
{
    SlicerKlein::Gnome::setup_language();
    g_set_application_name("Slicer Klein");
    g_autoptr(AdwApplication) app = adw_application_new("io.github.ckornacker.SlicerKlein",
                                                        GApplicationFlags(G_APPLICATION_HANDLES_OPEN | G_APPLICATION_NON_UNIQUE));
    Session session;
    g_signal_connect(app, "activate", G_CALLBACK(activate), &session);
    g_signal_connect(app, "open", G_CALLBACK(+[](GtkApplication* app, GFile** files, int count, const char*, Session* session) {
                         activate(app, session);
                         if (!session->window)
                             return;
                         std::vector<SlicerKlein::App::fs::path> paths;
                         for (int i = 0; i < count; ++i) {
                             g_autofree char* path = g_file_get_path(files[i]);
                             if (path)
                                 paths.emplace_back(path);
                         }
                         session->window->open(paths);
                     }),
                     &session);
    int status = g_application_run(G_APPLICATION(app), argc, argv);
    return status ? status : session.status;
}
