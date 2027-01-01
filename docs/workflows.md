# Supported workflows and limits

This reference lists 57 groups of tasks, what Slicer Klein does for each and
where the limits are. It applies to the engine and profiles described in the
[engine notes](engine.md).

The current tally is **28 available, 21 partial, 4 experimental and 4 missing**.

- **Available** means the named task works in the stated scope.
- **Partial** identifies the subset available and the specific limitation.
- **Experimental** means the task works over the local network and has been
  tested on real printers. Results can differ between models and firmware
  versions.
- **Missing** means Slicer Klein has no way to do the task.

A control may be hidden if the installed preset has no supported value.
These counts track groups of tasks. They do not prove print quality.
The [test overview](../tests/AGENTS.md)
distinguishes UI tests, real engine output and offline mocks.

## Files and projects

| # | Workflow | Status | Current behavior and limits |
| ---: | --- | --- | --- |
| 1 | Import models | Available | Open STL, OBJ, AMF and SVG files, including those in ZIP files. On Linux, `slicer-klein-step` uses Gmsh to convert STEP and STP files. Slicer Klein gives imported SVG shapes a thickness. |
| 2 | Open an Anycubic 3MF project | Partial | Recover plate mapping, component transforms, parts, roles, materials, whole-triangle paint and recognized ranges. Unsupported nested modifiers and ambiguous plate mappings can prevent import. |
| 3 | Restore project settings | Partial | Projects saved in Slicer Klein are restored completely, except that custom commands need approval again. Projects from other programs open as copies with exact installed IDs and validated settings. Foreign scripts, custom layer code, unrecognized parameters and split-triangle paint are omitted. Review the copy before slicing. |
| 4 | Share an editable project | Partial | Saved projects use the layout of Anycubic Slicer Next and Bambu Studio. Plates, models, settings, materials, paint, layer actions and approved commands carry over. Plate names, purge volumes and some settings per plate do not. Export → Anycubic Project merges stacked models, which the engine can't slice separately. Tested with Anycubic Slicer Next. |
| 5 | Reopen a sliced 3MF | Available | Inspect G-code or Sliced 3MF offers a plate chooser for embedded jobs. The active project remains open. |
| 6 | Update a design | Available | Replace Model and Reload from Disk preserve placement. Reload requires a source path from this session. A topology change can remove painting. |
| 7 | Export geometry | Available | Export selection or plate as STL, individual STLs in a new Models folder or generic 3MF. Geometry exports reject unsupported modifiers. |
| 8 | Resume work | Available | Save, Save As, undo, redo, unsaved prompts, recent paths and periodic recovery copies. Open Recent offers backups from terminated sessions. |

**Keep the original Anycubic 3MF.** Slicer Klein opens it as a copy. Check
plate placement, supports and material assignments before slicing. A modifier or negative part
can change the printed shape when its role is lost.

Code: [file actions](../src/gnome/Files.cpp) and
[3MF handling](../src/application/ProjectFile.cpp).

## Preparing the build plate

| # | Workflow | Status | Current behavior and limits |
| ---: | --- | --- | --- |
| 9 | Work with several models | Available | Ctrl-click or Select All, duplicate, delete, cut, copy, paste across plates, set copies and fill remaining space. |
| 10 | Organize objects | Partial | Models on This Plate supports names, printability and multi-selection. Assemblies have editable parts. Copies are independent. Linked instances and a hierarchical instance tree are absent. |
| 11 | Position and resize | Available | Edit XY center and bottom Z, use XYZ handles, drop to the bed or place on a horizontal face with a live preview. Adjust XYZ angles, dimensions, scale, mirroring and assembly offsets. |
| 12 | Choose an orientation | Available | Place Face on Bed uses the clicked triangle. Auto-Orient ranks surface normals by area. Check support needs after orientation. |
| 13 | Arrange models | Available | Arrange Options offers spacing, quarter turns and overflow plates. Packing uses bounding boxes and can miss tighter fits. |
| 14 | Inspect the scene | Partial | Orbit, pan, fit, zoom, six orthogonal directions, perspective and model labels are available. No dedicated 3D navigation device integration. |
| 15 | Check geometry | Partial | Model Details reports area, volume, open edges, non-manifold edges and degenerate faces. Clean Mesh removes duplicates and degenerates. Placement checks contact and stack intersections. It cannot guarantee printable overhangs, adhesion or strength. |
| 16 | Manage plates | Available | Add, rename, duplicate, reorder, lock, switch and remove plates. Set bed type, sequence and spiral vase per plate. |

Code: [workspace](../src/application/Workspace.cpp),
[controls](../src/gnome/Settings.cpp) and [viewport](../src/gnome/Viewport.cpp).

## Editing geometry and individual regions

| # | Workflow | Status | Current behavior and limits |
| ---: | --- | --- | --- |
| 17 | Split and assemble | Partial | Split disconnected shells, group meshes or assemble separate materials. Preview centered, stacked or existing positions with XYZ offsets. No persistent face-to-face constraints. |
| 18 | Cut and combine | Partial | Preview X, Y or Z cuts, keep either or both halves, or make 2–12 equal sections. One centered pin and socket is optional on a horizontal cut. Choose a base for union, subtraction or intersection. No arbitrary cut planes or connector layouts. |
| 19 | Create geometry | Partial | Design offers ten shapes, joining, pockets, through-holes, freestanding text and four lettering styles. Emboss or engrave on standard sides or a picked plane with rotation, offsets and shrink-to-fit. SVG imports as a solid. No curved text wrapping, sketch constraints or editable feature history. |
| 20 | Inspect and simplify | Available | Design → Measure Distance marks A and B on model surfaces and shows the distance and XYZ differences. Marks follow the camera for the current measurement. Simplify by tolerance and convert inches or metres to millimetres. |
| 21 | Apply local settings | Available | Compare Model Settings edits a parameter across objects. Local Print Settings applies object or height overrides. Parts and modifier volumes support infill edits. Available keys vary by scope. |
| 22 | Vary layer height | Available | Adaptive thickness, smoothing, a three-point manual curve and a constant-height reset. Thickness is bounded by nozzle limits. |
| 23 | Paint supports and seams | Partial | Paint support, seam or fuzzy-skin marks and add support volumes. Refine Painting Mesh increases detail. The brush still works on whole faces. |
| 24 | Prevent local warping | Partial | Automatic brim ears and manually placed adhesion discs are available. An ear is a movable assembly part. Adding multiple ears directly to an existing assembly is limited. |

The [key tag example](user-guide.md#example-key-tag) shows the design tools.
Code: [design dialogs](../src/gnome/Design.cpp) and
[project model](../src/application/Workspace.hpp).

## Filament, color and ACE

| # | Workflow | Status | Current behavior and limits |
| ---: | --- | --- | --- |
| 25 | Assign colors | Available | PLA profiles on machines with automatic tool changes support up to eight editable colors, per-object, per-part and painted assignments. Match the physical feeders before printing. |
| 26 | Paint a model | Partial | Triangle, brush, coplanar faces, horizontal band, connected and gap fill, erase and undo. Refine the mesh for smaller targets. The split-facet encoding of Anycubic projects is unsupported. |
| 27 | Combine materials | Partial | Compatible PLA profiles can differ per slot. Pick independent support and interface slots. Other compatible materials work for single-material jobs. Mixed material families are excluded. |
| 28 | Control filament order | Available | Set the first layer separately and define up to 100 non-overlapping later ranges. Each order must include every active slot exactly once. |
| 29 | Tune purging | Available | Edit the flush matrix, tower location, width, brim and prime volume. Choose infill, support or object purging. Verify actual placement in Preview. |

The [multicolor integration test](../tests/WorkspaceTests.cpp) checks tool selection and
prime-tower output. It does not establish a connection to an ACE unit.
Code: [slicing](../src/application/Slicing.cpp).

## Presets, print settings and calibration

| # | Workflow | Status | Current behavior and limits |
| ---: | --- | --- | --- |
| 30 | Configure a printer | Partial | Installed printer and nozzle combinations and normal-mode motion limits are supported. No arbitrary machine definitions, bed shapes, exclusions or firmware selection. |
| 31 | Manage presets | Partial | Local named setups include printer, filament, process, colors and overrides. Compare, delete, import and export JSON. Vendor cloud sync and general vendor preset bundles are absent. |
| 32 | Tune quality and strength | Available | Search Advanced Settings for layer height, widths, shells, wall order, patterns, ironing, scarf seam and bridge flow. Controls depend on the exact profile. |
| 33 | Tune supports and adhesion | Available | Normal and tree support, contact pattern, branch geometry, gaps, interfaces, bridge exceptions, raft, skirt and brim settings. |
| 34 | Tune material and cooling | Available | Flow, volumetric limit, retraction, pressure advance, Z hop, nozzle and textured-bed temperatures, fan thresholds, density and cost where supported. |
| 35 | Tune motion | Available | Speed tiers, accelerations, jerk, supported junction deviation and bounded machine limits. Validate output for the chosen profile. |
| 36 | Choose special print modes | Available | Spiral vase, sequential printing, Print This Model First and fuzzy skin. Verify head clearance before sequential printing. |
| 37 | Customize output | Available | Custom start, end, layer and filament commands, templates, filename fields and explicitly trusted post-processing of a separate copy. Approval expires on reopen. |
| 38 | Generate calibration prints | Partial | Generate three comparison plates for temperature, flow, pressure advance, retraction, volumetric limit, speed, jerk or acceleration where supported. Ringing tests leave firmware input shaping unchanged. Physical results are unverified. |

Code: [field definitions](../src/application/Profiles.cpp).

## Slicing, preview and export

| # | Workflow | Status | Current behavior and limits |
| ---: | --- | --- | --- |
| 39 | Process multiple plates | Available | Slice All Plates, switch between cached results and export available jobs into a new Prints folder. Local edits preserve unaffected cached plates. Undo and redo clear caches. |
| 40 | Follow a slice | Partial | CLI progress, stages and cancellation are visible. Unchanged plate jobs are reusable. There is no incremental reuse of intermediate engine steps within an edited plate. |
| 41 | Inspect extrusion paths | Available | Color by feature, filament, speed, flow, width, height, extrusion time, temperature or fan. Filter features and slots. |
| 42 | Trace individual moves | Partial | Layer interval, single layer, extrusion slider, G-code line, XYZ, speed and flow. The slider follows extrusions. It skips non-extruding commands. |
| 43 | Diagnose travel and seams | Available | Toggle travel, retraction, unretraction, wipes and seam markers. Seam positions are inferred from outer-wall starts. |
| 44 | Change a print at a layer | Available | Insert pauses, a tool change from single-slot geometry, custom code or a template by height. Review commands and slice again. |
| 45 | Estimate time and waste | Partial | Time, weight, cost and changes when supplied. Extrusion times and filament lengths per feature and slot are estimates. Printer macros can consume additional material. |
| 46 | Inspect external G-code | Available | Separate read-only viewer for G-code and embedded jobs, extrusion-height inference, reload and path export as OBJ line segments. Firmware-specific commands can be opaque. |

Code: [result data](../src/application/Slicing.hpp) and
[external viewer](../src/gnome/Viewer.cpp).

## Connected printers and Anycubic services

Selecting a printer profile configures the local engine.
[LAN printing](lan-printing.md) is separate.

| # | Workflow | Status | Current behavior and limits |
| ---: | --- | --- | --- |
| 47 | Sign in and pair | Missing | No account registration, login, network plugin setup or printer pairing. |
| 48 | Connect over LAN | Experimental | Find Printers uses local SSDP discovery. Connect by IP… checks up to 16 private IPv4 addresses. The header selector lists each printer's name, address, model, state and temperatures when available. The selected printer updates live. Other results show their check time. LAN mode disconnects cloud services. |
| 49 | Send and monitor a job | Experimental | Preview → Print reviews the selected printer and sends the current slice to a matching [LAN model](lan-printing.md) after review. Confirmation requires a complete transfer and matching active job. The header shows availability. Hover over progress in the bottom-right toolbar for job details. The separate camera window supports native-resolution playback and fullscreen. Camera playback uses VideoToolbox on macOS and GTK’s GStreamer backend on Linux for H.264 video in FLV streams. |
| 50 | Match loaded filament | Experimental | Import PLA colors, review and recheck matching material and color on the first ACE, or select one external spool. Physical checks are still required. Printing from a second ACE is not supported. |
| 51 | Manage hardware | Experimental | Use the bottom-right toolbar to pause, resume or stop a print, open the camera or toggle the light. Ctrl+Shift+P focuses Pause or Resume during a job. Pause, resume and stop require confirmation. No manual motion, heating, printer-side calibration or firmware updates. |
| 52 | Reuse files and jobs | Missing | Print History lists local starts only. Cloud and printer file management, reprinting from history and cross-device filament sync are absent. |
| 53 | Browse an account | Missing | No embedded MakerOnline account, collections, likes or messages. |
| 54 | Run a print farm | Missing | Check several addresses and choose one printer at a time. There is no fleet grouping, queue, job assignment or coordinated control. |

Generic print hosts and upload queues are not supported.

## Desktop setup and help

| # | Workflow | Status | Current behavior and limits |
| ---: | --- | --- | --- |
| 55 | Install and update | Partial | The [Mac download](../README.md#macos) includes the app, its libraries and the MCP server. On Linux, CMake also installs the desktop files, icon, translations and optional STEP converter. On Debian and Ubuntu, **Installation and Updates** compares the installed and available versions of Anycubic Slicer Next. Use the system software manager to install updates. There is no separate updater for profiles or plugins. |
| 56 | Customize the interface | Partial | System styling, shortcuts, zoom, mouse buttons, perspective and language preferences. English plus partial German coverage. No other languages. |
| 57 | Get help and diagnose issues | Available | Help and Diagnostics lists a daily tip, first-print instructions, network availability and installed resources. Calibration gives per-test guidance. Preferences opens the configuration folder. LAN queries are explicit. |

Code: [startup](../src/gnome/Main.cpp) and [window](../src/gnome/Window.ui).
The [notes for contributors](../AGENTS.md) explain how the code is organized
and tested.
