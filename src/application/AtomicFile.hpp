// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <filesystem>

namespace SlicerKlein::App {
// Write to path(), beside the destination, then replace the destination in one
// step. Leaving the scope without commit() discards the new data and keeps the
// previous file. An existing file keeps its permissions. New ones follow the umask.
class AtomicFile
{
public:
    explicit AtomicFile(std::filesystem::path destination);
    ~AtomicFile();
    AtomicFile(const AtomicFile&)            = delete;
    AtomicFile& operator=(const AtomicFile&) = delete;

    const std::filesystem::path& path() const { return temporary; }
    int                          descriptor() const { return fd; }
    void                         commit();

private:
    std::filesystem::path destination, temporary;
    int                   fd        = -1;
    bool                  committed = false;
};
} // namespace SlicerKlein::App
