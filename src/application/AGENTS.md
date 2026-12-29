# Project model, files and slicing

This directory builds `slicer_application`, the library behind the desktop
app, the MCP server and the tests. The server runs without a display, so the
code may use GLib, GIO, Pango and Cairo, but not GTK.

## From an edit to G-code

1. A caller copies `History::project` and changes the copy.
2. `prepare_edit` validates it. `commit_edit` stores it as one undo step and
   drops the cached slices whose input changed, as `Project::same_slice`
   decides. The app and the MCP server both go through these two functions.
3. `SlicePlan` takes a snapshot, runs on a worker thread and publishes on the
   thread that owns the document. `publish` refuses the result if the document
   has changed in the meantime.
4. `slice` in `Slicing.cpp` writes models and profiles to a private directory,
   runs the engine there and reads back its G-code.

`History::generation` grows with every commit, undo, redo and open.
`document_id` changes only on open. Undo and redo clear all cached slices.

## Units, indices and shared meshes

- Lengths are millimeters, angles are degrees. `Part::position` is the XY
  center and the bottom Z.
- Facets and volumes count from 0, filament slots from 1. Slot 0 in a volume
  means "same as the part".
- Undo steps share meshes, and `same_slice` compares mesh pointers. Build a new
  mesh for every change. Editing vertices in place would alter the undo history
  and keep an outdated slice.
- `Part::facets` holds paint by triangle index and `Part::volumes` holds
  consecutive triangle ranges. An operation that changes the triangles must
  remap both. If it can't keep the paint, return the part without `facets`.
  `Window::mesh_job` then asks the user before applying it. `Draft::apply` has
  no such check, so add a warning for the client there.
- `Part::facets` is copied into each of up to 64 undo steps, so a large painted
  model can take a lot of memory. If real projects run into this, share the
  paint between steps like the mesh.

## Add a stored field

A new field in `Project`, `Plate` or `Part` touches several places, and
nothing warns you about a missing one:

- `Project::same_slice`, if it affects the print. Otherwise the app exports a
  slice that ignores the change.
- `Profiles::validate`.
- The reader and the writer in `ProjectFile.cpp`. Projects saved before the field
  existed must still open, so give it a default when it is absent.
- A save and reopen test in `tests/WorkspaceTests.cpp`.

Whatever `validate` accepts must also load again, or users save projects they
can't reopen. `Part::check_transform` and `Part::check_volumes` run on both
sides for this reason.

## The 3MF format

Saved projects use the 3MF layout of Anycubic Slicer Next and Bambu Studio, so
that those programs can open them with plates and settings:

| File in the 3MF | Content |
| --- | --- |
| `3D/3dmodel.model` | Meshes and placement. Painting is stored on the triangles with the attribute names those programs use. |
| `Metadata/project_settings.config` | Printer, process, filaments, colors, global settings and tower positions |
| `Metadata/model_settings.config` | Plates, models, parts and their settings |
| `Metadata/custom_gcode_per_layer.xml` | Pauses, filament changes and approved layer code |
| `Metadata/slicer-klein.json` | What the other files can't hold: the active plate, plate names, further settings and purge volumes per plate, exact rotation, scale and position, and all custom commands |

- `different_settings_to_system` lists the settings the user has changed.
  Overrides are restored from that list and not by comparing with the installed
  preset, which may have changed since.
- Commands that are not approved belong only in `slicer-klein.json`. Another
  program would run them without asking. The vendor file then contains the
  printer's stock commands. Leaving a command out is not safe either, because
  the vendor program replaces a missing start sequence with a generic one.
- If plate count, model IDs or placement no longer match `slicer-klein.json`,
  another program has changed the file. It is then imported like any foreign
  project.
- `plater_name` stays empty because the vendor command line crashes on plate
  names.
- The engine can't slice models stacked on each other as separate objects. The
  engine input and **Anycubic Project…** merge them, saved projects don't.

`mcp-project` loads a saved project into the engine, exports it again and
compares the result.

## Files from other people

- Treat an imported project as untrusted. Take only known profile IDs and
  values that the normal controls would accept. Custom printer commands need
  the user's approval again after every open, so never read
  `commands_approved` from a file.
- Keep the size limits on archive entries when you add one to the reader.
- Write files the user chose through `AtomicFile` or
  `g_file_set_contents_full`, which keep the old version if writing fails.
  `write_stl` is for scratch files only.
- Show file names through `display_name`. Linux file names can contain bytes
  that are not valid UTF-8, and GTK can't display those.

## Starting other programs

Use `system_launcher` from `Process.hpp` for programs of the system, such as the
engine. In the AppImage it removes the settings that point to the bundled
libraries, which would break those programs. Find our own helpers and data
through `program_directory`, because `/proc/self/exe` is the bundled loader
there.

## Profiles and the engine

- Profile names and setting keys are identifiers. Translate the label next to
  them and store the original.
- Every printer in the installed catalog is supported. Read bed size,
  temperatures and features from its profile and don't write code for the model
  you happen to test with. `gnome-kobra` slices with all of them.
- If a selected profile is missing, report it. A similar printer or nozzle can
  have other temperatures and limits, so it is no substitute.
- Before you expose a setting, check its unit, range, scope and default in the
  installed profiles, and whether it is one value or a list. Then slice with it
  and look for the value in the G-code. A correct profile file does not prove
  that the engine used it.
- [docs/engine.md](../../docs/engine.md) lists the engine behavior that the code
  works around. Read it before changing the command line or the generated 3MF.
