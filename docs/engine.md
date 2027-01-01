# Anycubic engine and profiles

Slicer Klein runs Anycubic Slicer Next from the command line and uses its
printer, filament and print profiles.

On Linux the default engine is `/usr/bin/AnycubicSlicerNext` and the profiles are in
`/usr/share/AnycubicSlicerNext/resources/profiles/Anycubic`. Set
`ANYCUBIC_ENGINE` and `ANYCUBIC_PROFILES` to use another installation.

On [macOS](building.md#build-on-macos), Slicer Klein finds the program and
profiles inside the Anycubic Slicer Next app.

## Missing warnings on a Mac

Anycubic Slicer Next sometimes finishes without saving its report
(`result.json`). On a Mac, Slicer Klein can still show the preview if
Anycubic Slicer Next finished successfully, the G-code matches the selected
settings and the 3MF file contains the same G-code. Slicer Klein warns that
the report is missing and blocks unattended printing.

On Linux, a missing report stops the slice. An unreadable report stops it on
both systems.

## Test coverage

The `gnome-kobra` test slices a model with every printer and nozzle profile in
the installed bundle and checks the G-code.

A profile describes a configuration. It can't tell which nozzle, plate or
filament is in the printer. The tests check the G-code, and only a real print
shows whether the part comes out right.

## Command line behavior

- With more than one filament, `--load-filaments` assigns every tool to slot 1
  and disables the prime tower. The option is left out for those jobs, and the
  generated 3MF carries the filament settings.
- A 3MF with a nonempty `plater_name` crashes the import. The name stays empty
  in the vendor metadata. Slicer Klein stores plate names in its own file.
- Transform matrices in the 3MF must not end with a space.
- The engine puts every object on the bed. Models stacked on each other are
  merged for slicing and for **Anycubic Project…**. **Save Project** keeps
  them separate at their original heights.
- Orientation and arrangement are switched off, because the plate should print
  as the user laid it out.
- The G-code counts tools from 0, so slot 8 appears as `T7`.
- After a crash the engine often leaves no message. Look at how the process
  ended as well as at its output.

## Profile behavior

- Default settings can point to a different printer. A machine profile can name
  the default process of another model, for example. `Profiles.cpp` looks for
  the equivalent made for the selected printer.
- Temperatures and fan speeds can have a separate value per nozzle material,
  with the suffix `_BRASS` or `_HS`. `nozzle_type` in the machine profile
  decides which one applies. A profile can mix general and nozzle-specific
  values, so each setting is resolved separately.
- `single_extruder_multi_material` doesn't prove that a printer can change
  filament by itself. Some profiles set it and have no change script, or only a
  pause for a manual change. Look for a tool selection in
  `change_filament_gcode`.
- Profiles identify a printer by name, but the network protocol uses a number.
  [Models.hpp](../src/application/lan/Models.hpp) connects the two. Only
  [printing over the network](lan-printing.md) needs it.

## Checking a new version

The engine and the profile bundle have separate version numbers. This prints
both and the number of entries, and lists profile files that are missing.

```sh
python3 - "${ANYCUBIC_PROFILES:-/usr/share/AnycubicSlicerNext/resources/profiles/Anycubic}" <<'PY'
import json, pathlib, sys
profiles = pathlib.Path(sys.argv[1]).absolute()
bundle = json.loads(profiles.with_suffix(".json").read_text())
print("bundle", bundle["version"])
for key in ("machine_model_list", "machine_list", "filament_list", "process_list"):
    missing = [e["sub_path"] for e in bundle[key] if not (profiles / e["sub_path"]).is_file()]
    print(key, len(bundle[key]), "missing", missing)
print("engine", (profiles.parents[1] / "build-version.txt").read_text().strip())
PY
```

Then run the tests that use the engine, and update this page if its notes no
longer hold.

```sh
ctest --preset gnome -R '^(gnome-kobra|mcp-project)$'
```
