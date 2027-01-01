<div align="center">

<img src="data/icons/hicolor/scalable/apps/io.github.ckornacker.SlicerKlein.svg" width="112" alt="">

# Slicer Klein

**A slicer for Anycubic 3D printers on Linux and macOS.**

![GTK 4 and libadwaita](https://img.shields.io/badge/GTK_4-libadwaita-4a86cf)
[![License: GPL-3.0-or-later](https://img.shields.io/badge/license-GPL--3.0--or--later-ff9634)](LICENSE.txt)

[Features](#features) ·
[Printers](#supported-printers) ·
[Installation](#installation) ·
[Usage](#usage) ·
[MCP integration](#mcp-integration-for-ai-agents) ·
[Development](#development)

<picture> <source media="(prefers-color-scheme: dark)"
srcset="docs/images/prepare-dark.png"> <img src="docs/images/prepare-light.png"
width="860" alt="Slicer Klein with a tablet stand on the build plate and the
print settings beside it"> </picture>

</div>

Open a model, arrange it on the plate and check each layer before printing.
You can also ask an AI agent to design or edit a part, either in its own
project or in a window you share with it.

> [!IMPORTANT]
> Slicer Klein needs **Anycubic Slicer Next** to slice models and load printer
> profiles.

> [!WARNING]
> This is experimental software and comes without any warranty. Faulty G-code
> can damage a printer, so check the preview before printing and don't leave the
> printer unattended.

## Features

- **Plates:** arrange models on several plates, with settings per plate, model
  or height range.
- **Modeling:** create basic shapes, emboss or engrave text, drill, cut, combine
  and measure.
- **Colors and supports:** assign filaments to models or paint them onto the
  surface, along with supports and seams.
- **Preview:** inspect toolpaths by feature, speed, flow or filament, and insert
  pauses or filament changes at a layer.
- **Files:** open STL, OBJ, AMF, SVG, STEP (Linux) and 3MF. Export G-code,
  sliced 3MF and STL. Projects are saved in a 3MF layout that Anycubic Slicer
  Next can open.
- **Network printing (experimental):** send a print and follow its progress.
  On Linux you can also watch the printer camera.
- **MCP server:** let AI agents work on private projects or in a shared window.

<img src="docs/images/design.png" width="860" alt="The Emboss or Engrave dialog with a preview of raised text on a blue key tag">

[Supported workflows and limits](docs/workflows.md) has the details, including
what is missing.

## Supported printers

| Printers | Slicing and export | Network printing |
| --- | --- | --- |
| Kobra 3, 3 V2, 3 Max, 3 Max V2, 4, S1, S1 Max, X | Yes | Experimental |
| Kobra 1, 1 Plus, 1 Max, 2, 2 Neo, 2 Pro, 2 Plus, 2 Max | Yes | No |

The test suite slices a model with every printer and nozzle profile.
[Network printing](docs/lan-printing.md) has been tested on real printers, but
behavior can differ between models and firmware versions, so prints should be
supervised.

## Installation

### Linux

The [releases page](https://github.com/ckornacker/slicer-klein/releases/latest)
has packages and an AppImage for 64-bit Intel and AMD computers.

1. Install [Anycubic Slicer Next](https://wiki.anycubic.com/en/software-and-app/new-page-anycubic-slicer-beta%28orca-version%29/anycubic-slicer-next-slicing-software-quick-start-guide)
   for Linux.
2. Download and install Slicer Klein:

   - **Ubuntu 26.04 or Debian testing:** install the `slicer-klein` package. For
     STEP import, install `slicer-klein-step` the same way.

     ```sh
     sudo apt install ./slicer-klein_*.deb
     ```

   - **Ubuntu 24.04:** use the AppImage, which contains all libraries.

     ```sh
     chmod +x Slicer_Klein-*.AppImage
     ./Slicer_Klein-*.AppImage
     ```

The [build guide](docs/building.md) covers other distributions and building from
source.

### macOS

The Mac version is experimental. It requires Apple silicon and does not
support STEP files or the printer camera.

1. Install [Anycubic Slicer Next](https://www.anycubic.com/slicerNextDownload)
   for Mac. Drag it to **Applications**.
2. Download the `.dmg` file from the
   [releases page](https://github.com/ckornacker/slicer-klein/releases/latest)
   and open it.
3. Drag **Slicer Klein** to **Applications** and open it from there. If asked,
   choose **Anycubic Slicer Next**.

If macOS says it can’t verify Slicer Klein, close the alert. Only continue if
you trust the download. Go to **System Settings → Privacy & Security**, scroll
down to Slicer Klein, click [**Open Anyway**](https://support.apple.com/en-us/102445)
([**Dennoch öffnen**](https://support.apple.com/de-de/102445)) and confirm.

To build the app yourself, see the [build guide](docs/building.md#build-on-macos).

## Usage

1. Open a model or drop it on the window. **Try a Key Tag** on the empty plate
   adds a sample.
2. Select the printer, nozzle, filament and print profile in **Print Setup**.
3. Switch to **Preview** to slice the plate and check the layers.
4. Save the result with **Export G-code** (**Ctrl+E** or **Command+E** on a Mac),
   or use **Print…** to send it to a supported printer.

<img src="docs/images/preview.png" width="860" alt="Preview of a sliced tablet stand, cut open halfway up to show walls, infill and solid surfaces">

The [user guide](docs/user-guide.md) covers all tools and settings.

## MCP integration for AI agents

The app includes `slicer-klein-mcp`, a local [Model Context Protocol](https://modelcontextprotocol.io)
server. It lets an agent create, measure and slice models and inspect the
layers. You can open and edit the resulting projects in Slicer Klein.

| Use case | Example request |
| --- | --- |
| Design a part | "Make a 100 × 60 mm tray, 25 mm high, with 2 mm walls and the word SCREWS in raised letters on the front." |
| Adapt a download | "Scale stand.stl to 80 %, add a 5 mm cable hole and cut it in half." |
| Check a model | "Check stand.stl for mesh errors, lay it on its largest flat side and show me the first layer." |
| Compare settings | "Slice this with 15, 25 and 40 % infill and compare print time and filament use." |
| Calibrate a filament | "Set up three plates to test nozzle temperatures from 200 to 220 °C." |
| Fill a plate | "Fill the plate in my open window with copies of the selected model." |

The tray from the first example, made with the server's tools:

<img src="docs/images/agent.png" width="860" alt="A tray with the raised word SCREWS on its front, open in Slicer Klein">

In your agent’s settings, add a local MCP server and use the command for
your system.

- On **Linux**, use `/usr/bin/slicer-klein-mcp` or the AppImage with the
  option `--mcp`.
- On **macOS**, use `/Applications/Slicer Klein.app/Contents/MacOS/slicer-klein-mcp`.

Add `--root <folder>` to let the agent read and write files in that folder.

Open windows are private until **Agent Sharing** is turned on. Editing, file
access and printing are granted separately for each connection. Prints have to
be confirmed in the app, unless a single start without confirmation has been
allowed.

The [MCP guide](docs/mcp.md) covers client configuration, permissions and
printing.

## Development

Slicer Klein is written in C++17 with GTK 4 and libadwaita. With the
dependencies from the [build guide](docs/building.md) installed, build and run
it on Linux with:

```sh
cmake --preset gnome
cmake --build --preset gnome --parallel 3
build-gnome/bin/slicer-klein
```

The code layout, conventions and tests are described in [AGENTS.md](AGENTS.md).
The tests don't need a printer.

## License

Slicer Klein is free software under the [GNU General Public License, version 3
or later](LICENSE.txt). [LICENSES](LICENSES) holds the licenses of bundled and
linked components.

This is an independent project, not affiliated with or endorsed by Anycubic.
