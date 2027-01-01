// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#import <AppKit/AppKit.h>
#include <gdk/macos/gdkmacos.h>
#include <gtk/gtk.h>

// Ending a sheet programmatically does not change NSOpenPanel.URL. Supply
// only the result in the test driver. The sheet and cancellation are real.
namespace SlicerKlein::Gnome {
static NSURL* application;
NSURL*        selection(NSOpenPanel* panel) { return panel.canChooseDirectories ? panel.directoryURL : application; }
} // namespace SlicerKlein::Gnome

extern "C" {

// GTK updates the fullscreen flag as the animation starts. AppKit ignores a
// second toggle until the transition finishes.
bool mac_toggle_fullscreen(GtkWindow* win, GtkWidget* button, bool enter)
{
    auto      surface = gtk_native_get_surface(GTK_NATIVE(win));
    NSWindow* window  = (__bridge NSWindow*) gdk_macos_surface_get_native_window(GDK_MACOS_SURFACE(surface));
    auto      name    = enter ? NSWindowDidEnterFullScreenNotification : NSWindowDidExitFullScreenNotification;
    auto      center  = NSNotificationCenter.defaultCenter;
    __block bool done = false;
    id observer = [center addObserverForName:name object:window queue:nil usingBlock:^(NSNotification*) { done = true; }];
    if (gtk_widget_activate(button)) {
        auto deadline = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
        while (!done && g_get_monotonic_time() < deadline) {
            g_main_context_iteration(nullptr, false);
            g_usleep(1000);
        }
    }
    [center removeObserver:observer];
    return done;
}

bool mac_menu_item(GdkSurface* surface, const char* menu, const char* label, const char* key, bool activate)
{
    NSMenu* bar = NSApp.mainMenu;
    NSMenu* items = menu ? [bar itemWithTitle:[NSString stringWithUTF8String:menu]].submenu : [bar itemAtIndex:0].submenu;
    [items update];
    NSMenuItem* item = [items itemWithTitle:[NSString stringWithUTF8String:label]];
    if (!menu && !item && !strcmp(label, "Settings…"))
        item = [items itemWithTitle:@"Preferences"];
    if (!item || (key && (!(item.keyEquivalentModifierMask & NSEventModifierFlagCommand) ||
                         ![item.keyEquivalent isEqualToString:[NSString stringWithUTF8String:key]])))
        return false;
    if (!activate)
        return true;

    // A background test has no key window for AppKit to resolve Edit commands.
    // Supply the project window's responder and let AppKit validate the item.
    bool needsTarget = !NSApp.keyWindow && !item.target;
    if (needsTarget) {
        NSWindow* window = (__bridge NSWindow*) gdk_macos_surface_get_native_window(GDK_MACOS_SURFACE(surface));
        item.target = window.firstResponder;
        [items update];
    }
    bool enabled = item.enabled;
    if (enabled)
        [items performActionForItemAtIndex:[items indexOfItem:item]];
    if (needsTarget)
        item.target = nil;
    return enabled;
}

// AppKit sheets are outside GTK's window list.
static NSOpenPanel* picker(void)
{
    for (NSWindow* window in NSApp.windows)
        if (window.visible && [window isKindOfClass:NSOpenPanel.class])
            return (NSOpenPanel*) window;
    return nil;
}

bool mac_folder_picker(void)
{
    NSOpenPanel* panel = picker();
    return panel.canChooseDirectories && !panel.canChooseFiles;
}

bool mac_app_picker(void)
{
    NSOpenPanel* panel = picker();
    return panel.canChooseFiles && !panel.canChooseDirectories;
}

bool mac_in_folder(const char* path)
{
    return [picker().directoryURL.path.stringByResolvingSymlinksInPath
        isEqualToString:[NSString stringWithUTF8String:path].stringByResolvingSymlinksInPath];
}

void mac_set_folder(const char* path)
{ picker().directoryURL = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path] isDirectory:YES]; }

void mac_select_application(const char* path)
{ SlicerKlein::Gnome::application = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path]]; }

void mac_finish_picker(bool accept)
{
    NSOpenPanel* panel = picker();
    if (accept)
        [panel.sheetParent endSheet:panel returnCode:NSModalResponseOK];
    else
        [panel cancel:nil];
}
}
