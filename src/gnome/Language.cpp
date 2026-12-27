#include "Window.hpp"
#include <clocale>
#include <fstream>
#include <glib/gi18n.h>

namespace Slic3r::Gnome {
std::string preferred_language()
{
    std::string code;
    std::ifstream(App::fs::path(g_get_user_config_dir()) / "anycubic-gnome" / "language") >> code;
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
    App::fs::path   locale = GNOME_LOCALEDIR;
    for (auto prefix : {bin.parent_path(), bin.parent_path().parent_path()}) {
        auto path = prefix / "share/locale";
        if (App::fs::exists(path / "de/LC_MESSAGES/anycubic-gnome.mo", ec)) {
            locale = path;
            break;
        }
    }
    bindtextdomain("anycubic-gnome", locale.c_str());
    bind_textdomain_codeset("anycubic-gnome", "UTF-8");
    textdomain("anycubic-gnome");
}
} // namespace Slic3r::Gnome
