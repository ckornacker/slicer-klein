// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Session.hpp"
#include "config.h"

int main(int argc, char** argv)
{
    SlicerKlein::Gnome::setup_language();
    g_set_application_name("Slicer Klein");
    g_autoptr(AdwApplication) app = adw_application_new(APP_ID, G_APPLICATION_HANDLES_OPEN);
    SlicerKlein::Gnome::Session session(GTK_APPLICATION(app));
    int                         status = g_application_run(G_APPLICATION(app), argc, argv);
    return status ? status : session.status;
}
