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

#ifdef __APPLE__
    GtkWindow*                          setup = nullptr;
    std::vector<std::shared_ptr<GFile>> pending;
    std::shared_ptr<GCancellable>       chooser;
    void                                show_setup();
    void                                bind_mac_actions();
#endif
    Window* create();
    void    open(GFile** files, int count);
};
} // namespace SlicerKlein::Gnome
