# Slicer Klein architecture and testing

This guide covers `src/application`, `src/gnome` and `tests`. Read
[building](../docs/building.md), the [user guide](../docs/user-guide.md), the [workflow inventory](../GNOME-FEATURE-GAPS.md)
and [installed engine evidence](installed-anycubic.md) before assuming that
a feature, printer or profile from the public tree exists in a package.
The [MCP guide](mcp.md) covers `src/mcp`.

## Who owns what

Start here when you need to change state. Every GTK object, action and
callback below lives on the main context that created the window.

| State | Owner | Notes |
| --- | --- | --- |
| Project windows | `Session::windows` in [Session.cpp](../src/gnome/Session.cpp) | Deletes a `Window` from an idle callback after GTK removes it. |
| Widgets | `Window::builder`, or the dialog that contains them | `Window::get` returns borrowed pointers. A `Form` only builds a dialog. Adwaita owns it once it is presented. |
| Project, undo, saved revision | `Window::history`, or `Workspace::history` for a private MCP project | `History::generation` changes with every commit, undo, redo and open. `document_id` changes only on open. |
| Slices | `Window::results`, keyed by plate index | `Window::result` is the slice of the active plate. Meshes and results are immutable and shared. |
| Work in flight | `Window::busy` and `Window::cancel` | One foreground job per window. `closing` postpones a close until it ends. |
| Agent slicing | `Automation::Session::job` | Runs beside the window. `SlicePlan::publish` rejects it if the document moved on. |
| Selected printer and watch | `PrinterCoordinator` in `Window::printers` | Owns the service and the single `PrinterMonitor`. `last_printer` remembers the choice while nothing is connected. |
| Latest reading | `PrinterMonitor::report` | Replaced only by `receive`. `connected()` is false after a loss, even though the last values except the light remain. |
| Transport, sessions, camera | `Service` in [PrinterService.cpp](../src/application/lan/PrinterService.cpp) | Confined to its worker thread. |
| Agent connection and grants | `Window::Sharing::Client` in [Sharing.cpp](../src/gnome/Sharing.cpp) | `PrinterTools` holds the printer grant. Closing the client revokes it. |

Three boundaries matter for lifetime.

- `Window::job` runs its function on a GTask thread and the returned
  `Action` on the main context. Give the thread copies. It must not call
  GTK or change the window. The window cannot be destroyed while `busy`,
  so the raw `this` in a job stays valid.
- Work that can outlive its view holds a weak reference. Examples are
  `DesignDialog::Task`, the callbacks of `PrinterMonitor`, `Client` requests
  and file dialogs, which hold `Window::lifetime`. Check it before use.
- `Service` posts results to the context that created it. Destroying the
  service or calling `unwatch` invalidates anything still queued.

`Window::refresh` derives the title, action states and visibility from
this state. Change the state first, then call it. Never store a decision
in a widget. `fired`, `changed`, `clicked` and `on_response` stop C++
exceptions at the signal boundary. An error that reaches them is logged
as a critical message, so handle expected errors in the callback.

## How a job reaches the printer file

1. [Main.cpp](../src/gnome/Main.cpp) configures gettext and creates an
   AdwApplication. [Session.cpp](../src/gnome/Session.cpp) routes desktop
   opens to the last focused project window and owns independent project
   windows. [Window.cpp](../src/gnome/Window.cpp) binds GActions to
   the compiled [Window.ui](../src/gnome/Window.ui) resource. The application and
   the UI test harness link the same `gnome_ui` objects. The production
   executable lives in `build-gnome/bin`, separate from the test executables
   in `build-gnome/tests`. [Anycubic.hpp](../src/application/Anycubic.hpp)
   resolves the external engine and profile paths for both.
2. [Settings.cpp](../src/gnome/Settings.cpp) and
   [Presets.cpp](../src/gnome/Presets.cpp) use [Profiles](../src/application/Profiles.cpp)
   to resolve preset inheritance and exact printer compatibility. Profile names
   and serialized keys are identifiers. Translate labels separately. Check a
   field's units, scope, range, underlying scalar or array, installed default,
   JSON emitted by prepare and actual output in G-code.
3. [Editor.cpp](../src/gnome/Editor.cpp) edits a copy of the active project.
   [Controller](../src/application/Controller.hpp) handles plate operations,
   layer actions, validation and single-step commits for GTK and MCP.
   [Workspace](../src/application/Workspace.hpp) shares immutable triangle
   meshes between history snapshots. A Part's position is its XY center and
   bottom Z. Rotation is in degrees. Its volumes are consecutive triangle spans
   with roles, materials and overrides. Facet IDs are zero-based, filament
   IDs are one-based and volume slot zero inherits. Any topology change must
   remap marks and spans or explicitly handle the loss.
4. [Import.cpp](../src/application/Import.cpp) accepts mesh, CAD, vector and
   archive inputs. The separate [STEP helper](../src/application/Step.cpp)
   owns the Gmsh session. [Geometry.cpp](../src/application/Geometry.cpp)
   implements manifold operations, adaptive layers, paint and mesh analysis.
   Check dimensions, transforms, open edges, volume, winding and preserved
   settings with small deterministic meshes.
5. Both callers create a `SlicePlan` on the document owner. The worker
   slices one plate or all populated plates from a snapshot. Back on the
   owner, the plan checks the document, revision, plate IDs and inputs
   before publishing the entire batch. Single-plate jobs keep the rest
   of the cache intact.
   [Slicing.cpp](../src/application/Slicing.cpp) runs the matching installed
   Anycubic CLI in a private directory. Simple jobs use transformed STLs.
   Scoped jobs use a generated 3MF with material arrays, assembly metadata,
   painting and layer profiles. Layer actions use the CLI's custom G-code
   JSON. Exclude disabled models. Leave engine arrangement and orientation
   off. Inspect the report, emitted machine, filament IDs, nozzle and G-code
   before accepting a result. Verify the packaged bytes against the preview.
6. [Preview.cpp](../src/gnome/Preview.cpp) owns the plate results, trace,
   estimates, display filters and layer actions. [Viewport.cpp](../src/gnome/Viewport.cpp)
   uses GtkGLArea, OpenGL 3.3 and instanced extrusion paths. Mesh vertices
   remain in local space. Use the same transform as the engine input.
   [Guides.cpp](../src/gnome/Guides.cpp) projects labels, handles and measurements into
   logical GTK coordinates. Its transparent overlay must never intercept
   clicks. [Viewer.cpp](../src/gnome/Viewer.cpp) keeps external jobs separate
   from the project's exportable slice.

### Build plate rendering

[Viewport.cpp](../src/gnome/Viewport.cpp) uses one camera matrix for the
plate, models, extrusion paths, picking rays and guide positions. The
Kobra 4 home view uses 45° yaw and tilt with a 1000 mm eye distance.
Zoom changes the field of view. Keep the eye distance independent of zoom
and window size so the plate retains its proportions. Exact axis commands
temporarily use orthographic projection. Orbit and Fit restore the user's
projection preference. Design dialogs and the G-code viewer copy the main
viewport's projection, scroll direction and orbit button when opened.

[Profiles.cpp](../src/application/Profiles.cpp) matches each nozzle's
`printer_model` to an installed `machine_model` record. Read `bed_model` and
`bed_texture` there. Several models can share files. Never infer an asset
path from a project or a G-code header.
[BuildPlate.cpp](../src/gnome/BuildPlate.cpp) centers the STL origin on the
printable rectangle and maps the SVG or PNG over the full sheet, including
the asymmetric handle. The sheet, grid and premultiplied artwork use the
same triangles in three passes. The grid shader uses printer coordinates
for 10 mm and 50 mm intervals and framebuffer derivatives for antialiasing.
Keep the grid within the printable area. Draw only the grid from below.
Refresh the plate buffer and texture when dimensions or assets change.
Release them and the plate shader on unrealize.
The non-interactive guide overlay projects axis labels from the same
`axis_length` as the GL lines. Skip the plate in model-only previews.

## Design tools

- Keep one menu entry per action in [Window.ui](../src/gnome/Window.ui).
  The empty plate shares the creation section of Design. The starter button
  uses the same `KEY_TAG` dimensions as Add Shape. Keep cutting, combining,
  assembly and measurement in Design. Model Tools handles mesh maintenance,
  orientation and print adjustments. Keep the two assembly commands visible
  when disabled. Independent placement belongs in Models → Transform.
- [Settings.cpp](../src/gnome/Settings.cpp) and viewport drags use
  `Plate::move_selection`. The selection moves rigidly and stops at the bed.
  `Plate::issue` uses bounds on the GTK thread. Run exact stack checks in
  the placement draft and slicing workers. For a vendor 3MF only,
  `print_stacks` groups independent models into printable volumes to preserve
  Z. Keep the native project and undo history independent. Verify with
  `build-gnome/tests/gnome_tests '[placement]'`, including the installed
  engine test for the upper model's height, X position and filament.
- Store measurement hits in the viewport in transformed millimeters. Intersect
  the picking ray with the mesh in double precision. Long, narrow triangles
  on the key tag can otherwise skew an angled measurement. Refresh the guides
  after each pick and use `Window::clear_tools` when switching tools, plates,
  geometry or preview mode. Measurements are read-only, including on locked
  plates. They never belong in the undo stack or slice cache key.
- [Design.cpp](../src/gnome/Design.cpp) binds the Design menu and builds
  adaptive Adwaita dialogs. Read rows on the GTK thread. Each edit increments
  a revision, disables Apply and schedules a preview. A single GTask works
  on copied inputs. Ignore obsolete results and closed dialogs. Confirming
  passes the previewed meshes to `Window::add` or `Window::mesh_job` once.
- [Design.hpp](../src/application/Design.hpp) defines dimensions, placement
  and a right-handed workplane in transformed millimeters. Standard sides use
  the bounding box. A picked triangle supplies a world-space hit and normal.
  The local X and Y axes follow the face. Keep relief depth independent of
  text fit. [Design.cpp](../src/application/Design.cpp) uses the same
  [Manifold conversion](../src/application/Solids.hpp) as booleans and cuts.
  Letter outlines come from Pango and Cairo. Native projects store the final
  mesh, without a feature history.
- The model-only preview reuses the viewport camera and triangle picker.
  Add Shape and Reset View use the plate's 45° home angles, even with a
  model selected. Fit the sphere around the draft's transformed vertices
  once per geometry update. Using the projected width or height would
  change zoom during orbit. Only orient to a workplane when the operation
  uses a face.
  Manifold's original mesh IDs identify new surfaces. Only the display copy
  receives colored volume spans. Never write preview colors to a project or
  send them to the slicer. Keep all geometry changes undoable and preserve
  the existing surface-paint confirmation.

## Rules for edits and debugging

- Check layout against stock Adwaita first. Prefer native row types and
  their title, subtitle and suffix conventions. Skip theme-specific spacing
  fixes unless a standard GTK or libadwaita control resolves the issue.
- Use [Forms.hpp](../src/gnome/Forms.hpp) for native Adwaita dialogs.
  Use AdwComboRow for choices, AdwSpinRow for numbers and entry rows only
  for editable text. Set combo subtitle mode before installing its model.
  Keep advanced edits in a draft. Apply, keyboard shortcuts and pointer
  actions should commit through the same command. Check narrow windows,
  focus, accessible roles, dismissal, lock state and undo.
- Call `Window::edit` for one validated undoable change. View selection,
  camera, display filters and layer position are transient. Revisit
  `Project::same_slice` whenever adding a print input. It deliberately
  compares immutable mesh identity. Ordinary local edits retain other
  plate caches. History traversal and opening a file invalidate all results.
- Run slow work through `Window::job` on snapshots. Only its completion
  action should touch GTK. Respect cancellation, avoid committing partial
  batches and test closing while a job runs. Prepare can have a cached
  result. Test actual Preview visibility before disabling paint or picking.
- For a failed quarter turn, inspect the transform and the Z readout with
  the starter key tag or `tests/data/tablet-stand.obj`.
  Check Preview via a hit test on the visible button, including at 480 px.
- Choose shortcuts with text fields in mind. GTK handles application
  accelerators before the focused widget. `Window::action` registers keys
  that also edit text, such as Delete and Ctrl+A, behind the focused widget.
  Give their menu entries an `accel` attribute.
- Write a file the user chose through [AtomicFile](../src/application/AtomicFile.hpp),
  so that a failure keeps the previous version. Show file names through
  `display_name`. Preference groups and status pages parse markup. `Form::group`
  escapes its text.
- [ProjectFile.cpp](../src/application/ProjectFile.cpp) reads archive entries
  in memory and rejects oversized input. Native v3 stores editable state in
  `Metadata/gnome-slicer.json` and marks on model triangles. Read v1/v2
  defaults and newer fields with round-trip tests. Keep unknown commands,
  executable paths and approvals out of foreign imports. Native command
  text needs fresh approval after reopening. [Files.cpp](../src/gnome/Files.cpp)
  owns recent paths, recovery and geometry exports. Open foreign documents
  as copies to protect their original metadata.
- For 2.0.0.7, omit `--load-filaments` on multicolor projects. It can remap
  every tool to slot one. Avoid trailing spaces in transform matrices and
  keep the CLI's `plater_name` empty. Validate the highest emitted tool
  (slot eight uses T7), flush matrix, tower and selected material arrays.
  Verify actual layer counts across a variable-height band and pause or
  custom command positions. Keep the vendor adapter separate from native saves.

### Find a feature and follow it

A visible label leads to its code in three steps. Search for the label in
[Window.ui](../src/gnome/Window.ui) or `src/gnome`. A control with an
`action-name` such as `win.slice` is registered by `action("slice", …)`.
Buttons without an action are connected by their builder ID.

| To investigate | Break at |
| --- | --- |
| An edit that is rejected or not undoable | `App::prepare_edit`, `App::commit_edit` |
| A slice that disappears | `Project::same_slice`, `SlicePlan::publish` |
| A hung or failed slice | `App::slice`, then `run` in Slicing.cpp |
| A job that never ends | the completion lambda in `Window::job` |
| Wrong picking or placement | `Viewport::pointer_ray`, `App::intersect_plate` |
| A stale printer reading | `PrinterMonitor::receive`, `PrinterCoordinator::check` |
| An agent request | `Client::dispatch`, `Automation::Session::run` |

```sh
cmake --preset debug
cmake --build --preset debug --parallel 3
G_MESSAGES_DEBUG=slicer-klein build-debug/bin/slicer-klein
```

Debug messages report the engine's process, duration and exit status, and
each change of the printer session. They omit addresses, identities, job
names and credentials. Keep it that way. The MCP server sends all GLib
messages to stderr because stdout carries the protocol. Add
`G_DEBUG=fatal-criticals` to stop at the first GLib or GTK critical.

### Example: add an operation for GTK and MCP

Suppose you add *Mirror*, which flips one model and can be undone.

1. Write the geometry in [Geometry.cpp](../src/application/Geometry.cpp) as
   a function from `Part` to `Part`. Keep it free of GTK. Remap `facets` and
   `volumes`, or report the loss. Test dimensions, winding and paint in
   [WorkspaceTests.cpp](../tests/WorkspaceTests.cpp).
2. In [Editor.cpp](../src/gnome/Editor.cpp), register
   `action("mirror", nullptr, …)` and pass the function to `mesh_job`. It
   works on a copy, asks before dropping paint and calls `Window::edit` once.
   Set its availability in `Window::sync_editor`. Add one menu entry in
   Window.ui and the German text in [de.po](../po/de.po).
3. For MCP, add the schema to `commands()` in
   [Catalog.cpp](../src/mcp/Catalog.cpp) and a branch in `Draft::apply` in
   [Commands.cpp](../src/mcp/Commands.cpp). Keep the part's ID. Drafts end in
   the same `prepare_edit` and `commit_edit` as GTK.
4. List the action in `typed` in [McpWindow.hpp](../tests/McpWindow.hpp).
   `gnome-mcp` fails for an unlisted action. Exercise the operation in
   [McpTests.py](../tests/McpTests.py).

One use moves `generation` up by one, adds one undo step and drops only the
results of plates for which `same_slice` is false. If the operation adds
stored state, extend `same_slice`, `Profiles::validate` and both halves of
[ProjectFile.cpp](../src/application/ProjectFile.cpp) with a round-trip test.
Anything `validate` accepts must be readable again. `Part::check_transform`
is the shared example.

```sh
build-gnome/tests/gnome_tests '~[installed]~[lan]'
bash scripts/test-gnome-wayland.sh build-gnome '^(gnome-design|gnome-mcp|mcp-project)$'
```

### Example: a stale reading after switching printers

1. Start with `G_MESSAGES_DEBUG=slicer-klein` and switch once. Expect
   *Printer watch 1 ended*, *Printer check started*, *finished* and
   *Printer watch 2 started*. Every watch has its own number.
2. `Window::select_printer` stores `last_printer`, and `monitor_printer`
   creates the monitor for that device. `PrinterCoordinator::check` destroys
   the previous one first. Break in both and compare `device.fingerprint`
   with `printers.monitor->current().device`.
3. If status lines carry the new number but the toolbar shows old values,
   the fault is in `Window::sync_monitor`. If the number is old, a callback
   kept a strong reference. Service callbacks must capture `weak_from_this`.
4. If no status line arrives, inspect `connection_lost()`. After a loss
   `receive` ignores late reports. The toolbar shows *Connection Lost* and
   the user must reconnect, which starts a new check.
5. Reproduce it in `exercise_printers` with `MockPrinter::nearby`, `publish`
   and `disconnect`. `gnome-printers` covers switching, `gnome-monitor-ui`
   covers loss and reconnect, and `gnome-lan-print` covers the transport.

## Local network printing

- [Printers.cpp](../src/gnome/Printers.cpp) owns discovery, review, status
  and history. Only Preview with a current LAN-capable profile enables `win.print`.
  Preserve the readiness switch, one explicit Start Print and Cancel as the
  default for controls. A saved address never authorizes a command.
- [PrinterCoordinator.cpp](../src/gnome/PrinterCoordinator.cpp) owns the
  window's service and shared monitor. [MCP](mcp.md#supervised-printing)
  may own a search or background watch until a local view takes over.
  Revoke only the caller's work. Keep printer approval in the native UI.
  [Unattended printing](mcp.md#allow-one-unattended-print) requires a
  separate advance grant for one start on a locally selected device.
  Every transfer attempt in the window consumes it, including a manual
  start or an uncertain result. Keep camera and light state out of
  automation responses.
- [PrinterService.hpp](../src/application/lan/PrinterService.hpp) is the
  GTK-independent C++ boundary. The window creates the service on first use.
  Inject a test service through the window constructor. Keep transport JSON,
  raw messages, authentication and socket handling out of the UI.
- [PrinterService.cpp](../src/application/lan/PrinterService.cpp) owns a
  worker thread with a private GLib main context. Discovery and address
  checks are explicit and cancellable. Probe candidates concurrently, release
  unselected sessions and keep the chosen connection through review, transfer,
  controls and monitoring. The MQTT thread only queues bounded reports.
  A disconnect invalidates the session. Reconnect initiates a new check.
- The header selector beside Slice Plate or Print is the only physical
  printer chooser. Recheck a cached row's address and fingerprint before
  switching. Keep the last selected private IP separate from the address
  list. Never initiate discovery or connect at startup. Print reviews
  the live selection. Invalidate an open review if its spools change,
  the printer leaves idle or the connection is lost.
- [PrinterList.cpp](../src/gnome/PrinterList.cpp) shows live readings for the
  selected printer and time-stamped results for other checked printers.
  Opening the selector must leave the current connection intact. Update
  the live row in place to preserve keyboard focus and scroll position.
- [PrinterMonitor.cpp](../src/gnome/PrinterMonitor.cpp) shares one watch
  across the header, toolbar, Loaded Spools and camera.
  Show availability in the header and job progress in the bottom-right
  toolbar. Place Pause or Resume and Stop between progress and the camera
  during a job. Camera and Light stay visible, and both
  light toggles follow the confirmed reading. Detach dialog callbacks on close and
  stop video when its window closes. A local watch persists through idle
  until disconnect, a fresh check or window close. An agent may reuse the
  same idle device, but cannot replace a live local watch.
  `win.printer-status` focuses Pause or Resume for a controllable job. Otherwise it
  opens the header selector, reusing a live session or checking the last selection.
- Deliver callbacks on the creating main context. Keep weak references in
  queued updates. During a dialog transition, detach the outgoing owner
  before closing it. An old
  `closed` signal must never tear down a new view. Disable job controls
  while verifying a command. Cancel a search freely, but preserve an
  uncertain outcome once a command could have reached the printer.
- [Network.cpp](../src/application/lan/Network.cpp) uses GIO for SSDP,
  libsoup for the local HTTP handshake, OpenSSL for the firmware credential
  format and libmosquitto for MQTT 3.1.1 over TLS. Accept private IPv4
  senders only. Ignore discovery URLs, HTTP redirects and retained messages.
  Check the selected identity and certificate again before any command.
  Keep credentials, raw reports, signed URLs and exception text out of GTK,
  saved projects and logs. [Monitor.cpp](../src/application/lan/Monitor.cpp)
  shares the broker session with the camera. Follow the [camera startup
  report](https://github.com/chrisfore/anycubic_ha_local/issues/6).
  Stop capture, wait one second, then start. Wait up to four seconds for a
  start response with a session URL before trying the printer’s info URL.
  Limit HTTP to the selected address on port 18088. Check the HTTP status
  and FLV header. Read and finalize the libsoup response on the thread
  that opened it. Passing the response across GLib contexts can abort
  libsoup. A bounded, cancellable GIO Unix pipe carries only compressed
  bytes to the viewer. Keep the signed URL inside the LAN service.
- [PrinterMonitor.cpp](../src/gnome/PrinterMonitor.cpp) gives the pipe’s
  input stream to `GtkMediaFile` and displays it as a `GtkPicture` paintable.
  GTK handles decoding and timing. Reveal the picture on the first frame
  and reset the 15-second stall timer on content changes. On error, end of
  stream or timeout, clear the picture and offer retry. Invalidate the
  current player before clearing it so late signals cannot stop a retry.
- The [Kobra 4 camera LED report](https://github.com/chrisfore/anycubic_ha_local/issues/17)
  identifies light type 3. Ignore type 2. Handle both a list of lights and
  an individual update. Query a fresh reading before changing the light and
  wait for a matching reading after the write. Never issue a command from
  a programmatic widget update. Keep peripheral failures independent of
  print controls.
- Follow the [community protocol, section 7.3](https://github.com/Nino6689/anycubic-lan/blob/main/docs/PROTOCOL.md).
  [Protocol.cpp](../src/application/lan/Protocol.cpp) checks the
  [LAN model ID](../src/application/lan/Models.hpp), reported names, identity,
  idle state, reviewed machine and nozzle metadata and the G-code's zero-based
  `paint_info`. Match one external spool or distinct slots on ACE box 0.
  Require fresh `info.project` before a print command. For starts, wait for
  the selected feeder's inventory or the external sensor fields previously
  observed. Ignore empty acknowledgements and `extfilbox` auto updates.
  Treat reused LAN task ID -1 as insufficient on its own. See the [Kobra 4 field
  reports](https://github.com/Nino6689/hass-anycubic-next/blob/d57d0321df11488f9e1d8c758b1659317ab860d9/docs/ACCEPTANCE.md)
  for camera responses (D7) and task IDs (D15).
- [Print.cpp](../src/application/lan/Print.cpp) offers the reviewed G-code on
  one random HTTP path bound to the selected local interface. Share the
  immutable slice through an aliasing pointer to the reviewed result.
  Dispatch only the download server’s private context while waiting for
  confirmation to prevent reentrant service commands. Only the
  chosen printer may download it, once, in full.
  A matching active job and a completed download are both required for
  confirmation. Never automatically repeat a command after connection loss.
  For hardware validation use authorized equipment with a clear bed and
  supervision. Record firmware, feeder, nozzle, transfer result and observed
  first layer separately from simulation results.

## Validation

From the repository root with the dependencies in [building.md](../docs/building.md)
installed, use the following commands. For a local SDK, source its environment
first. Keep CMake dependency overrides in the build tree.

```sh
cmake --preset gnome
cmake --build --preset gnome --parallel 3
ctest --preset gnome -R '^gnome-(workspace|kobra|lan|lan-print)$' --output-on-failure
SLICER_SCREENSHOTS=build-gnome/screenshots bash scripts/test-gnome-wayland.sh
WIDTH=480 HEIGHT=670 SLICER_SCREENSHOTS=build-gnome/compact bash scripts/test-gnome-wayland.sh build-gnome '^gnome-(ui|open|monitor|monitor-ui|design|locale)$'
cmake --build --preset gnome --target gnome-pot
cmake --install build-gnome --prefix "$PWD/build-gnome/staged"
ctest --preset gnome -R '^data-'
```

| Suite | Coverage and dependencies |
| --- | --- |
| gnome-workspace | [Catch2](../tests/WorkspaceTests.cpp) checks state, cache keys, geometry, parser, exports and generated archive fixtures. Includes the [design](../tests/DesignTests.cpp) cases that need no engine. |
| gnome-kobra | Same binary with the installed tag. The catalog cases slice each installed machine profile, reopen the package and check multicolor paths on automatic filament change setups. Also checks materials, layer actions and negative geometry. |
| gnome-printers | GTK switches from a Kobra 2 Max to a Kobra S1, verifies export and LAN actions, rejects a mismatched model, switches between matching printers in the header and checks stale identities, review, saved addresses and busy printer monitoring. |
| gnome-ui | [UITests.cpp](../tests/UITests.cpp) drives the compiled window, performs real slices and optionally captures screenshots. Inspect output for GTK warnings, clipping, stale jobs and inaccessible controls. |
| gnome-open | Checks initial and subsequent 3MF and STL opens, missing STEP support, cancel, plate locks, adding models with undo, and independent project windows. |
| gnome-lifecycle | Closes the window during a failing export, an unconfirmed simulated print and a successful export. Checks that errors stay visible, names are plain text and editing keys reach text fields first. |
| gnome-monitor | Tests GTK playback of a non-seekable H.264 stream, native dimensions, end of stream, malformed media, stalls, retry, light changes and refusals, disconnect, Prepare access, session teardown and the saved status shortcut. For a fullscreen round trip use a windowed Wayland compositor. Kiosk mode keeps all windows fullscreen. |
| gnome-monitor-ui | Checks availability and live readings in the selector, stale spool assignments, toolbar controls and progress across Prepare and Preview, camera and light actions, the video strip, missing readings, connection loss, reconnect and explicit disconnect using the mock printer. |
| gnome-plate | Checks Kobra 4 artwork in Prepare and Preview, the Kobra 1 PNG when installed, undo, grid spacing and line weights. Samples all six axis views and checks the plate's apparent widths after orbit, zoom and projection changes. Captures light and dark views. |
| gnome-design | The same GTK binary with `SLICER_TEST_DESIGN=1` checks the About dialog, embedded icon, unique menu actions, live drafts, face picking, cuts, combining, slicing, undo, cancellation, lock state and cache invalidation. It picks the same 24 mm span in top and perspective views and samples the guide overlay. Run `build-gnome/tests/gnome_tests '[design]'` for [solid tests](../tests/DesignTests.cpp) and the installed engine's 3MF key tag round trip. |
| gnome-locale | Same window with a saved German preference. Checks both GtkBuilder and C++ strings. GNU gettext needs a non-C message locale, such as en_US.UTF-8 or de_DE.UTF-8. |
| gnome-lan | [Offline C++ tests](../tests/LanTests.cpp) check network boundaries, state transitions, camera URLs, identity, material selection and G-code validation. |
| gnome-mcp, gnome-mcp-print | [Desktop bridge tests](../tests/McpWindow.hpp) exercise sharing, permissions, supervised review and one-use unattended starts with the in-memory printer. |
| gnome-lan-print | [Simulated printer](../tests/LanPrintTests.py) exercises the compiled client on loopback with HTTP, a temporary certificate, MQTT over TLS, file transfer and job controls. Requires free loopback ports 18910, 9883 and 18088. Checks fresh light readings, refusals, camera startup, URL fallback, redirects, fragmented headers, early reader closure and cancellation with a full pipe. |
| mcp-stdio | [McpTests.py](../tests/McpTests.py) checks the protocol, schemas, resources and guides. Needs no engine or display. |
| mcp-project | The same script edits, slices and exports private projects. Skipped without the installed engine and profiles. |
| gnome-mcp-ipc | The same script connects the server to two fake desktop windows over Unix sockets. Needs no engine or display. |
| data-desktop, data-metainfo | Validate the desktop entry and AppStream metadata. Each is registered only if CMake finds `desktop-file-validate` or `appstreamcli`. |

The GTK suite injects [MockPrinter.cpp](../tests/MockPrinter.cpp) to cover
discovery, cancellation, review, shared preview ownership, camera and job
controls without printer access. [LanLoopback.cpp](../tests/LanLoopback.cpp)
links the same service as the frontend and injects a loopback-only address
source. The Python fixture counts MQTT connections and handshakes, serves
synthetic reports and verifies exact bytes, fresh identity and spool checks,
lost connections, interrupted handshakes and single command delivery. Keep
the driver test-only and never use a real printer address in the fixture.

The monitor test requires the [GTK playback dependencies](../docs/lan-printing.md#video-plugins).
The mock feeds [camera.flv](../tests/data/camera.flv) through a pipe and
keeps it open so the test can distinguish a stall from end of stream.
To regenerate the synthetic color bars from the repository root, run

```sh
gst-launch-1.0 -q videotestsrc pattern=smpte-rp-219 num-buffers=30 \
  ! video/x-raw,format=I420,width=1280,height=720,framerate=10/1 \
  ! openh264enc ! h264parse ! flvmux streamable=true \
  ! filesink location=tests/data/camera.flv
```

The headless script uses a private Weston compositor, disposable XDG paths,
software GL and a memory GSettings backend. The optional second argument
filters test names. The UI tests share a CTest resource lock because Weston
kiosk mode only renders the foreground window. To save time, start the script
several times with different filters. Each run has its own compositor. Run
gnome-lan-print only once at a time because it uses fixed ports. The UI tests
wait for fixed intervals and can fail on an overloaded machine. Repeat a
failure alone before investigating it. Check for skipped suites when
running CTest without the engine or Wayland.

If Weston comes from an unpacked SDK, it still looks for its modules in the
system directories. Point it to the SDK before running the script.

```sh
modules=$SDK/usr/lib/x86_64-linux-gnu
export WESTON_MODULE_MAP="headless-backend.so=$modules/libweston-14/headless-backend.so;kiosk-shell.so=$modules/weston/kiosk-shell.so"
```

Inspect a staged install with `ldd` on the frontend and STEP helper and
convert a STEP fixture before distributing it.

To refresh the images in `docs/images`, run `scripts/update-screenshots.sh`.
It needs the installed engine and a desktop session with a floating window
manager.

The `slicer-klein` translation domain covers the C++ sources, Window.ui, the
desktop entry and the AppStream metadata, as listed in
[POTFILES.in](../po/POTFILES.in). Configuration stops if a source with
messages is missing there. To add a language, add its code to
[LINGUAS](../po/LINGUAS) and create the `.po` file. The `update-po` target
merges new messages. It reorders a catalog on first use, so commit that alone.
Extract strings via
`gnome-pot` and check [German translations](../po/de.po)
with `msgfmt --check`. [Language.cpp](../src/gnome/Language.cpp) resolves
build and installed catalogs. Keep serialized numbers locale-independent.

## Backlog and known costs

Use the numbered [feature comparison](../GNOME-FEATURE-GAPS.md) as the
backlog. Explain when users still need the vendor application for a file,
printer or account workflow. Update the inventory only when
the corresponding UI path, persistence, real output and applicable hardware
checks have evidence.

Known costs and gaps from the release review of December 2026:

- `Part::facets` is copied into every undo step. With all 229,376 triangles
  of a model painted, a Release build took 113 ms per edit on average and
  64 edits grew memory by about 500 MiB. Unpainted, the same edit took
  0.2 ms. If this affects real projects, share the marks as an immutable
  pointer, like the mesh.
- The [AppStream metadata](../data/io.github.ckornacker.SlicerKlein.metainfo.xml.in)
  still needs screenshots. Update its newest `<release>`, `project(VERSION)` and
  [debian/changelog](../debian/changelog) together for each release.
- German covers 58% of the extracted messages. Descriptions in Advanced
  Settings are the largest gap.
