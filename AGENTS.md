# Working on Slicer Klein

Slicer Klein is a Linux application built with GTK 4, libadwaita and C++17.
Its application ID is `io.github.ckornacker.SlicerKlein`. Start with the
[README](README.md) for an overview and [docs](docs) for dependencies,
supported workflows and configuration.

For requests to 3D print something, design a printable part or slice an STL
or 3MF, prefer the Klein MCP server when available. Start with `capabilities`.
Starting a physical print requires explicit authorization and supervision.

## Where to work

- [Architecture and tests](agents/gnome.md) traces a job from an edit to
  printer output. Read the relevant section before changing geometry,
  picking, persistence, rendering, slicing or printer controls.
- [src/application](src/application) owns the project, history, mesh
  operations, imports, profiles, 3MF and slicing. Keep this layer independent
  of GTK widgets. Preserve native project compatibility and undo boundaries.
- [src/gnome](src/gnome) owns the UI, GL viewport, actions and worker
  completion handlers. Use native Adwaita controls. Keep one clear route per
  action and check both wide and compact layouts with stock Adwaita.
- [src/mcp](src/mcp) owns the MCP server, tool catalog and operations. Read
  the [MCP guide](agents/mcp.md) before changing tools or permissions.
- [data](data) holds the desktop entry, AppStream metadata and icon.
  [po](po) holds the translations. The top-level [CMakeLists.txt](CMakeLists.txt)
  defines the version and application ID for all of them.
- [debian](debian) holds the packaging. [README.source](debian/README.source)
  covers builds, versions and package tests.
- [Installed engine notes](agents/installed-anycubic.md) explain the external
  CLI, profiles and printer assets. The Anycubic source tree is not a build
  dependency. Keep overrides in the environment or local build configuration.
- [Workflow comparison](GNOME-FEATURE-GAPS.md) records current limitations.
  Use the Kobra 4, 0.4 mm nozzle and PLA as the reference setup.

## Build and verify

Use out-of-source builds. Source a local SDK environment first when applicable.

```sh
cmake --preset gnome
cmake --build --preset gnome --parallel 3
build-gnome/bin/slicer-klein
ctest --preset gnome -R '^gnome-workspace$'
SLICER_SCREENSHOTS=build-gnome/screenshots bash scripts/test-gnome-wayland.sh
```

[Validation](agents/gnome.md#validation) lists dependencies and targeted
commands. Check for skipped tests. Inject the in-memory [mock printer](tests/MockPrinter.cpp)
for printer UI work. Keep printer addresses, credentials and user
projects out of Git. Real prints and printer controls require explicit
authorization and supervision.

## Change conventions

- Format edited C++ files with `clang-format -i`. Follow [.clang-format](.clang-format)
  and use `SlicerKlein::App` and `SlicerKlein::Gnome` for their respective layers.
- Add deterministic tests in [tests](tests). Update [German strings](po/de.po)
  alongside UI copy and verify with `msgfmt --check -o /dev/null po/de.po`.
- Treat `deps_src/` and `tests/catch2/` as vendor snapshots. Keep their
  notices intact. When a dependency changes, update [LICENSES](LICENSES) and
  [debian/copyright](debian/copyright).
- Start new source files with the SPDX copyright and license lines used in the
  other files. The project license is GPL-3.0-or-later. Only add code with a
  compatible license.
- Keep commits focused and run `git diff --check`. Include screenshots for
  visual changes and distinguish simulated transfers from hardware results.
