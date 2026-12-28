# Slicer Klein workflows compared with Anycubic Slicer Next

This inventory tracks the original 57 workflow groups for [Slicer Klein](README.md).
In the tables, GTK means Slicer Klein. Use the last column to find a control
or identify the remaining gap. The
comparison uses [the original wxWidgets application](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/tree/6103ed8b511609658d00d0538cc7f0609cdb57da/src/slic3r/GUI),
[Anycubic's release notes][releases] and the Linux 2.0.0.7 package inspected
on December 26, 2026. See [the installation report](agents/installed-anycubic.md)
for the source revision, exact profile counts and reproducible commands.

The current tally is **28 available, 21 partial, 4 experimental and 4 missing**.

- **Available** means the named task has a working GTK path in the stated scope.
- **Partial** identifies the subset available and the specific limitation.
- **Experimental** means the workflow uses a community protocol and has
  simulation, loopback or offline test coverage. Physical printers, feeders,
  cameras and lights still need supervised validation.
- **Missing** means there is no corresponding GTK workflow.

A control may be hidden if the installed preset has no supported value.
These counts track groups of tasks. They are not a percentage of feature
parity or proof of print quality. [Validation](agents/gnome.md#validation)
distinguishes UI tests, real engine output and offline mocks.

## Files and projects

| # | Workflow | GTK status | Current behavior and limits |
| ---: | --- | --- | --- |
| 1 | Import models | Available | Open STL, OBJ, AMF, SVG and STEP/STP, including models inside ZIP files. STEP requires the optional `slicer-klein-step` converter, which uses Gmsh. SVG imports as an extrusion. |
| 2 | Open an upstream 3MF project | Partial | Recover plate mapping, component transforms, parts, roles, materials, whole-triangle paint and recognized ranges. Unsupported nested modifiers and ambiguous plate mappings can prevent import. |
| 3 | Restore project settings | Partial | Resolve exact installed IDs and validated overrides. Foreign scripts, unrecognized parameters and split-triangle annotations are omitted. Review the copy before slicing. |
| 4 | Share an editable project | Partial | Save all native plates and settings. Export → Anycubic Project writes model metadata, assemblies, paint, bed type, locks and order. The CLI needs blank plate names. Some local overrides and layer actions require a native save. |
| 5 | Reopen a sliced 3MF | Available | Inspect G-code or Sliced 3MF offers a plate chooser for embedded jobs. The active project remains open. |
| 6 | Update a design | Available | Replace Model and Reload from Disk preserve placement. Reload requires a source path from this session. A topology change can remove painting. |
| 7 | Export geometry | Available | Export selection or plate as STL, individual STLs in a new Models folder or generic 3MF. Geometry exports reject unsupported modifiers. |
| 8 | Resume work | Available | Save, Save As, undo, redo, unsaved prompts, recent paths and periodic recovery copies. Open Recent offers backups from terminated sessions. |

**Keep the original vendor 3MF.** GTK opens it as a copy. Check plate placement,
supports and material assignments before slicing. A modifier or negative part
can change the printed shape when its role is lost.

Compare [GTK file actions](src/gnome/Files.cpp) and [3MF handling](src/application/ProjectFile.cpp)
with the [upstream menus](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/blob/6103ed8b511609658d00d0538cc7f0609cdb57da/src/slic3r/GUI/MainFrame.cpp), [project loader](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/blob/6103ed8b511609658d00d0538cc7f0609cdb57da/src/slic3r/GUI/Plater.cpp)
and [Anycubic quick start][quick-start].

## Preparing the build plate

| # | Workflow | GTK status | Current behavior and limits |
| ---: | --- | --- | --- |
| 9 | Work with several models | Available | Ctrl-click or Select All, duplicate, delete, cut, copy, paste across plates, set copies and fill remaining space. |
| 10 | Organize objects | Partial | Models on This Plate supports names, printability and multi-selection. Assemblies have editable parts. Copies are independent. Linked instances and a hierarchical instance tree are absent. |
| 11 | Position and resize | Available | Edit XY center and bottom Z, use XYZ handles, drop to the bed or place on a horizontal face with a live preview. Adjust XYZ angles, dimensions, scale, mirroring and assembly offsets. |
| 12 | Choose an orientation | Available | Place Face on Bed uses the clicked triangle. Auto-Orient ranks surface normals by area. Check support needs after orientation. |
| 13 | Arrange models | Available | Arrange Options offers spacing, quarter turns and overflow plates. Packing uses bounding boxes and can miss tighter fits. |
| 14 | Inspect the scene | Partial | Orbit, pan, fit, zoom, six orthogonal directions, perspective and model labels are available. No dedicated 3D navigation device integration. |
| 15 | Check geometry | Partial | Model Details reports area, volume, open edges, non-manifold edges and degenerate faces. Clean Mesh removes duplicates and degenerates. Placement checks contact and stack intersections. It cannot guarantee printable overhangs, adhesion or strength. |
| 16 | Manage plates | Available | Add, rename, duplicate, reorder, lock, switch and remove plates. Set bed type, sequence and spiral vase per plate. |

Compare the [GTK workspace](src/application/Workspace.cpp), [controls](src/gnome/Settings.cpp)
and [viewport](src/gnome/Viewport.cpp) with the [object list](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/blob/6103ed8b511609658d00d0538cc7f0609cdb57da/src/slic3r/GUI/GUI_ObjectList.cpp),
[clone dialog](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/blob/6103ed8b511609658d00d0538cc7f0609cdb57da/src/slic3r/GUI/CloneDialog.cpp), [3D canvas](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/blob/6103ed8b511609658d00d0538cc7f0609cdb57da/src/slic3r/GUI/GLCanvas3D.cpp),
[arrangement](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/blob/6103ed8b511609658d00d0538cc7f0609cdb57da/src/slic3r/GUI/Jobs/ArrangeJob.cpp) and [plate settings](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/blob/6103ed8b511609658d00d0538cc7f0609cdb57da/src/slic3r/GUI/PlateSettingsDialog.cpp).

## Editing geometry and individual regions

| # | Workflow | GTK status | Current behavior and limits |
| ---: | --- | --- | --- |
| 17 | Split and assemble | Partial | Split disconnected shells, group meshes or assemble separate materials. Preview centered, stacked or existing positions with XYZ offsets. No persistent face-to-face constraints. |
| 18 | Cut and combine | Partial | Preview X, Y or Z cuts, keep either or both halves, or make 2–12 equal sections. One centered pin and socket is optional on a horizontal cut. Choose a base for union, subtraction or intersection. No arbitrary cut planes or connector layouts. |
| 19 | Create geometry | Partial | Design offers ten shapes, joining, pockets, through-holes, freestanding text and four lettering styles. Emboss or engrave on standard sides or a picked plane with rotation, offsets and shrink-to-fit. SVG imports as a solid. No curved text wrapping, sketch constraints or editable feature history. |
| 20 | Inspect and simplify | Available | Design → Measure Distance marks A and B on model surfaces and shows the distance and XYZ differences. Marks follow the camera for the current measurement. Simplify by tolerance and convert inches or metres to millimetres. |
| 21 | Apply local settings | Available | Compare Model Settings edits a parameter across objects. Local Print Settings applies object or height overrides. Parts and modifier volumes support infill edits. Available keys vary by scope. |
| 22 | Vary layer height | Available | Adaptive thickness, smoothing, a three-point manual curve and a constant-height reset. Thickness is bounded by nozzle limits. |
| 23 | Paint supports and seams | Partial | Paint support, seam or fuzzy-skin marks and add support volumes. Refine Painting Mesh increases detail. The brush still works on whole faces. |
| 24 | Prevent local warping | Partial | Automatic brim ears and manually placed adhesion discs are available. An ear is a movable assembly part. Adding multiple ears directly to an existing assembly is limited. |

See the [key tag walkthrough](docs/user-guide.md#design-a-key-tag) and [design dialogs](src/gnome/Design.cpp).
Compare the [GTK project model](src/application/Workspace.hpp) with the
[upstream tools](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/blob/6103ed8b511609658d00d0538cc7f0609cdb57da/src/slic3r/GUI/Gizmos/GLGizmosManager.cpp),
[object commands](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/blob/6103ed8b511609658d00d0538cc7f0609cdb57da/src/slic3r/GUI/GUI_Factories.cpp) and [parameter table](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/blob/6103ed8b511609658d00d0538cc7f0609cdb57da/src/slic3r/GUI/GUI_ObjectTable.cpp).

## Filament, color and ACE

| # | Workflow | GTK status | Current behavior and limits |
| ---: | --- | --- | --- |
| 25 | Assign colors | Available | PLA profiles on machines with automatic tool changes support up to eight editable colors, per-object, per-part and painted assignments. Match the physical feeders before printing. |
| 26 | Paint a model | Partial | Triangle, brush, coplanar faces, horizontal band, connected and gap fill, erase and undo. Refine the mesh for smaller targets. The upstream split-facet encoding is unsupported. |
| 27 | Combine materials | Partial | Compatible PLA profiles can differ per slot. Pick independent support and interface slots. Other compatible materials work for single-material jobs. Mixed material families are excluded. |
| 28 | Control filament order | Available | Set the first layer separately and define up to 100 non-overlapping later ranges. Each order must include every active slot exactly once. |
| 29 | Tune purging | Available | Edit the flush matrix, tower location, width, brim and prime volume. Choose infill, support or object purging. Verify actual placement in Preview. |

The [multicolor integration test](tests/WorkspaceTests.cpp) checks tool selection and
prime-tower output. It does not establish a connection to an ACE unit.
Compare [GTK slicing](src/application/Slicing.cpp) with [color painting](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/blob/6103ed8b511609658d00d0538cc7f0609cdb57da/src/slic3r/GUI/Gizmos/GLGizmoMmuSegmentation.cpp),
[purge settings](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/blob/6103ed8b511609658d00d0538cc7f0609cdb57da/src/slic3r/GUI/WipeTowerDialog.cpp), Anycubic's
[filament sequence guide][sequence] and [Kobra 4 hardware options][kobra].

## Presets, print settings and calibration

| # | Workflow | GTK status | Current behavior and limits |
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

Compare [GTK field definitions](src/application/Profiles.cpp) with
[upstream setting pages](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/blob/6103ed8b511609658d00d0538cc7f0609cdb57da/src/slic3r/GUI/Tab.cpp), [preset comparison](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/blob/6103ed8b511609658d00d0538cc7f0609cdb57da/src/slic3r/GUI/ParamsPanel.cpp),
[preset creation](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/blob/6103ed8b511609658d00d0538cc7f0609cdb57da/src/slic3r/GUI/CreatePresetsDialog.cpp) and the
[calibration menu](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/blob/6103ed8b511609658d00d0538cc7f0609cdb57da/src/slic3r/GUI/MainFrame.cpp).

## Slicing, preview and export

| # | Workflow | GTK status | Current behavior and limits |
| ---: | --- | --- | --- |
| 39 | Process multiple plates | Available | Slice All Plates, switch between cached results and export available jobs into a new Prints folder. Local edits preserve unaffected cached plates. Undo and redo clear caches. |
| 40 | Follow a slice | Partial | CLI progress, stages and cancellation are visible. Unchanged plate jobs are reusable. There is no incremental reuse of intermediate engine steps within an edited plate. |
| 41 | Inspect extrusion paths | Available | Color by feature, filament, speed, flow, width, height, extrusion time, temperature or fan. Filter features and slots. |
| 42 | Trace individual moves | Partial | Layer interval, single layer, extrusion slider, G-code line, XYZ, speed and flow. The slider follows extrusions. It skips non-extruding commands. |
| 43 | Diagnose travel and seams | Available | Toggle travel, retraction, unretraction, wipes and seam markers. Seam positions are inferred from outer-wall starts. |
| 44 | Change a print at a layer | Available | Insert pauses, a tool change from single-slot geometry, custom code or a template by height. Review commands and slice again. |
| 45 | Estimate time and waste | Partial | Time, weight, cost and changes when supplied. Extrusion times and filament lengths per feature and slot are estimates. Printer macros can consume additional material. |
| 46 | Inspect external G-code | Available | Separate read-only viewer for G-code and embedded jobs, extrusion-height inference, reload and path export as OBJ line segments. Firmware-specific commands can be opaque. |

Compare the [GTK result data](src/application/Slicing.hpp) and [external viewer](src/gnome/Viewer.cpp)
with the [upstream slicing process](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/blob/6103ed8b511609658d00d0538cc7f0609cdb57da/src/slic3r/GUI/BackgroundSlicingProcess.cpp),
[plate management](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/blob/6103ed8b511609658d00d0538cc7f0609cdb57da/src/slic3r/GUI/PartPlate.cpp), [preview](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/blob/6103ed8b511609658d00d0538cc7f0609cdb57da/src/slic3r/GUI/GCodeViewer.cpp)
and [layer actions](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/blob/6103ed8b511609658d00d0538cc7f0609cdb57da/src/slic3r/GUI/IMSlider.cpp).

## Connected printers and Anycubic services

Selecting a printer profile configures the local engine. The native
[LAN printing integration](docs/lan-printing.md) is separate. Service
availability in the original application varies by firmware and account.

| # | Workflow | GTK status | Current behavior and limits |
| ---: | --- | --- | --- |
| 47 | Sign in and pair | Missing | No account registration, login, network plugin setup or printer pairing. [Quick start][quick-start] and [Kobra 4 manual][manual]. |
| 48 | Connect over LAN | Experimental | Find Printers uses local SSDP discovery. Connect by IP… checks up to 16 private IPv4 addresses. The header selector lists each printer's name, address, model, state and temperatures when available. The selected printer updates live. Other results show their check time. LAN mode disconnects cloud services. [Kobra 4 LAN guide][lan]. |
| 49 | Send and monitor a job | Experimental | Preview → Print reviews the selected printer and sends the current slice to a matching [LAN model](docs/lan-printing.md) after review. Confirmation requires a complete transfer and matching active job. The header shows availability. Click progress in the bottom-right toolbar for job details and controls. The separate camera window supports native-resolution playback and fullscreen. GTK handles playback using the system’s GStreamer plugins for FLV and H.264. [Software 2.0][software]. |
| 50 | Match loaded filament | Experimental | Import PLA colors, review and recheck matching material and color on the first ACE, or select one external spool. Physical checks are still required. Printing from a second ACE is not supported. [Software 2.0][software]. |
| 51 | Manage hardware | Experimental | Use the bottom-right toolbar to open the camera, toggle the light or open Print Controls. Ctrl+Shift+P also opens Print Controls during a job. Pause, resume and stop require confirmation. No manual motion, heating, printer-side calibration or firmware updates. [Release notes][releases]. |
| 52 | Reuse files and jobs | Missing | Print History lists local starts only. Cloud and printer file management, reprinting from history and cross-device filament sync are absent. [Software 2.0][software]. |
| 53 | Browse an account | Missing | No embedded MakerOnline account, collections, likes or messages. [Kobra 4 manual][manual]. |
| 54 | Run a print farm | Missing | Check several addresses and choose one printer at a time. There is no fleet grouping, queue, job assignment or coordinated control. [Farm Mode guide][farm]. |

For other compatible printers, the wx source also includes
[print host configuration and connection tests](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/blob/6103ed8b511609658d00d0538cc7f0609cdb57da/src/slic3r/GUI/PhysicalPrinterDialog.cpp)
and an [upload queue](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/blob/6103ed8b511609658d00d0538cc7f0609cdb57da/src/slic3r/GUI/PrintHostDialogs.cpp). These are absent
in GTK. Support for a generic print host does not establish Kobra 4 compatibility.

## Desktop setup and help

| # | Workflow | GTK status | Current behavior and limits |
| ---: | --- | --- | --- |
| 55 | Install and update | Partial | CMake installs the GTK executable, MCP server, STEP helper, desktop entry, AppStream metadata, icon and translations. Installation and Updates compares the Anycubic engine versions in APT. System tools handle downloads. No plugin or independent profile updater. |
| 56 | Customize the interface | Partial | System styling, shortcuts, zoom, mouse buttons, perspective and language preferences. English plus partial German coverage. Other upstream translations need porting. |
| 57 | Get help and diagnose issues | Available | Help and Diagnostics lists a daily tip, first-print instructions, network availability and installed resources. Calibration gives per-test guidance. Preferences opens the configuration folder. LAN queries are explicit. |

Compare [GTK startup](src/gnome/Main.cpp) and the [window](src/gnome/Window.ui)
with [upstream preferences](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/blob/6103ed8b511609658d00d0538cc7f0609cdb57da/src/slic3r/GUI/Preferences.cpp) and the
[Help menu](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/blob/6103ed8b511609658d00d0538cc7f0609cdb57da/src/slic3r/GUI/MainFrame.cpp). See the [architecture guide](agents/gnome.md)
for implementation boundaries and tests.

[releases]: https://wiki.anycubic.com/en/software-and-app/new-page-anycubic-slicer-beta%28orca-version%29/anycubic-slicer-next-%28orca-version%29-update-record
[quick-start]: https://wiki.anycubic.com/en/software-and-app/new-page-anycubic-slicer-beta%28orca-version%29/anycubic-slicer-next-slicing-software-quick-start-guide
[sequence]: https://wiki.anycubic.com/en/software-and-app/new-page-anycubic-slicer-beta%28orca-version%29/filament-sequence
[kobra]: https://store.anycubic.com/products/kobra-4-3d-printer
[manual]: https://help.anycubic.com/k4/Kobra%204%20Combo%20%E7%94%A8%E6%88%B7%E6%89%8B%E5%86%8C-EN-20260407.pdf#page=17
[lan]: https://wiki.anycubic.com/en/fdm-3d-printer/kobra-4-combo/lan-connection-guide
[software]: https://store.anycubic.com/blogs/news/anycubic-software-2-0-new-printer-settings-across-slicer-app-printer
[farm]: https://wiki.anycubic.com/en/software-and-app/new-page-anycubic-slicer-beta%28orca-version%29/anycubic-slicer-next-farm-mode-quick-start-guide
