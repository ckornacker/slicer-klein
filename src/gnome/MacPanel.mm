// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#import <AppKit/AppKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include "Window.hpp"
#include <gdk/macos/gdkmacos.h>

namespace SlicerKlein::Gnome {
#ifdef KLEIN_TEST_PANEL
NSURL* selection(NSOpenPanel* panel);
#else
static NSURL* selection(NSOpenPanel* panel) { return panel.URL; }
#endif

// GTK closes a cancelled native panel without ending the sheet. Use AppKit's
// cancel action so a new connection can open a sheet on the same window.
void mac_panel(GtkWindow*                         parent,
               const char*                        title,
               const App::fs::path&               initial,
               GCancellable*                      cancel,
               std::function<void(App::fs::path)> done,
               bool                               application)
{
    auto         surface       = gtk_native_get_surface(GTK_NATIVE(parent));
    NSWindow*    window        = (__bridge NSWindow*) gdk_macos_surface_get_native_window(GDK_MACOS_SURFACE(surface));
    NSOpenPanel* panel         = NSOpenPanel.openPanel;
    panel.message              = [NSString stringWithUTF8String:title];
    panel.canChooseFiles       = application;
    panel.canChooseDirectories = !application;
    panel.canCreateDirectories = !application;
    if (application)
        panel.allowedContentTypes = @[UTTypeApplicationBundle];
    if (initial.is_absolute())
        panel.directoryURL = [NSURL fileURLWithPath:[NSString stringWithUTF8String:initial.c_str()] isDirectory:YES];

    gulong handler = 0;
    if (cancel) {
        g_object_ref(cancel);
        handler = g_signal_connect(cancel, "cancelled",
                                   G_CALLBACK(+[](GCancellable*, gpointer data) { [(__bridge NSOpenPanel*) data cancel:nil]; }),
                                   (__bridge gpointer) panel);
    }
    [panel beginSheetModalForWindow:window
                  completionHandler:^(NSModalResponse response) {
                      if (cancel) {
                          g_signal_handler_disconnect(cancel, handler);
                          g_object_unref(cancel);
                      }
                      auto path = response == NSModalResponseOK ? selection(panel).fileSystemRepresentation : nullptr;
                      done(path ? path : "");
                  }];
}
} // namespace SlicerKlein::Gnome
