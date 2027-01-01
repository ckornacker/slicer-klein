// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdlib>
#include <filesystem>

namespace SlicerKlein::App::Anycubic {
// Resolve overrides before the slicer switches to a private job directory.
#ifdef __APPLE__
inline const char*    applications = "/Applications"; // Tests search a private folder instead.
std::filesystem::path engine();
std::filesystem::path profiles();
bool                  ready();
bool                  remember(const std::filesystem::path& app);
#else
inline constexpr char        DEFAULT_ENGINE[] = "/usr/bin/AnycubicSlicerNext";
inline std::filesystem::path location(const char* variable, const char* fallback)
{
    const char* path = std::getenv(variable);
    return std::filesystem::absolute(path && *path ? path : fallback);
}
inline std::filesystem::path engine() { return location("ANYCUBIC_ENGINE", DEFAULT_ENGINE); }
inline std::filesystem::path profiles()
{
    return location("ANYCUBIC_PROFILES", "/usr/share/AnycubicSlicerNext/resources/profiles/Anycubic");
}
#endif
} // namespace SlicerKlein::App::Anycubic
