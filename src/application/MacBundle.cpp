// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "MacBundle.hpp"
#include "Process.hpp"
#include <glib.h>
#include <map>
#include <optional>

namespace SlicerKlein::App::MacBundle {
namespace fs = std::filesystem;
namespace {
std::map<std::string, std::optional<std::string>> original;

void data_path(const char* key, const fs::path& path)
{
    auto& saved = original[key];
    if (auto value = g_getenv(key))
        saved = value;
    g_setenv(key, path.c_str(), true);
}
} // namespace

fs::path setup()
{
    std::error_code ec;
    auto            bin = program_directory();
    if (bin.empty())
        return {};
    auto contents = bin.parent_path();
    if (bin.filename() != "MacOS")
        return contents / "share"; // Tests and the unbundled server.
    auto data = contents / "Resources";
    if (fs::exists(data / "glib-2.0/schemas/gschemas.compiled", ec)) {
        data_path("XDG_DATA_DIRS", data);
        data_path("GSETTINGS_SCHEMA_DIR", data / "glib-2.0/schemas");
        data_path("GIO_MODULE_DIR", contents / "PlugIns");
        data_path("GDK_PIXBUF_MODULE_FILE", data / "loaders.cache");
        data_path("FONTCONFIG_FILE", data / "fonts.conf");
    }
    return data;
}

char** child_environment()
{
    auto env = g_get_environ();
    for (auto& [key, value] : original)
        env = value ? g_environ_setenv(env, key.c_str(), value->c_str(), true) : g_environ_unsetenv(env, key.c_str());
    return env;
}
} // namespace SlicerKlein::App::MacBundle
