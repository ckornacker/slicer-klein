// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Window.hpp"

namespace SlicerKlein::Gnome {
class Session
{
public:
    explicit Session(GtkApplication* application);
    ~Session();
    Window* current() const;
    int     status = 0;

private:
    GtkApplication*                               app;
    std::map<GtkWindow*, std::unique_ptr<Window>> windows;
    guint                                         cleanup = 0;

    Window* create();
    void    open(GFile** files, int count);
};
} // namespace SlicerKlein::Gnome
