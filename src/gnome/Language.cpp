// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Window.hpp"
#include "config.h"
#include <clocale>
#include <fstream>
#include <glib/gi18n.h>

namespace SlicerKlein::Gnome {
std::string preferred_language()
{
    std::string code;
    std::ifstream(config_directory() / "language") >> code;
    return code == "de" || code == "en" ? code : "";
}

void setup_language()
{
    gtk_disable_setlocale();
    auto choice = preferred_language();
    if (!choice.empty())
        g_setenv("LANGUAGE", choice.c_str(), true);
    std::setlocale(LC_ALL, "");
    std::setlocale(LC_NUMERIC, "C");
    // GNU gettext ignores LANGUAGE for the C and C.UTF-8 message locales.
    std::string messages = std::setlocale(LC_MESSAGES, nullptr);
    if (choice == "de" && (messages == "C" || messages.rfind("C.", 0) == 0)) {
        if (!std::setlocale(LC_MESSAGES, "de_DE.UTF-8"))
            std::setlocale(LC_MESSAGES, "en_US.UTF-8");
    }
    // Resolve the installed prefix at launch, including staged installs and the build tree.
    std::error_code ec;
    auto            bin    = App::fs::read_symlink("/proc/self/exe", ec).parent_path();
    App::fs::path   locale = LOCALEDIR;
    auto            path   = bin.parent_path() / "share/locale";
    if (App::fs::exists(path / "de/LC_MESSAGES/" GETTEXT_PACKAGE ".mo", ec))
        locale = path;
    bindtextdomain(GETTEXT_PACKAGE, locale.c_str());
    bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
    textdomain(GETTEXT_PACKAGE);
}
} // namespace SlicerKlein::Gnome
