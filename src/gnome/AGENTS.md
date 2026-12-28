# Desktop app

Each project window is one `Window`. Its methods are spread over several files
by topic: `Editor.cpp`, `Settings.cpp`, `Preview.cpp`, `Printers.cpp` and so
on. The fixed layout is in `Window.ui`, dialogs are built in C++. The UI tests
link the same objects as the app.

To find the code behind a label, search for its text in `Window.ui` and the
`.cpp` files here. A control with the action name `win.slice` is registered by
`action("slice", …)`. Buttons without an action are connected by their ID.

## Who owns which state

| State | Owner |
| --- | --- |
| Project, undo steps, unsaved changes | `Window::history` |
| Finished slices by plate | `Window::results`. `Window::result` is the one for the active plate. |
| Running work | `Window::busy` and `Window::cancel`, one job per window |
| Printer connection and readings | `PrinterCoordinator` in `Window::printers`, with a single `PrinterMonitor` |
| Connected agent and its permissions | `Window::Sharing::Client` in `Sharing.cpp` |

`Window::refresh` derives titles, visibility and enabled actions from this
state. Change the state and call `refresh`. A flag kept in a widget is
overwritten by the next call.

Changes made in the window go through `Window::edit`, which validates them and
adds one undo step. New and Open replace the project with `History::open`.
Selecting a model or plate changes `history.project` directly and adds no undo
step. Camera, filters and measurements belong to `Viewport`, not the project.

## Threads and lifetimes

- `Window::job` runs its function on a worker thread and the `Action` it
  returns on the main thread. Capture copies for the first part. It must not
  touch GTK or the window. The window stays alive until the job ends, so the
  second part can use `this`.
- Anything else that finishes later can outlive its window or dialog: file
  dialogs, printer callbacks, design previews, MCP requests. Capture a
  `weak_ptr` (`Window::lifetime` for the window) and check it first.
- Work that takes noticeable time belongs in a job, including exact geometry
  checks. Test cancelling it and closing the window while it runs.
- Exceptions in an `action` appear in an error dialog. In `clicked`, `changed`,
  `fired` and `on_response` they only reach the log, so catch expected errors
  there and show them.

## Dialogs, menus and shortcuts

- Use libadwaita rows through `Form` in `Forms.hpp`, and stock Adwaita spacing.
  Custom CSS that looks right in one theme breaks in others.
- Give each command one place in the menus. Buttons and shortcuts trigger the
  same action.
- GTK runs application shortcuts before the focused text field sees the key. If
  a new shortcut also edits text, such as Delete or Ctrl+A, add it to the
  `editing` set in `Window::action` and give its menu entry an `accel`
  attribute.
- Preference group titles and status pages parse markup. `Form::group` escapes
  its text, and `Form` turns markup off in its rows. Escape names and error
  messages yourself when you fill a group or status page without `Form`.
- When the area beside the sidebar is 680 sp wide or less, the toolbars wrap and
  some controls move. Check a wide and a narrow window, keyboard focus and
  undo.

## 3D view

- Models, toolpaths, the plate, picking and the labels in `Guides.cpp` share one
  camera matrix. If you calculate a position another way, labels and clicks
  drift away from the model.
- The label overlay must not receive clicks. `can-target` is off in `Window.ui`.
- Zoom changes the field of view and leaves the camera distance alone, so the
  plate keeps its proportions.
- Colors in design previews exist only on the display copy. Don't write them to
  the project.
- Plate artwork comes from the installed profile of the selected printer. A
  missing file must not stop anyone from working.

## Printer views

Read [the LAN rules](../application/lan/AGENTS.md) first.

- The selector in the header is the only place to choose a physical printer.
  Header, toolbar, spool list and camera window share its connection.
- Slice Plate, Preview and export work without a printer. Only `win.print`
  depends on a profile with LAN support.
- A review expires if the printer leaves idle, its spools change or the
  connection drops, and it stays expired if the printer recovers.
- Show the state the printer confirmed, for example for the light. Updating a
  widget from a report must not send a command.
- Register a printer dialog with `own_printer_dialog` and close it with
  `leave_printer_dialog` when another step takes over. Its `closed` signal
  arrives late and would otherwise cut off the next view's updates or release
  the connection.
- MCP clients can request printer dialogs and read the filtered status in
  `PrinterTools.cpp`. Addresses, job names, camera and light stay out of it.

## Debugging

```sh
cmake --preset debug
cmake --build --preset debug --parallel 3
G_MESSAGES_DEBUG=slicer-klein build-debug/bin/slicer-klein
```

The messages show engine runs and printer connection changes. Each printer
watch has a number, which tells you whether a stale reading comes from an old
connection. `G_DEBUG=fatal-criticals` stops at the first GTK critical.

| Problem | Set a breakpoint in |
| --- | --- |
| An edit is rejected or can't be undone | `App::prepare_edit`, `App::commit_edit` |
| A slice disappears | `Project::same_slice`, `SlicePlan::publish` |
| Slicing hangs or fails | `App::slice` and `run` in `Slicing.cpp` |
| A job never ends | the completion lambda in `Window::job` |
| Clicks hit the wrong model | `Viewport::pointer_ray`, `App::intersect_plate` |
| A printer reading is old | `PrinterMonitor::receive`, `PrinterCoordinator::check` |
| An MCP request fails | `Client::dispatch`, `Automation::Session::run` |
