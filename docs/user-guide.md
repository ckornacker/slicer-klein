# User guide

This guide takes you from opening a model to exporting G-code, the list of
movements your printer follows. To send a job over your network, see
[LAN printing](lan-printing.md).

## From first model to G-code

1. **Print Setup** selects the printer, nozzle, filament and quality profile.
   Match the hardware before editing settings. Changing the machine resets
   the print setup. The app asks before discarding incompatible local options.
   Press **F9** to reveal the sidebar in a small window.
2. Choose **Open File…** on an empty plate or the folder button in **Prepare**
   to add STL, OBJ, AMF, SVG or STEP/STP models, including those in a ZIP file.
   STEP/STP requires the optional `slicer-klein-step` helper.
   You can also drop files on the window or choose **Try a Key Tag**.
   Open one 3MF project at a time. Use **Open Recent…** for previous files
   and crash recovery.
3. **Prepare** lets you drag a model to move it. Drag the background to
   orbit, right-drag to pan, scroll to zoom and double-click to fit. Click
   a model for numeric transforms. Ctrl-click adds to the selection.
   **Ctrl+R** rotates 90° counterclockwise about Z when viewed from above.
   Check the rotation readout on symmetric parts.
4. **Preview** slices a printable plate. If it is unavailable, read the banner
   and check placement and printability. The layer slider sets the last visible
   layer. Try **Single layer** with the top view. Open the layer menu to
   filter paths, trace individual extrusions, inspect estimates or add an
   action at that height. Review the new slice after changing an action.
5. Choose **Export G-code** (**Ctrl+E**) for USB. On a compatible printer
   you can also choose **Print…** (**Ctrl+P**) to [send the active plate
   over LAN](lan-printing.md). **Export → Sliced 3MF…** saves a `.gcode.3mf`
   package when available. Open previously sliced 3MF or G-code with
   **Inspect G-code or Sliced 3MF…**. This viewer leaves the editable project
   and its exportable job intact. Verify nozzle, bed, material, slot mapping
   and toolpaths before printing.

### Change the view of the plate

The lower-right **View Options** menu offers axis views, model labels and
draggable XYZ handles. Press **Home** to see the whole plate from a 45° angle.
Free orbit uses perspective by default. Choose **Top**, **Bottom**, **Front**,
**Back**, **Left** or **Right** for a straight-on view without perspective.
Drag the background to return to your preferred projection. Change the default
in **Preferences → 3D view → Perspective projection**.

**X** (red), **Y** (green) and **Z** (blue) mark the positive directions at the
printer's origin. Looking directly along an axis hides its letter. Grid lines
mark 10 mm intervals, with heavier lines every 50 mm. The plate's rim and
handle extend beyond the printable area.

The plate model and artwork come from the selected printer's installed
Anycubic profile. Prepare, Preview and the G-code viewer use the same
assets. If they are missing, the printer dimensions still determine the
grid and placement limits.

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
**Open File…** or **Open Recent…** inside the app.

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
   of its lowest point above the bed, in millimeters. **Drop to Bed** lowers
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

Before printing, review the first layer and the layer where each upper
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

## Add shapes, cut, combine and measure models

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
  **Edit Parts and Modifiers…** and **Separate Parts** are grayed out unless
  you select a single assembly on an unlocked plate.
- **Cut into Pieces…** splits one solid along X, Y or Z. Keep one or both
  halves, or choose **Equal slices** for 2–12 pieces of equal extent. A
  horizontal single cut can add one centered pin and socket. Check the fit
  with a test print. Review placement after cutting and move pieces to other
  plates if necessary. **Preview** generates the actual print layers.
- **Measure Distance** lets you click two points on any model surfaces,
  even on a locked plate. The dots mark the exact hits. The line shows their
  straight-line distance in millimeters. The banner shows the absolute X, Y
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

## Adjust models, plates, filament and output

- The upper-right **Model Tools** menu contains copies, orientation, mesh
  repair, paint and local print settings. **Geometry → Split Disconnected
  Shells** separates unconnected pieces that already exist in one mesh.
  **Models → Models on This Plate…** in the sidebar manages model names,
  selection and printability. To rename the active plate, choose **Models →
  Plate name**, enter a name and press **Enter**.
- For a repositionable hole, select the cutter, then Ctrl-click the body.
  Choose **Design → Assemble Models…** and set **Other models** to
  **Negative parts**.
- **Model Tools → Compare Model Settings…** lets you change a value across
  models and reset individual rows to the inherited setting. Use **Undo**
  to reverse the whole edit.
- Surface tools operate in Prepare. Choose a mark and click or drag.
  **Done** or **Escape** exits the tool. Marks cover whole mesh triangles.
  Use **Geometry → Refine Painting Mesh…** to split faces into smaller
  triangles. **Clean Mesh…** removes duplicate and degenerate faces.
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
  Slots…** sets spool colors and profiles. Slot 1 follows Print Setup.
  Assign other slots to models, parts or painted faces. Use only slots
  available on your printer and feeders, up to eight. The plate menu
  also sets filament order, flushing volumes and tower position. In **Filament
  Order**, set the first layer and use **+** for later ranges. Specify each
  active slot once, such as `2 1`. Clear a range’s order to remove it. Leave room
  for the tower and its brim. A successful slice cannot verify loaded spools.
- **Calibration…** creates three plates around a chosen value. Review the
  advice in the dialog and check the actual speed, flow and temperature in
  Preview. Print the tests separately and apply the best value in Advanced
  Settings. This operation does not tune printer firmware.
- **Output Settings…** supports filename placeholders and printer commands.
  Review every custom command before approving. Reopening a project clears
  approval. **Post-process a Copy…** runs a separately selected trusted local
  executable on a temporary G-code copy with your user permissions. Inspect
  the saved file before printing. The original slice and package stay intact.

## Project files, settings and recovery

**Save Project** writes an editable 3MF with version 3 metadata in
`Metadata/gnome-slicer.json`. It includes plates, model transforms, assembly
roles, slot assignments, overrides, curves, paint and layer actions. The
reader also accepts versions 1 and 2. Source paths for reload, processor paths,
command approvals and slice caches are excluded. Use **Replace Model…** to
reconnect a revised design after reopening.

Keep the original vendor project. External 3MF files open as copies.
Review plate placement, painted areas, part roles and settings. Some nested
assemblies and unsupported material assignments cannot be imported. Split triangles,
unsupported settings and foreign commands may be omitted. Generic 3MF and
STL are geometry exports. Use **Anycubic Project…** for supported vendor
metadata. Some plate-specific settings and actions require a native save.

The application uses `$XDG_CONFIG_HOME/slicer-klein` or
`~/.config/slicer-klein`. It stores print setups, recent paths, export
naming and interface preferences there. During idle periods an unsaved
project is backed up about every two minutes. After a crash use **Open
Recent… → Recovery copies** and save a separate project. Recovered copies stay
in the configuration folder until you delete them. **Preferences**
offers mouse options, the configuration folder and interface language.
German translation covers the main controls, menus and LAN dialogs. Restart
after changing language.

## Moving from the earlier GTK build

Slicer Klein reads the same editable 3MF projects, including their
`Metadata/gnome-slicer.json` entry. The app starts with a separate settings
directory. To reuse settings, close both apps and copy the old
`anycubic-gnome` directory to `slicer-klein` under the same XDG config root
before the first launch. If the destination already exists, back it up and
copy only the settings you want. Check saved printer addresses and print
setups before sending a job.
