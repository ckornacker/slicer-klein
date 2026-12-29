// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Anycubic.hpp"
#include <CoreFoundation/CoreFoundation.h>
#include <limits.h>

namespace SlicerKlein::App::Anycubic {
namespace {
namespace fs = std::filesystem;

// Read CFBundleExecutable, including binary Info.plist files. Do not launch
// through Finder. The CLI must inherit the job directory and arguments.
fs::path executable(const fs::path& app)
{
    auto  url    = CFURLCreateFromFileSystemRepresentation(nullptr, reinterpret_cast<const UInt8*>(app.c_str()), app.native().size(), true);
    auto  bundle = url ? CFBundleCreate(nullptr, url) : nullptr;
    auto  binary = bundle ? CFBundleCopyExecutableURL(bundle) : nullptr;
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
    return app / "Contents/MacOS/AnycubicSlicerNext";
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
        app = "/Applications/AnycubicSlicerNext.app";
        std::error_code ec;
        if (!fs::exists(app, ec) && fs::exists("/Applications/Anycubic Slicer Next.app", ec))
            app = "/Applications/Anycubic Slicer Next.app";
    }
    return executable(app);
}

std::filesystem::path profiles()
{
    if (auto path = std::getenv("ANYCUBIC_PROFILES"); path && *path)
        return fs::absolute(path);
    return engine().parent_path().parent_path() / "Resources/profiles/Anycubic";
}
} // namespace SlicerKlein::App::Anycubic
