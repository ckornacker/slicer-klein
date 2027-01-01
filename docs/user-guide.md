# User guide

This guide covers preparing, modeling and slicing in the app. See
[LAN printing](lan-printing.md) for network printing and the
[MCP guide](mcp.md) for AI agents.

On a Mac, use **Command** in place of **Ctrl** for shortcuts and for selecting
several models.

## Quick start

1. Choose **Open File…** on the empty plate or the folder button in **Prepare**.
   Dropping files on the window works too. **Try a Key Tag** adds a sample.
2. Select the printer, nozzle, filament and quality profile in **Print Setup**.
   They have to match the hardware. Changing the printer resets the print
   setup. In a small window, **F9** shows the sidebar.
3. Position the models in **Prepare**.
4. Switch to **Preview** to slice the plate. If Preview is unavailable, the
   banner shows the reason, for example a model outside the plate.
5. Check the first layer, supports and filament changes with the layer slider.
6. Save the file with **Export G-code** (**Ctrl+E**). **Print…** (**Ctrl+P**)
   sends the plate to a supported printer.

## Opening files

Slicer Klein opens STL, OBJ, AMF, SVG and 3MF files, including models inside
ZIP files. On Linux, the optional `slicer-klein-step` package adds STEP
import. On a Mac, convert STEP files to STL first. **Open Recent…** lists
previous files and recovery copies.

3MF projects open one at a time. Projects from other programs open as copies,
and some of their content can be lost: nested assemblies, some material
assignments, split triangles, unsupported settings and custom commands. Check
placement, painting and settings afterwards, and keep the original file.

**Inspect G-code or Sliced 3MF…** shows files that are already sliced, without
changing the current project.

### Opening from the file manager

Open a 3MF or STL file from Finder, Files or the command line to start a new
project. Each 3MF gets its own window. STL files opened together share a plate.
If Slicer Klein is already running, it asks whether to create a **New Project**
or **Add to Current Project**. Adding keeps the current print setup and
ignores printer commands and layer actions in the file.

On Linux, choose Slicer Klein under **Open With** in Files and enable
**Always use for this file type**. These commands do the same for 3MF and STL.

```sh
gio mime model/3mf io.github.ckornacker.SlicerKlein.desktop
gio mime model/stl io.github.ckornacker.SlicerKlein.desktop
```

## 3D view

| Action | Control |
| --- | --- |
| Orbit | Drag the background |
| Pan | Drag with the right button |
| Zoom | Scroll |
| Fit | Double-click |
| Show the whole plate | **Home** |
| Select several models | Ctrl-click |

**View Options** at the lower right has views along each axis, model labels and
move handles. Views along an axis have no perspective until the view is turned
again. The default projection is set in **Preferences → 3D view → Perspective
projection**.

The red, green and blue lines are the X, Y and Z axes and start at the printer's
origin. Grid lines are 10 mm apart, with a heavier line every 50 mm. The rim and
handle of the plate are outside the printable area.

## Positioning models

Drag a model to move it, or select it and enter values under **Models →
Transform**. **Center X** and **Center Y** refer to the middle of the model and
**Bottom Z** to its lowest point. With several models selected, the fields refer
to the last one.

- **Ctrl+R** rotates the selection by 90° around Z.
- **Drop to Bed** lowers the selection without moving it sideways.
- **View Options → XYZ Move Handles** adds handles for moving along one axis.
- **Model Tools → Orientation → Place Face on Bed** turns the clicked face down.
- **Arrange** spreads the models over the plate and keeps stacks together.

### Stacking models

1. Select the upper model and choose **Models → Transform → Place on Model…**.
2. Choose the **Base model**. The upper model is centered over its highest
   point. **Pick Face** selects another horizontal surface, such as the floor of
   a tray.
3. Adjust the offsets and choose **Place**.

The models stay separate. After moving or resizing the base, select both or
place the upper model again. **Design → Assemble Models…** joins them
permanently and keeps the parts editable. Models with height settings or
modifiers can't be stacked.

The app checks for collisions and models without contact. It can't judge every
overhang, bridge or thin wall, so check the layer where the upper model starts
in **Preview** and turn on **Generate support** where needed.

## Modeling

The **Design** menu at the upper left of the 3D view contains the modeling
tools. Their dialogs show a preview in which new surfaces are dark blue. The
color is not printed. **Apply** adds the change to the project as one undo step,
and closing the dialog discards it.

### Example: key tag

1. Choose **Try a Key Tag** on an empty plate. The tag measures 60 × 18 × 3 mm
   and has a 5 mm hole. For other sizes, use **Create a Model → Add Shape…** and
   select **Key tag**.
2. Select the tag and choose **Design → Emboss or Engrave…**. Enter a text such
   as `Garage`, a letter height of 7 mm and a thickness of 1 mm.
3. Under **Placement**, set the horizontal offset to 5 mm to keep clear of the
   hole, and choose **Apply**.
4. Switch to **Preview**. The top layer is at 4 mm. Check that the hole is open
   below 3 mm and that the letters are complete above it. If strokes are
   missing, use a shorter text, a bolder style or larger letters.

### Shapes, holes and text

- **Add Shape…** creates boxes, rounded blocks, cylinders, tubes, hexagons,
  slots, trays, key tags, spheres and cones. **Join to model** attaches the
  shape to the selected model.
- **Hole or Pocket…** cuts through the model or, with **Cut a pocket**, to a
  given depth. Hexagons are measured across the flats.
- **Emboss or Engrave…** puts text on a model. **Freestanding Text…** creates
  separate letters.

**Placement** offers the six sides of the model. For slopes and recesses, choose
**Pick Face** and click a flat area. The click sets the center, and offsets and
rotation start from there. **Shrink to fit** only considers the outer
dimensions, so check the edges on irregular faces.

### Combining and assembling

**Combine Models…** merges the selected solids into one. The base provides the
filament and settings.

| Option | Result |
| --- | --- |
| **Join solids** | One body from touching or overlapping models |
| **Subtract from base** | The base without the other shapes |
| **Keep overlap** | The volume that the models share |
| **Group as one mesh** | One mesh, also for models that don't touch |

**Assemble Models…** keeps the parts separate, so each can have its own material
and settings. **Edit Parts and Modifiers…** moves single parts, and **Separate
Parts** splits the assembly again. Both need one selected assembly on an
unlocked plate.

For a hole that can be moved later, select the cutter, then Ctrl-click the body.
Choose **Assemble Models…** and set **Other models** to **Negative parts**.

### Cutting

**Cut into Pieces…** cuts along X, Y or Z and keeps one or both halves. **Equal
slices** makes 2 to 12 pieces of the same size. A single horizontal cut can add
a pin and socket in the center. Print a small test to check the fit.

**Model Tools → Geometry → Split Disconnected Shells** separates pieces of a
mesh that are not connected.

### Measuring

**Measure Distance** shows the distance between two clicked points and the
difference in X, Y and Z. Another click starts a new measurement. **Done** or
**Escape** ends it. Measurements are not saved.

### Limits

- The tools need closed solids. Separate assemblies before changing their
  geometry.
- Changing the geometry can remove painting, so paint last.
- Projects store the finished shape, not the individual steps. Save a copy to
  return to an earlier version.

## Painting and mesh tools

**Model Tools** contains painting for supports, seams, fuzzy skin and filament
colors. Choose a mark and click or drag on the model. **Done** or **Escape**
ends painting. Marks always cover whole triangles, and **Geometry → Refine
Painting Mesh…** makes the triangles smaller. Support and fuzzy skin also depend
on the print settings.

**Clean Mesh…** removes duplicate and degenerate faces.

## Plates

**Plate Options** at the bottom locks, duplicates, arranges, reorders and
configures plates. A plate is renamed under **Models → Plate name**, and
**Models → Models on This Plate…** lists its models with their names and whether
they are printed.

**Slice All Plates** slices every plate that has models, and **Export → All
Sliced Plates…** saves the results in a new `Prints` folder. Results stay in
memory until something that affects them changes. Undo, redo and reopening a
project clear them.

## Print settings

- **Ctrl+F** opens the advanced settings, which can be searched by name or by
  key, such as `wall_loops`.
- **Print Setups** saves named setups and the default for new projects.
- **Model Tools** has settings for single models and height ranges. **Compare
  Model Settings…** shows one setting across all models.

### Filament slots

Printers with automatic filament changes can use up to eight slots with
compatible PLA profiles. **Filament Slots…** sets their colors and profiles, and
slot 1 follows the print setup. Slots can be assigned to models, parts or
painted faces.

The plate menu contains the filament order, flushing volumes and the position of
the tower. In **Filament Order**, every range must list each active slot once,
for example `2 1`. Leave enough space for the tower and its brim. The app can't
check which spools are loaded when it slices.

### Calibration

**Calibration…** creates three plates around a chosen value, for example for
temperature or flow. Print them separately and enter the best value in the
advanced settings. The printer's firmware is not changed.

## Preview and output

The layer slider sets the last visible layer, and **Single layer** hides the
ones below. The layer menu filters paths, steps through single extrusions, shows
estimates and adds actions such as a pause or a filament change. The plate has
to be sliced again after adding an action.

- **Export G-code** and **Export → Sliced 3MF…** save the current plate.
- **Output Settings…** sets file name patterns and custom printer commands.
  Commands have to be approved before slicing, and again after reopening the
  project.
- **Post-process a Copy…** runs a program on a copy of the G-code. The program
  has the same rights as the user account, so only use trusted ones and check
  the result before printing.

## Saving, settings and recovery

**Save Project** writes a 3MF file with all plates, models, settings, painting
and layer actions. Slicing results and the paths of the original models are not
included. **Replace Model…** loads a new version of a model after reopening.

Saved projects use the same layout as Anycubic Slicer Next and Bambu Studio. Two
things differ when a project is opened there:

- Plate names, purge volumes and some settings per plate are missing.
- Custom printer commands and layer code are only included if they were approved
  in **Output Settings…** before saving. They have to be approved again after
  reopening in Slicer Klein.

Models stacked on each other can't be sliced there as separate models.
**Export → Anycubic Project…** merges each stack for this purpose.

A project that was changed in another program opens as a copy. Generic 3MF and
STL contain only the geometry.

About every two minutes, the app checks for unsaved changes while idle.
It writes a recovery copy only if the project has changed since the last
backup or the copy is missing.
After a crash, the copies are under **Open Recent… → Recovery copies**. They
stay there until they are deleted.

Settings are stored in `~/.config/slicer-klein`, or in
`$XDG_CONFIG_HOME/slicer-klein` if that variable is set. **Preferences** opens
the folder and sets the mouse buttons and the language. A new language applies
after a restart. The German translation is incomplete.
