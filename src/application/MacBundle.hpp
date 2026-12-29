// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <filesystem>

namespace SlicerKlein::App::MacBundle {
// Called at startup, before GTK or any worker threads.
std::filesystem::path setup();
// The engine and user programs have their own libraries and data.
char** child_environment();
} // namespace SlicerKlein::App::MacBundle
