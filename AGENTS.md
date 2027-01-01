# Slicer Klein

Slicer Klein is a Linux desktop slicer for Anycubic 3D printers, written in
C++17 with GTK 4 and libadwaita. It has no slicing engine of its own. It runs
the command line of Anycubic Slicer Next, which users install separately, and
reads that program's printer profiles. `slicer-klein-mcp` offers the same
modeling and slicing functions to AI agents over the Model Context
Protocol (MCP).

To design, slice or print a part instead of changing the code, use the Slicer
Klein MCP server if it is connected and start with its `capabilities` tool.
[docs/mcp.md](docs/mcp.md) covers the setup.

## Build, run and test

[docs/building.md](docs/building.md) lists the packages you need.

```sh
cmake --preset gnome
cmake --build --preset gnome --parallel 3
build-gnome/bin/slicer-klein

# Seconds. Needs no display, printer or slicing engine.
ctest --preset gnome -R '^(gnome-workspace|gnome-lan|gnome-mcp-ipc|mcp-stdio)$'

# One UI test in a headless Wayland session. Needs Weston and the engine.
bash scripts/test-gnome-wayland.sh build-gnome '^gnome-design$'

clang-format -i path/to/changed.cpp
msgfmt --check -o /dev/null po/de.po
```

The table in [tests/AGENTS.md](tests/AGENTS.md) shows which suite covers your
change. Tests that lack the engine or a display are skipped and CTest still
exits with success, so read the summary and report what did not run.
clang-format releases can differ in their output. Leave reformatted lines out of
a change if they have nothing to do with it.

## Where the code lives

Directories marked with * have their own `AGENTS.md`. Read it before you
change files there, if your tool has not loaded it already.

| Path | Contents |
| --- | --- |
| `src/application` * | Project model, undo, geometry, import, 3MF files, profiles, slicing. No GTK. |
| `src/application/lan` * | Printer discovery, status, print transfer and camera. This code can start a print. |
| `src/gnome` * | Windows, dialogs, the 3D view and the printer views. |
| `src/mcp` * | The MCP server and its tool catalog. |
| `tests` * | Test programs, the simulated printers and fixtures. |
| `po`, `data` | Translations, desktop entry, AppStream metadata, icon, start scripts of the AppImage. |
| `debian` | Packaging, explained in [README.source](debian/README.source). |
| `docs` | User documentation. [engine.md](docs/engine.md) records how the Anycubic command line and profiles behave, [workflows.md](docs/workflows.md) what is supported and what is missing. |

## Add a model operation

An operation usually has to work in the app and over MCP, and the two share
everything below the user interface.

1. Write the geometry in `src/application/Geometry.cpp` as a function that
   takes a `Part` and returns a new one, and test it in
   `tests/WorkspaceTests.cpp`.
2. Register `action("name", …)` in `src/gnome/Editor.cpp` and call the function
   through `mesh_job`, which takes and returns a list of parts. Set the
   action's availability in `Window::sync_editor` and add one menu entry in
   `src/gnome/Window.ui`.
3. Add the schema to `operations()` in `src/mcp/Catalog.cpp` and a branch to
   `Draft::apply` in `src/mcp/Commands.cpp`. Cover it in `edit_coverage` in
   `tests/McpTests.py`, which fails for an operation it has not exercised.
4. Add the action name to the `typed` list in `tests/McpWindow.hpp`. The
   `gnome-mcp` test fails for a window action that is neither listed there nor
   offered to clients through `desktop_request`.
5. Translate new text in `po/de.po`.

## Conventions

- Wrap user-visible text in `_()` and add the German translation. List a new
  source file with messages in `po/POTFILES.in`, or CMake stops with an error.
  The `update-po` target rewrites the order of the whole catalog, so commit
  its result separately.
- Start new source files with the two SPDX lines used in the other files. The
  project is GPL-3.0-or-later and can only take code with a compatible license.
- Use distribution packages on Linux and Homebrew on macOS. Pin any source
  downloads by revision and SHA-256. When dependencies change, update
  `debian/control`, `Brewfile`, `LICENSES` and `debian/copyright` as needed.
- Documentation describes the program as it is now, without project history.
  Exact versions and counts go stale, so name the file or command that has the
  current value.
- A release changes `project(VERSION)` in `CMakeLists.txt`, the first entry in
  `debian/changelog` and the newest `<release>` in the AppStream metadata.
  `debian/build-packages` stops if they differ. Pushing the tag `v<version>`
  on `main` builds the packages and the AppImage and publishes a GitHub release.
- Run `git diff --check` before a commit and keep each commit to one topic.
  Show screenshots for visual changes.

## Printers and private data

- Never contact a real printer without the user's explicit permission. That
  includes searching the network. Someone has to be at the printer when a print
  starts, because it heats up and moves immediately. The tests only use
  simulated printers.
- Report results from a real printer separately from simulated ones.
- Keep printer addresses, credentials and people's project files out of Git.
  Set the paths of a custom engine through the `ANYCUBIC_ENGINE` and
  `ANYCUBIC_PROFILES` environment variables. Local build options belong in
  `CMakeUserPresets.json`, which Git ignores.
