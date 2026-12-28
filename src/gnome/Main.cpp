#include "Session.hpp"

int main(int argc, char** argv)
{
    SlicerKlein::Gnome::setup_language();
    g_set_application_name("Slicer Klein");
    g_autoptr(AdwApplication) app = adw_application_new("io.github.ckornacker.SlicerKlein", G_APPLICATION_HANDLES_OPEN);
    SlicerKlein::Gnome::Session session(GTK_APPLICATION(app));
    int                         status = g_application_run(G_APPLICATION(app), argc, argv);
    return status ? status : session.status;
}
