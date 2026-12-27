# Anycubic Slicer for GNOME

A Linux desktop application built with GTK 4 and libadwaita. It uses
Anycubic Slicer Next for local slicing. No printer connection or account is
needed to prepare, inspect and export a job.

The reference setup is the **Kobra 4 with a 0.4 mm nozzle and PLA**.
See the [57-workflow comparison](GNOME-FEATURE-GAPS.md) for limitations and
[installed application evidence](agents/installed-anycubic.md) for differences
between this checkout and the package.

## Build and launch

Install the Anycubic Slicer Next Linux engine and its matching resources.
The tested package reports version 2.0.0.7. The profiles in this checkout
lack the Kobra 4.

Build dependencies include CMake 3.21+, Make, a C++17 compiler with floating
point `from_chars`, pkg-config, GTK 4.14+, libadwaita 1.8+, GLib tools, epoxy,
Pango/Cairo, libarchive, libxml2, Gmsh headers and shared library, gettext and
Python 3 for test fixtures. The build uses the repository's Eigen, NanoSVG and
JSON headers and fetches a pinned Manifold 3.3.2 archive. Use the Adwaita icon
theme and a driver with desktop OpenGL 3.3.

```sh
cmake --preset gnome
cmake --build --preset gnome --parallel 3
build-gnome/src/gnome/anycubic-gnome
```

Append file paths to the launch command to open them. For an offline build,
pass `-DFETCHCONTENT_SOURCE_DIR_MANIFOLD=/path/to/manifold3d-3.3.2` at configure
time. For an external Gmsh SDK, set `-DCMAKE_PREFIX_PATH=/path/to/sdk` to its
prefix containing `include/gmsh.h` and `lib/libgmsh.so`. Use
`-DGNOME_BUNDLE_GMSH=ON` to install a private copy of that library with the
STEP helper. The tested SDK was Gmsh 4.14.1.

```sh
cmake --install build-gnome --prefix "$HOME/.local"
```

Keep `anycubic-step` and `anycubic-lan.py` beside `anycubic-gnome`. The desktop
launcher expects the installation's bin directory on PATH. The wxWidgets
application has its own build. For a different trusted engine installation,
set both of the following variables to the corresponding paths.

```sh
export ANYCUBIC_ENGINE=/usr/bin/AnycubicSlicerNext
export ANYCUBIC_PROFILES=/usr/share/AnycubicSlicerNext/resources/profiles/Anycubic
```

## From first model to G-code

1. **Print Setup** selects the printer, nozzle, filament and quality profile.
   Match the hardware before editing settings. Changing the machine resets
   the print setup. The app asks before discarding incompatible local options.
   Press **F9** to reveal the sidebar in a small window.
2. **Open** adds STL, OBJ, AMF, SVG or STEP/STP models, including those in a
   ZIP file. You can also drop files on the window or try the fluted cup.
   Open one 3MF project at a time. Use **Open Recent** for previous files
   and crash recovery.
3. **Prepare** lets you drag a model to move it. Drag the background to
   orbit, right-drag to pan, scroll to zoom and double-click to fit. Click
   a model for numeric transforms. Ctrl-click adds to the selection.
   **Ctrl+R** rotates 90° counterclockwise about Z when viewed from above.
   Check the rotation readout on symmetric parts. The lower-right view menu
   offers axis views, model labels and draggable X/Y handles.
4. **Preview** slices a printable plate. If unavailable, read the banner and
   check placement and printability. The layer slider sets the last visible
   layer. Try **Single layer** with the top view. Open the layer menu to
   filter paths, trace individual extrusions, inspect estimates or add an
   action at that height. Review the new slice after changing an action.
5. On a Kobra 4, choose **Print…** (**Ctrl+P**) to [send the active plate
   over LAN](#local-network-printing). For USB, the save icon (**Ctrl+E**)
   exports the G-code. **Export → Sliced 3MF** saves a `.gcode.3mf` package
   when available. Inspect previously sliced 3MF or G-code from
   **Inspect G-code or Sliced 3MF**. This viewer leaves the editable project
   and its exportable job intact. Verify nozzle, bed, material, slot mapping
   and toolpaths before printing.

## Editing and slicing

- The upper-right **Model Tools** menu contains copies, organization,
  orientation, measurement, geometry, paint and local print settings. To make
  a hole, select the body and cutter, use **Assemble Models** and set the
  cutter to a negative part. **Edit Parts and Modifiers** adjusts part offsets
  and roles. **Compare Model Settings** lets you change a value across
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
  redo or reopening a project clears them. **Export Sliced Plates** writes
  available results under a new `Prints` folder, one job per plate.
- **Ctrl+F** opens searchable advanced settings. Search by label, group or
  serialized key such as `wall_loops`. Apply commits a draft as one edit.
  **Print Setups** manages named settings and the default for new projects.
- With compatible Kobra 4 PLA, **Filament Slots** sets spool colors and
  profiles. Slot 1 follows Print Setup. Assign other slots to models,
  parts or painted faces. Use 5–8 only with a second feeder. The plate menu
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

The application uses `$XDG_CONFIG_HOME/anycubic-gnome` or
`~/.config/anycubic-gnome`. It stores print setups, recent paths, export
naming and interface preferences there. During idle periods an unsaved
project is backed up about every two minutes. After a crash use **Open
Recent → Recovery copies** and save a separate project. **Preferences**
offers mouse options, the configuration folder and interface language.
German translation covers the main controls, menus and LAN dialogs. Restart
after changing language.

## Local network printing

**Experimental on Kobra 4.** This implementation uses the community
[anycubic-lan](https://github.com/Nino6689/anycubic-lan) library and
[documented LAN messages](https://github.com/Nino6689/anycubic-lan/blob/main/docs/PROTOCOL.md).
The GTK flow and file transfer have been exercised with simulated printers.
This build still needs a supervised test on physical hardware.

### Set up once

Use Python 3.13 or newer. Install FFmpeg if you want to view a printer camera.

```sh
python3 -m venv build-gnome/device-env
build-gnome/device-env/bin/python -m pip install --only-binary=:all: anycubic-lan==0.1.3
export ANYCUBIC_LAN_PYTHON="$PWD/build-gnome/device-env/bin/python"
cmake --preset gnome -DGNOME_LAN_PYTHON="$ANYCUBIC_LAN_PYTHON"
cmake --build --preset gnome --parallel 3
```

The runtime checks `ANYCUBIC_LAN_PYTHON` first, then the executable configured
with `GNOME_LAN_PYTHON`, then `python3`. CTest uses the configured interpreter.
An installed desktop launcher needs an interpreter that remains available
after you close the shell or remove the build directory.

### Send a plate

1. Join the computer and printer to the same trusted private network.
   On the printer, enable **Settings → Network → LAN Mode** and note its IP
   address. This disconnects Anycubic cloud services. See the
   [Kobra 4 LAN guide](https://help.anycubic.com/en/fdm-3d-printer/kobra-4-combo/lan-connection-guide).
2. Slice a Kobra 4 plate in **Preview**. Inspect the first layer, supports,
   custom commands and filament changes. Choose **Print…** or **Ctrl+P**.
   Only the current project slice can be sent. External jobs opened in the
   viewer and post-processed copies are separate.
3. Choose **Find Printers** to send a local discovery request, or enter
   the private IPv4 address and choose **Check**. You can enter up to 16
   addresses separated by spaces. Select the intended printer by name and
   address. A busy printer opens its status view.
4. In **Review Print**, match the physical nozzle, plate and material to the
   settings shown. Confirm each color assignment. For one material you can
   choose the external spool. For multiple colors use separate matching PLA
   spools in the **first ACE**, up to four. A second feeder's numbering has
   not been verified. TPU uses the external spool. Physically check the
   filament even if the printer reports a matching color.
5. Clear the bed, check the nozzle and spools, then enable the readiness
   switch and select **Start Print**. The printer downloads the previewed
   G-code and can start heating immediately. Stay nearby for the first layer.
   If confirmation is lost, **check the printer screen before retrying**.
   There is no automatic retry.

### Monitor and troubleshoot

Open **LAN Printers…** from the main menu to check a printer without slicing.
The status dialog updates progress, layer, remaining time and temperatures
when reported. Pause, resume and stop each ask for confirmation. Closing the
dialog leaves the print running. The camera button appears if the printer
reports a stream. **Apply Colors** copies selected PLA colors into the project
and invalidates the slice. **Print History** lists the last 30 confirmed
starts from this computer. It does not record completion.

- If discovery fails, try the IP directly. If LAN Mode is off, enable it at
  the printer. Close other LAN clients or camera viewers if they compete for
  the connection. Use **Refresh** after reconnecting.
- The computer needs access to TCP 18910 and 9883 on the printer, plus
  18088 for video. Discovery uses UDP multicast on port 1900. A print uses
  a single-use HTTP download on a temporary TCP port on the computer. The
  selected printer must be able to connect back. Guest Wi-Fi isolation,
  VPN routing or a firewall can allow status checks while blocking the
  download. Keep the network private and avoid internet port forwarding.
- The G-code and camera travel over local HTTP. Use a trusted network.
  The helper accepts slices up to 512 MiB and needs temporary storage for
  one copy. The printer can retain the downloaded file. The app saves
  addresses in `printers` and job metadata in `lan-history.json` in the
  configuration directory. It does not save credentials or video there.

## Validation

See [developer guidance and tests](agents/gnome.md#validation) for real CLI
slices, Wayland interaction tests and screenshots. No printer or account is
needed. **Help and Diagnostics** shows resource details and tips.
**Installation and Updates** compares the local APT candidate and installed
package where available. Refresh and install through the system updater.
