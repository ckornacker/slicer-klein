// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "AtomicFile.hpp"
#include <fcntl.h>
#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

namespace SlicerKlein::App {
AtomicFile::AtomicFile(std::filesystem::path target) : destination(std::move(target))
{
    auto name = destination.string() + ".XXXXXX";
    fd        = g_mkstemp_full(name.data(), O_RDWR | O_CLOEXEC, 0644);
    if (fd < 0)
        throw std::runtime_error(_("Cannot create a file here. Check the folder and its permissions."));
    temporary = name;
    struct stat previous{};
    if (stat(destination.c_str(), &previous) == 0 && S_ISREG(previous.st_mode))
        (void) !fchmod(fd, previous.st_mode & 0777);
}

AtomicFile::~AtomicFile()
{
    close(fd);
    if (!committed)
        g_unlink(temporary.c_str());
}

void AtomicFile::commit()
{
    // A writer may have used its own descriptor. This also flushes its data.
    if (fsync(fd) != 0 || g_rename(temporary.c_str(), destination.c_str()) != 0)
        throw std::runtime_error(_("Could not finish writing the file. The previous version is unchanged."));
    committed = true;
}
} // namespace SlicerKlein::App
