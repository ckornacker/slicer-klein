// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Process.hpp"
#include <string>
#ifdef __APPLE__
#include "MacBundle.hpp"
#include <mach-o/dyld.h>
#endif

namespace SlicerKlein::App {
namespace {
// Set by the start script in data/appimage.
constexpr char programs[] = "SLICER_KLEIN_PROGRAMS";
} // namespace

std::filesystem::path program_directory()
{
    if (auto folder = g_getenv(programs); folder && g_path_is_absolute(folder))
        return folder;
    std::error_code ec;
#ifdef __APPLE__
    uint32_t length = 0;
    _NSGetExecutablePath(nullptr, &length);
    std::string name(length, '\0');
    if (_NSGetExecutablePath(name.data(), &length) != 0)
        return {};
    return std::filesystem::canonical(name.c_str(), ec).parent_path();
#else
    return std::filesystem::read_symlink("/proc/self/exe", ec).parent_path();
#endif
}

char** system_environment()
{
#ifdef __APPLE__
    auto env = MacBundle::child_environment();
#else
    auto env = g_get_environ();
#endif
    auto bundle = g_getenv("APPDIR");
    if (!g_getenv(programs) || !bundle || !*bundle)
        return env;
    // Search paths such as XDG_DATA_DIRS keep the entries of the system.
    const auto prefix   = std::string(bundle) + "/";
    g_auto(GStrv) names = g_listenv();
    for (auto name = names; *name; ++name) {
        g_auto(GStrv) entries = g_strsplit(g_getenv(*name), ":", -1);
        std::string kept;
        bool        changed = false;
        for (auto entry = entries; *entry; ++entry) {
            if (*entry == std::string(bundle) || g_str_has_prefix(*entry, prefix.c_str()))
                changed = true;
            else
                kept += (kept.empty() ? "" : ":") + std::string(*entry);
        }
        if (changed && kept.empty())
            env = g_environ_unsetenv(env, *name);
        else if (changed)
            env = g_environ_setenv(env, *name, kept.c_str(), true);
    }
    for (auto name :
         {programs, "APPDIR", "APPIMAGE", "ARGV0", "OWD", "GST_PLUGIN_SYSTEM_PATH_1_0", "GST_PLUGIN_SCANNER_1_0", "GST_REGISTRY_1_0"})
        env = g_environ_unsetenv(env, name);
    return env;
}

GSubprocessLauncher* system_launcher(GSubprocessFlags flags)
{
    auto launcher     = g_subprocess_launcher_new(flags);
    g_auto(GStrv) env = system_environment();
    g_subprocess_launcher_set_environ(launcher, env);
    return launcher;
}
} // namespace SlicerKlein::App
