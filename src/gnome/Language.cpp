// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Window.hpp"
#include "config.h"
#include "application/Process.hpp"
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
#ifdef KLEIN_HOMEBREW_SHARE
    // Finder launches without a shell environment. GTK needs the installed
    // icon themes and GSettings schemas before it initializes.
    g_setenv("XDG_DATA_DIRS", KLEIN_HOMEBREW_SHARE ":/usr/local/share:/usr/share", false);
#endif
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
    App::fs::path   locale = LOCALEDIR;
    auto bin = App::program_directory();
    if (!bin.empty()) {
        auto path = bin.parent_path() / (bin.filename() == "MacOS" ? "Resources/locale" : "share/locale");
        if (App::fs::exists(path / "de/LC_MESSAGES/" GETTEXT_PACKAGE ".mo", ec))
            locale = path;
    }
    bindtextdomain(GETTEXT_PACKAGE, locale.c_str());
    bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
    textdomain(GETTEXT_PACKAGE);
}
} // namespace SlicerKlein::Gnome
