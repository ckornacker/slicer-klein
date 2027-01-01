// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Anycubic.hpp"
#include "Profiles.hpp"
#include <fstream>
#include <glib.h>
#include <CoreFoundation/CoreFoundation.h>
#include <limits.h>
#include <mutex>

namespace SlicerKlein::App::Anycubic {
namespace {
namespace fs = std::filesystem;

// Read CFBundleExecutable, including binary Info.plist files. Do not launch
// through Finder. The CLI must inherit the job directory and arguments.
fs::path executable(const fs::path& app, bool check_identity = false)
{
    auto  url    = CFURLCreateFromFileSystemRepresentation(nullptr, reinterpret_cast<const UInt8*>(app.c_str()), app.native().size(), true);
    auto  bundle = url ? CFBundleCreate(nullptr, url) : nullptr;
    auto  identifier = bundle ? CFBundleGetIdentifier(bundle) : nullptr;
    bool  valid      = !check_identity || (identifier && CFEqual(identifier, CFSTR("com.anycubic.anycubicslicer")));
    auto  binary     = bundle && valid ? CFBundleCopyExecutableURL(bundle) : nullptr;
    UInt8 buffer[PATH_MAX];
    bool  found = binary && CFURLGetFileSystemRepresentation(binary, true, buffer, sizeof buffer);
    if (binary)
        CFRelease(binary);
    if (bundle)
        CFRelease(bundle);
    if (url)
        CFRelease(url);
    if (found)
        return reinterpret_cast<const char*>(buffer);
    return check_identity ? fs::path{} : app / "Contents/MacOS/AnycubicSlicerNext";
}

fs::path preference() { return fs::path(g_get_user_config_dir()) / "slicer-klein/anycubic-app"; }

bool usable(const fs::path& binary, const fs::path& directory)
{
    std::error_code ec;
    if (!fs::is_regular_file(binary, ec) || !g_file_test(binary.c_str(), G_FILE_TEST_IS_EXECUTABLE))
        return false;
    try {
        Profiles(directory).defaults();
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

fs::path profiles_for(const fs::path& binary)
{
    if (auto path = std::getenv("ANYCUBIC_PROFILES"); path && *path)
        return fs::absolute(path);
    return binary.empty() ? fs::path{} : binary.parent_path().parent_path() / "Resources/profiles/Anycubic";
}

// Loading the profiles takes a moment, so keep the saved app that passed.
std::mutex verified_lock;
fs::path   verified;

bool works(const fs::path& binary)
{
    std::lock_guard lock(verified_lock);
    if (!binary.empty() && binary == verified)
        return true;
    if (!usable(binary, profiles_for(binary)))
        return false;
    verified = binary;
    return true;
}
} // namespace

std::filesystem::path engine()
{
    fs::path app;
    if (auto path = std::getenv("ANYCUBIC_ENGINE"); path && *path) {
        app = fs::absolute(path).lexically_normal();
        if (app.filename().empty())
            app = app.parent_path();
        if (app.extension() != ".app")
            return app;
    } else {
        std::string     saved;
        std::error_code ec;
        const fs::path  folder = applications;
        app                    = folder / "AnycubicSlicerNext.app";
        if (!fs::exists(app, ec) && fs::exists(folder / "Anycubic Slicer Next.app", ec))
            app = folder / "Anycubic Slicer Next.app";
        if (std::getline(std::ifstream(preference()), saved) && fs::path(saved).is_absolute() && fs::is_directory(saved, ec)) {
            auto binary = executable(saved, true);
            // A damaged copy must not hide one that was installed again.
            if (works(binary) || !works(executable(app)))
                return binary;
        }
    }
    return executable(app);
}

std::filesystem::path profiles() { return profiles_for(engine()); }

bool ready()
{
    {
        std::lock_guard lock(verified_lock);
        verified.clear();
    }
    auto binary = engine();
    return usable(binary, profiles_for(binary));
}

bool remember(const fs::path& app)
{
    if (!app.is_absolute() || app.extension() != ".app" || app.native().find('\n') != std::string::npos)
        return false;
    auto binary = executable(app, true);
    if (binary.parent_path() != app / "Contents/MacOS" || !usable(binary, app / "Contents/Resources/profiles/Anycubic"))
        return false;
    auto file = preference();
    return g_mkdir_with_parents(file.parent_path().c_str(), 0700) == 0 &&
           g_file_set_contents_full(file.c_str(), app.c_str(), -1, G_FILE_SET_CONTENTS_CONSISTENT, 0600, nullptr);
}
} // namespace SlicerKlein::App::Anycubic
