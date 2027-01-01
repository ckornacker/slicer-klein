// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#import <AppKit/AppKit.h>
// Ending a sheet programmatically does not change NSOpenPanel.URL. Supply
// only the result in the test driver. The sheet and cancellation are real.
namespace SlicerKlein::Gnome {
static NSURL* application;
NSURL*        selection(NSOpenPanel* panel) { return panel.canChooseDirectories ? panel.directoryURL : application; }
} // namespace SlicerKlein::Gnome

extern "C" {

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
