// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <filesystem>
#include <gio/gio.h>

namespace SlicerKlein::App {
// The folder with Slicer Klein's own programs. Data files are found relative to it.
// In an AppImage the running file is the bundled loader, so its start script names the folder.
std::filesystem::path program_directory();

// Start a program that belongs to the system, such as the slicing engine. In an AppImage
// this removes the settings that point to the bundled libraries and data.
GSubprocessLauncher* system_launcher(GSubprocessFlags flags);
} // namespace SlicerKlein::App
