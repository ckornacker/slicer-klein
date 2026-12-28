# Slicer Klein

A native GNOME slicer for Anycubic 3D printers

Prepare models, edit parts, slice locally and inspect the toolpaths in a
GTK 4 and libadwaita application. You can export a job without a printer
connection or account. Start with [a key tag](#design-a-key-tag) or follow
[the first print walkthrough](#from-first-model-to-g-code).

Choose your printer and nozzle in **Print Setup**. Slicer Klein reads the
installed Anycubic Slicer Next profiles. The tested Linux bundle includes
16 models and 39 nozzle profiles across the Kobra 1, 2, 3, 4, S1 and X
families. All can slice locally and export G-code or sliced 3MF.

The reference setup is the **Kobra 4 with a 0.4 mm nozzle and PLA**.
If it is absent, a new installation prefers an available 0.4 mm profile.
Use **Print Setups** to save your own default. Saved projects require their
exact printer and nozzle profile.
[Local network printing](#local-network-printing) is experimental.
The [workflow comparison](GNOME-FEATURE-GAPS.md) covers 57 tasks and their
limitations.

## Build and launch

Slicer Klein builds independently. It needs no Anycubic source checkout
or submodule. At runtime, install **Anycubic Slicer Next for Linux** to
supply the slicing executable, printer presets and matching plate artwork.
The [tested package](agents/installed-anycubic.md) reports version 2.0.0.7.

Build dependencies include CMake 3.23+, Make, a C++17 compiler with floating
point `from_chars`, pkg-config, GTK 4.14+, libadwaita 1.8+, GLib 2.78+ with
GIO Unix and GLib tools, epoxy, Pango/Cairo, libarchive, libxml2, Gmsh headers
and shared library, gettext, libsoup 3, libmosquitto 2 and OpenSSL 3.
Tests use Python 3 and the OpenSSL command-line tool. The camera test also
uses the [video playback dependencies](#set-up-once).
The default build uses bundled Eigen, NanoSVG, JSON and Catch2 headers.
CMake fetches the Manifold 3.3.2 and cxxmcp 1.3.0 source archives from
their upstream GitHub tags and verifies their SHA-256 checksums.
Use the Adwaita icon theme and a driver with desktop OpenGL 3.3.

```sh
cmake --preset gnome
cmake --build --preset gnome --parallel 3
build-gnome/bin/slicer-klein
```

Append file paths to the launch command to open them. To omit tests,
configure with `-DBUILD_TESTING=OFF`. To build without Gmsh and STEP import,
pass `-DKLEIN_STEP=OFF`. The `debug` preset builds in `build-debug`.

For distribution libraries, pass `-DKLEIN_USE_SYSTEM_DEPS=ON`. This requires
Eigen, NanoSVG and nlohmann JSON 3.11+ with their CMake packages. MCP
also uses the installed tl::expected and shares the application's JSON
headers. Tests use Catch2 3. The [Debian build](#build-a-debian-package)
selects this configuration and lists the packages in [debian/control](debian/control).

For an offline build, pass
`-DFETCHCONTENT_SOURCE_DIR_MANIFOLD=/path/to/manifold-3.3.2` and
`-DFETCHCONTENT_SOURCE_DIR_CXXMCP=/path/to/cxxmcp-1.3.0` at configure time.
For an external Gmsh SDK, set `-DCMAKE_PREFIX_PATH=/path/to/sdk` to its
prefix containing `include/gmsh.h` and `lib/libgmsh.so`. Use
`-DGNOME_BUNDLE_GMSH=ON` to install a private copy of that library with the
STEP helper. The tested SDK was Gmsh 4.14.1. The default installation
expects the system MQTT client library (`libmosquitto1` on Ubuntu). For a
local SDK with no system copy, use `-DGNOME_BUNDLE_MOSQUITTO=ON` to install
the library privately alongside Gmsh.

```sh
cmake --install build-gnome --prefix "$HOME/.local"
update-desktop-database "$HOME/.local/share/applications"
```

For STEP import, keep `slicer-klein-step` beside `slicer-klein`. The desktop
launcher uses the ID `io.github.ckornacker.SlicerKlein` and expects the
installation’s bin directory on `PATH`. For a different trusted engine
installation, override both defaults with paths from that installation.

```sh
export ANYCUBIC_ENGINE=/usr/bin/AnycubicSlicerNext
export ANYCUBIC_PROFILES=/usr/share/AnycubicSlicerNext/resources/profiles/Anycubic
```

### Build a Debian package

On Ubuntu 26.04, enable Universe and start in a Git checkout with a clean
shell so the compiler uses the distribution libraries. Run the build as
your usual user.

```sh
sudo apt update
sudo apt install build-essential ca-certificates curl git
sudo apt build-dep .
debian/build-packages
sudo apt install "./build-deb/slicer-klein_$(dpkg-parsechangelog -SVersion)_$(dpkg --print-architecture).deb"
```

The unsigned package includes the application, MCP server,
desktop integration, German translations and manual pages. Install
**Anycubic Slicer Next** separately for its engine and printer profiles.

For STEP and STP import, install the optional converter. This also handles
STEP models inside ZIP archives. The command keeps the Gmsh runtime libraries
and skips their recommended development packages and documentation.

```sh
sudo apt install --no-install-recommends "./build-deb/slicer-klein-step_$(dpkg-parsechangelog -SVersion)_$(dpkg --print-architecture).deb"
```

Both packages are built together, so building still requires Gmsh headers.
If you upgrade from a combined package, install `slicer-klein-step` to keep
STEP import.

Rebuild for each target release. The same source package works with
standard Debian build tools on systems providing the versions in
[debian/control](debian/control), including libadwaita 1.8 or newer.
See [debian/README.source](debian/README.source) for offline builds,
`sbuild`, tests and the Ubuntu and Debian CI targets.

## Connect a coding agent

The standard build installs `slicer-klein-mcp` beside `slicer-klein` and
adds an **Agent Sharing** toggle to the header and the main menu. In narrow
windows the chain-link icon moves to the bottom toolbar. Sharing starts
off. Select the button to share this window, then approve each connection.
Select it again to disconnect. A client launches the server over stdio.
To omit both the server and sharing UI,
configure with `-DKLEIN_MCP=OFF`. This also skips cxxmcp and supports
CMake 3.21+.

A local MCP client can work on multiple private projects and shared windows.
Use `workspace_create` or `instance_attach` and pass the returned
`workspace_id` with each project call. The agent can inspect settings,
preview edits, pick surfaces in PNG views and inspect actual sliced paths.
With a separate printer grant, it can read status and request native print
review or job controls. By default you confirm every print in Slicer Klein.
The optional [unattended printing permission](agents/mcp.md#allow-one-unattended-print)
allows one start attempt without another prompt on a locally selected printer.
The printer can heat up immediately. Check the bed, nozzle and spools before
granting access and supervise the printer. Pause, resume and stop always
require confirmation. The printer camera and
light stay local to GTK. See the [MCP guide](agents/mcp.md) for
Codex setup, file access, the key tag example and simulator tests.

## Open 3MF and STL files from the desktop

In Files, choose Slicer Klein under **Open With** and enable **Always use
for this file type** for each format. You can also set both defaults for
your account with GIO after installation.

```sh
gio mime model/3mf io.github.ckornacker.SlicerKlein.desktop
gio mime model/stl io.github.ckornacker.SlicerKlein.desktop
```

Opening a 3MF or STL from Files or the command line starts an unsaved
project. Each 3MF opens in its own window. STL files selected together
share one plate. If Slicer Klein is already running, choose **New Project**
to open the selection this way or **Add to Current Project** to bring all
models onto the active plate of the most recently used project.

Adding models arranges the plate, keeps the current print setup and
leaves out incoming printer commands and layer actions. **Undo** reverses
the whole import. To edit a saved Slicer Klein project in place, use
**Open File…** or **Open Recent** inside the app.

## From first model to G-code

1. **Print Setup** selects the printer, nozzle, filament and quality profile.
   Match the hardware before editing settings. Changing the machine resets
   the print setup. The app asks before discarding incompatible local options.
   Press **F9** to reveal the sidebar in a small window.
2. Choose **Open File…** on an empty plate or the folder button in **Prepare**
   to add STL, OBJ, AMF, SVG or STEP/STP models, including those in a ZIP file.
   STEP/STP requires the optional `slicer-klein-step` helper.
   You can also drop files on the window or choose **Try a Key Tag**.
   Open one 3MF project at a time. Use **Open Recent** for previous files
   and crash recovery.
3. **Prepare** lets you drag a model to move it. Drag the background to
   orbit, right-drag to pan, scroll to zoom and double-click to fit. Click
   a model for numeric transforms. Ctrl-click adds to the selection.
   **Ctrl+R** rotates 90° counterclockwise about Z when viewed from above.
   Check the rotation readout on symmetric parts. The lower-right view menu
   offers axis views, model labels and draggable XYZ handles.
   Press **Home** to see the whole plate from a 45° angle. Free orbit uses
   perspective by default. Choose **Top**, **Bottom**, **Front**, **Back**,
   **Left** or **Right** for a straight-on view without perspective. Drag
   the background to return to your preferred projection. Change the
   default in **Preferences → 3D view → Perspective projection**.
   **X** (red), **Y** (green) and **Z** (blue) mark the positive directions
   at the printer's origin. Looking directly along an axis hides its letter.
   Grid lines mark 10 mm intervals, with heavier lines every 50 mm. The
   plate's rim and handle extend beyond the printable area.
4. **Preview** slices a printable plate. If unavailable, read the banner and
   check placement and printability. The layer slider sets the last visible
   layer. Try **Single layer** with the top view. Open the layer menu to
   filter paths, trace individual extrusions, inspect estimates or add an
   action at that height. Review the new slice after changing an action.
5. Choose **Export G-code** (**Ctrl+E**) for USB. On a compatible printer
   you can also choose **Print…** (**Ctrl+P**) to [send the active plate
   over LAN](#local-network-printing). **Export → Sliced 3MF** saves a `.gcode.3mf` package
   when available. Inspect previously sliced 3MF or G-code from
   **Inspect G-code or Sliced 3MF**. This viewer leaves the editable project
   and its exportable job intact. Verify nozzle, bed, material, slot mapping
   and toolpaths before printing.

The plate model and artwork come from the selected printer's installed
Anycubic profile. Prepare, Preview and the G-code viewer use the same
assets. If they are missing, the printer dimensions still determine the
grid and placement limits.

## Position models and check a stack

1. In **Prepare**, click only the model that should go on top. Under
   **Models → Transform**, choose **Place on Model…**. This needs another
   printable model on the same unlocked plate.
2. Choose the **Base model**. The orange model starts centered over the
   highest point of the blue base. To use a different spot, choose **Pick
   Face** and click an upward-facing horizontal surface, such as a tray floor.
   Fine-tune the X and Y offsets. Check the preview and choose **Place**.
3. Both models stay independently editable. **Center X** and **Center Y**
   locate the center of the model on the plate. **Bottom Z** is the height
   of its lowest point above the bed, in millimetres. **Drop to Bed** lowers
   the selection without shifting it sideways. If that would put two models
   in the same space, move them apart before slicing.
4. To drag along one axis, enable **View Options → XYZ Move Handles** and
   drag the red X, green Y or blue Z circle. Orbit to see the Z handle from
   an angle. Ctrl-click to move multiple models together. The coordinate
   fields refer to the last selected model. The selection stops at the bed.

**Arrange** keeps a stack together. Moving or resizing the base on its own
doesn't move the model above it. Use **Place on Model…** again or select
both models when moving them. Use **Design → Assemble Models…** for a
permanent group with editable parts. Native 3MF saves keep separate models
separate. Slicing and Anycubic 3MF export group a stack into a multipart
object so the engine keeps the intended height. Remove individual height
profiles and separate modifiers before stacking independent models.

**Before printing**, review the first layer and the layer where each upper
model starts. The app checks print volume and obvious gaps as you move.
The placement preview and slicing worker check the solid geometry for
intersections and disconnected pieces. A model over an opening can miss
its base even if their outer dimensions overlap. For assemblies with support
generation off, slicing also checks for floating printable pieces. The
placement warning flags extensions past the base bounds. It cannot assess
every overhang, bridge, thin wall or weak joint. Inspect **Preview** and
enable **Print Setup → Generate support** where needed.

## Design a key tag

1. On an empty plate, choose **Try a Key Tag**. The blank tag is 60 × 18 × 3 mm
   with a 5 mm hole for the ring. For custom dimensions, choose **Create a
   Model → Add Shape…**, select **Key tag**, adjust the sizes and choose **Apply**.
2. With the tag selected in **Prepare**, open **Design → Emboss or Engrave…**
   in the upper left of the 3D view. Enter `Kobra 4`, choose **Emboss** and
   set letter height to 7 mm and thickness to 1 mm. Scroll to **Placement**
   and set the horizontal offset to 5 mm to leave space for the ring.
3. Drag the preview to turn the tag. Scroll to zoom. The preview highlights
   the new surfaces in dark blue. They print with the tag's filament. Try
   **Engrave** for recessed lettering, or switch back to **Emboss** and apply.
   Closing the dialog discards the draft. **Undo** reverses an applied edit.
4. Choose **Preview**. With the raised letters, the top layer should be at
   4 mm. Move the layer slider below 3 mm and check that the ring hole stays
   open. Above 3 mm, check that each letter has continuous printable strokes.
   If strokes disappear, try a shorter label, a bolder style or larger letters.

## More Design tools

Design previews use the plate's perspective, mouse buttons and scroll
direction. **Reset View** centers the model at the plate's 45° home angle.
Drag to turn the model at a steady zoom. **View from Above** shows a
straight-on view for checking dimensions. Choosing a placement face
turns that side toward you.

- **Add Shape…** offers a box, rounded block, cylinder, tube, hexagon,
  rounded slot, open tray, key tag, sphere and cone. With one solid selected,
  choose **Join to model** to add material. For example, add a short tube
  to a block for a raised rim. Use **Freestanding Text…** for separate letters
  and **Emboss or Engrave…** for lettering on an existing model.
- **Hole or Pocket…** starts with a round through-hole. Choose **Cut a pocket**
  for a recess with a specific depth. A hexagon is measured across its flats.
  For a slot, adjust width and depth for the footprint and cut depth for the
  recess. Check the underside to see whether the cut goes through.
- **Placement** offers six sides of the model's bounding box. For a slope,
  recess or another position, choose **Pick Face** and click a flat area in
  the preview. The click sets the center. Adjust the offsets and rotation
  from there. **Shrink to fit** uses the available space within the model's
  bounds. Check edges and holes on irregular faces.
- To combine existing solids, Ctrl-click each one, choose **Combine Models…**
  and select a base. Stack, center or retain positions, then set any offsets.
  **Join solids** fuses touching or overlapping bodies. **Subtract from base**
  removes the other shapes. **Keep overlap** keeps the shared volume.
  **Group as one mesh** also works for disconnected pieces. The base supplies
  the filament and settings. Use **Assemble Models…** for separate materials.
- To move two models as one assembly, select the upper model, then
  Ctrl-click the base. Choose **Assemble Models… → Placement → Stack on top**
  and click **Assemble**. With the assembly selected, open **Design → Edit
  Parts and Modifiers…**, choose the upper **Part** and adjust **Move by →
  Z (mm)**. Positive values raise the part and negative values lower it.
  **Edit Parts and Modifiers…** and **Separate Parts** are greyed out unless
  you select a single assembly on an unlocked plate.
- **Cut into Pieces…** splits one solid along X, Y or Z. Keep one or both
  halves, or choose **Equal slices** for 2–12 pieces of equal extent. A
  horizontal single cut can add one centered pin and socket. Check the fit
  with a test print. Review placement after cutting and move pieces to other
  plates if necessary. **Preview** generates the actual print layers.
- **Measure Distance** lets you click two points on any model surfaces,
  even on a locked plate. The dots mark the exact hits. The line shows their
  straight-line distance in millimetres. The banner shows the absolute X, Y
  and Z differences. Drag to orbit, right-drag to pan and scroll to zoom.
  Click again to start a new pair. **Done** or **Escape** clears the marks.
  Measurements last until you leave the tool, edit the project, change
  plates or switch to **Preview**. They never enter your model or G-code.

Design edits need closed solids. Separate an assembly before changing its
geometry. If the preview warns about a missing flat base, use **Model Tools →
Orientation → Place Face on Bed** and click a flat face. To retain a slope,
you can cut off the bottom along Z and keep the second half. Inspect the
first layer and check for overhangs. Triangle changes can remove surface
painting, so design before painting when possible. A saved 3MF contains the
resulting meshes. Save a copy before applying changes if you want to revisit
earlier shapes or text.

## Editing and slicing

- The upper-right **Model Tools** menu contains copies, orientation, mesh
  repair, paint and local print settings. **Geometry → Split Disconnected
  Shells** separates unconnected pieces that already exist in one mesh.
  **Models → Models on This Plate…** in the sidebar manages model names,
  selection and printability. To rename the active plate, choose **Models →
  Plate name**, enter a name and press **Enter**.
- For a repositionable hole, select the cutter, then Ctrl-click the body.
  Choose **Design → Assemble Models…** and set **Other models** to
  **Negative parts**.
- **Model Tools → Compare Model Settings** lets you change a value across
  models and reset individual rows to the inherited setting. Use **Undo**
  to reverse the whole edit.
- Surface tools operate in Prepare. Choose a mark and click or drag.
  **Done** or **Escape** exits the tool. Marks cover whole mesh triangles.
  Use **Geometry → Refine Painting Mesh** to split faces into smaller
  triangles. **Clean Mesh** removes duplicate and degenerate faces.
  Support and fuzzy skin also depend on the active print settings.
- Use the bottom **Plate Options** menu to lock, duplicate, arrange, reorder,
  configure and slice plates. **Slice All Plates** skips empty plates. The
  application keeps results in memory until affected inputs change. Undo,
  redo or reopening a project clears them. **Export → All Sliced Plates…** writes
  available results under a new `Prints` folder, one job per plate.
- **Ctrl+F** opens searchable advanced settings. Search by label, group or
  serialized key such as `wall_loops`. Apply commits a draft as one edit.
  **Print Setups** manages named settings and the default for new projects.
- With a compatible PLA profile and automatic filament changes, **Filament
  Slots** sets spool colors and profiles. Slot 1 follows Print Setup.
  Assign other slots to models, parts or painted faces. Use only slots
  available on your printer and feeders, up to eight. The plate menu
  also sets filament order, flushing volumes and tower position. In **Filament
  Order**, set the first layer and use **+** for later ranges. Specify each
  active slot once, such as `2 1`. Clear a range’s order to remove it. Leave room
  for the tower and its brim. A successful slice cannot verify loaded spools.
- **Calibration** creates three plates around a chosen value. Review the
  advice in the dialog and check the actual speed, flow and temperature in
  Preview. Print the tests separately and apply the best value in Advanced
  Settings. This operation does not tune printer firmware.
- **Output Settings** supports filename placeholders and printer commands.
  Review every custom command before approving. Reopening a project clears
  approval. **Post-process a Copy** runs a separately selected trusted local
  executable on a temporary G-code copy with your user permissions. Inspect
  the saved file before printing. The original slice and package stay intact.

## Project files, settings and recovery

**Save Project** writes an editable 3MF with version 3 metadata in
`Metadata/gnome-slicer.json`. It includes plates, model transforms, assembly
roles, slot assignments, overrides, curves, paint and layer actions. The
reader also accepts versions 1 and 2. Source paths for reload, processor paths,
command approvals and slice caches are excluded. Use **Replace Model** to
reconnect a revised design after reopening.

**Keep the original vendor project.** External 3MF files open as copies.
Review plate placement, painted areas, part roles and settings. Some nested
assemblies and unsupported material assignments cannot be imported. Split triangles,
unsupported settings and foreign commands may be omitted. Generic 3MF and
STL are geometry exports. Use **Anycubic Project** for supported vendor
metadata. Some plate-specific settings and actions require a native save.

The application uses `$XDG_CONFIG_HOME/slicer-klein` or
`~/.config/slicer-klein`. It stores print setups, recent paths, export
naming and interface preferences there. During idle periods an unsaved
project is backed up about every two minutes. After a crash use **Open
Recent → Recovery copies** and save a separate project. Recovered copies stay
in the configuration folder until you delete them. **Preferences**
offers mouse options, the configuration folder and interface language.
German translation covers the main controls, menus and LAN dialogs. Restart
after changing language.

### Moving from the earlier GTK build

Slicer Klein reads the same editable 3MF projects, including their
`Metadata/gnome-slicer.json` entry. The app starts with a separate settings
directory. To reuse settings, close both apps and copy the old
`anycubic-gnome` directory to `slicer-klein` under the same XDG config root
before the first launch. If the destination already exists, back it up and
copy only the settings you want. Check saved printer addresses and print
setups before sending a job.

## Local network printing

**Experimental.** The LAN client recognizes the Kobra 3, 3 V2, 3 Max,
3 Max V2, 4, S1, S1 Max and X. Firmware must support LAN Mode. For
Kobra 1 and 2 models, use **Export G-code**. The printer's model ID and
reported names must agree with the selected profile before a transfer.

Slicer Klein builds its own C++ LAN client from
the [community protocol documentation](https://github.com/Nino6689/anycubic-lan/blob/main/docs/PROTOCOL.md).
It runs locally without Python, a cloud account or an Anycubic network plugin.
The GTK workflow and network protocol have been tested with simulated printers.
Printing and live video still need supervised validation on physical printers.
Camera light control is specific to the Kobra 4.

### Set up once

On Ubuntu, the additional build packages are `libsoup-3.0-dev`,
`libmosquitto-dev` and `libssl-dev`. The LAN client is linked directly
into Slicer Klein. If you previously configured a Python environment
for LAN printing, the application no longer uses it.

The camera uses GTK’s built-in media player. It needs GTK with GStreamer
support and system plugins for FLV and H.264. On Ubuntu, install
`gstreamer1.0-plugins-good` and `gstreamer1.0-plugins-bad` if these are
missing. Printing and status updates work independently of video playback.

### Send a plate

1. Join the computer and printer to the same trusted private network.
   On the printer, enable **Settings → Network → LAN Mode** and note its IP
   address. This disconnects Anycubic cloud services. See the
   [Kobra 4 LAN guide](https://help.anycubic.com/en/fdm-3d-printer/kobra-4-combo/lan-connection-guide).
2. Choose the physical printer from the selector beside **Slice Plate**
   or **Print…** in the header. Use **Find Printers** to search the LAN
   or **Connect by IP…** to check up to 16 private IPv4 addresses separated
   by spaces. **Cancel** or **Esc** stops a search. Select a result by
   name, model and address. A single compatible IP connects directly.
   Unreachable devices, printers with LAN Mode off and models that don't
   match Print Setup are disabled in the list.
3. In **Preview**, inspect the first layer, supports, custom commands and
   filament changes. Choose **Print…** or **Ctrl+P** to review the selected
   printer. If you need a compatible device, this opens the header selector.
   A busy printer stays in monitoring. Only the current project slice can
   be sent. External jobs and post-processed copies are separate.
4. In **Review Print**, match the physical nozzle, plate and material to the
   settings shown. Confirm each color assignment. For one material you can
   choose the external spool. For multiple colors use separate matching PLA
   spools in the **first ACE**, up to four. A second feeder's numbering has
   not been verified. TPU uses the external spool. Physically check the
   filament even if the printer reports a matching color.
5. Clear the bed, check the nozzle and spools, then enable the readiness
   switch and select **Start Print**. The printer downloads the previewed
   G-code and can start heating immediately. Stay nearby for the first layer.
   Once the printer confirms the start, progress appears in the workspace.
   If confirmation is lost, **check the printer screen before retrying**.
   There is no automatic retry.

### Monitor and troubleshoot

The header selects one printer per window, even on an empty plate.
Opening the selector shows saved addresses and recent results without
starting a search. Changing the physical printer leaves your project's
print setup and slice intact. The app remembers the last selected address
separately from the configured list and connects only on request.

- In **Prepare** and **Preview**, the header shows the selected printer's
  name and availability. A paused print still counts as **Busy**. Open the
  selector to compare printers, nozzle and bed temperatures, and firmware.
  **Live** identifies the selected connection. Other results show when
  they were checked. Saved addresses have no readings until checked.
  Choose **Find Printers** to search again.
- At the bottom right, select the video camera icon to open the live view
  or the sun icon to toggle the light without opening the video. Both icons
  stay visible at every window size. Each becomes available when the printer
  reports that feature.
- During a print, the bottom-right toolbar shows progress and time remaining
  when available. Click the progress display or press **Ctrl+Shift+P** for
  the current layer and **Print Controls**. Pause, resume and stop each ask
  for confirmation and recheck the active job. When idle, the shortcut opens
  the header selector. After restart it checks the last selected address.
- Open the bottom-right **Printer Actions** menu for **Print History** or
  **Loaded Spools…**. **Apply Colors** copies selected PLA colors into the
  project and invalidates the slice.
- The camera opens in its own window. Its progress strip shows the
  percentage, remaining time and layer when reported. Select the strip to
  open **Print Controls**. Closing the camera stops video playback.
  Use **F11** to toggle fullscreen and **Esc** to leave it. The viewer keeps
  the camera’s aspect ratio and follows its frame rate automatically.
  Playback starts muted. There are no frame-rate settings to adjust.
- Use the sun button in the video window to toggle **Camera Light**
  when the printer reports a light. Closing the viewer leaves the light
  in its current state.
- If the printer reports no camera, check the camera connection. For an
  unavailable stream, close other viewers and select **Try Again**. If
  no new picture arrives for 15 seconds, **Video Interrupted** replaces
  the frozen image. If playback keeps failing, check the
  [video plugins](#set-up-once). If the printer disconnects, choose
  **Reconnect** in the bottom-right **Printer Actions** menu.

Closing a dialog or the camera keeps monitoring active. Choose **Disconnect**
in **Printer Actions** to close the connection and viewer without
stopping the print. Checking another connection closes the old viewer.
**Print History** lists the last 30 confirmed starts from this computer.
It does not record completion.

- If discovery fails, try the IP directly. If LAN Mode is off, enable it at
  the printer. Close other LAN clients or camera viewers if they compete for
  the connection.
- If the app asks you to check the spools again, verify the loaded material
  and slot on the printer. Slicer Klein checks the ACE inventory again at
  the start of a print. If the printer reported an external spool sensor,
  that sensor must also respond before printing from the external spool.
- The computer needs access to TCP 18910 and 9883 on the printer, plus
  18088 for video. Discovery uses UDP multicast on port 1900. A print uses
  a single-use HTTP download on a temporary TCP port on the computer. The
  selected printer must be able to connect back. Guest Wi-Fi isolation,
  VPN routing or a firewall can allow status checks while blocking the
  download. Keep the network private and avoid internet port forwarding.
- Use a trusted private network. Discovery, the initial credential exchange,
  G-code and video use local unencrypted connections. MQTT uses TLS with a
  self-signed certificate. The client checks that the printer identity and
  certificate still match the selection before sending a job or control.
  The initial selection cannot authenticate the printer against a trusted CA.
- The client serves up to 512 MiB directly from the reviewed preview in
  memory. The printer can retain the downloaded file. The app saves
  addresses in `printers`, the selected IP in `last-printer` and job metadata
  in `lan-history.json` in the configuration directory. It does not save
  credentials or video there.

## Validation

See [developer guidance and tests](agents/gnome.md#validation) for real CLI
slices, Wayland interaction tests and screenshots. No printer or account is
needed. **Help and Diagnostics** shows resource details and tips.
**Installation and Updates** compares the installed Anycubic engine with the
local APT candidate where available. Use the system updater for the engine.
To update a source build of Slicer Klein, rebuild it and repeat the install step.

## License

Slicer Klein is free software under the [GNU General Public License, version 3
or later](LICENSE.txt). [LICENSES](LICENSES) holds the licenses of bundled and
linked components.
