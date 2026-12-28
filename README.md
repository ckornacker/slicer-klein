<div align="center">

<img src="data/icons/hicolor/scalable/apps/io.github.ckornacker.SlicerKlein.svg" width="112" alt="">

# Slicer Klein

**A simple GNOME slicer for Anycubic 3D printers. Describe a part in plain text and your AI assistant models it.**

![Version 0.6.0](https://img.shields.io/badge/version-0.6.0-1b65b5)
![GTK 4 and libadwaita](https://img.shields.io/badge/GTK_4-libadwaita-4a86cf)
[![License: GPL-3.0-or-later](https://img.shields.io/badge/license-GPL--3.0--or--later-ff9634)](LICENSE.txt)

[Model with AI](#describe-a-part-and-let-ai-model-it) ·
[Print a download](#print-a-model-you-downloaded) ·
[Install](#install-on-ubuntu-2604) ·
[User guide](docs/user-guide.md) ·
[Contribute](#work-on-the-code)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/prepare-dark.png">
  <img src="docs/images/prepare-light.png" width="860" alt="Slicer Klein with a tablet stand on the build plate and the print settings beside it">
</picture>

</div>

Slicer Klein is a Linux app that prepares 3D models for Anycubic printers. It
aims to be simpler and less cluttered than a full desktop slicer. An AI
assistant can create or change models for you from plain text instructions.

A slicer cuts a model into thin layers and writes the printer's instructions,
called G-code. Every model you design or download has to go through a slicer
before you can print it.

> [!IMPORTANT]
> Slicer Klein needs the program and printer profiles of **Anycubic Slicer Next
> for Linux**. Install that package first. Slicer Klein runs its slicing engine
> in the background. Without the profiles you see only an error message.

## Describe a part and let AI model it

Connect an AI assistant to Slicer Klein and tell it what you need:

> Make a 100 × 60 mm tray, 25 mm high, with 2 mm walls. Put the word SCREWS in
> raised letters on the front.

<img src="docs/images/agent.png" width="860" alt="The finished tray with the raised word SCREWS on its front, open in Slicer Klein">

A script made this example with the two operations an assistant would use: an
open tray and raised text on one side. The result is an ordinary project. You
can edit it by hand or ask for another change.

- **Create and change models.** The assistant can add shapes and lettering, cut
  holes, join and split parts, scale, arrange and paint.
- **Check the result.** It gets rendered images and exact dimensions, slices the
  model and inspects single layers.
- **Work next to you.** It can use its own private project or a window that you
  share. In a shared window it sees your changes.
- **Wait for your approval.** A window stays private until you turn on **Agent
  Sharing**. You approve each connection and grant editing, files and printing
  separately. You confirm every print yourself unless you allow a single
  unattended start.

The connection uses the [Model Context Protocol](https://modelcontextprotocol.io)
(MCP). To use Codex, [install Slicer Klein](#install-on-ubuntu-2604) and add the
server to `~/.codex/config.toml`. Replace the example path with an existing
folder. In a private project, the assistant can open and save files only there.

```toml
[mcp_servers.klein]
command = "/usr/bin/slicer-klein-mcp"
args = ["--root", "/home/you/3d-models"]
env_vars = ["XDG_RUNTIME_DIR"]
```

Other assistants must support local MCP servers and protocol version 2026-07-28.
The server runs on your computer, but your assistant may send project data to
its provider. The [MCP guide](agents/mcp.md) explains the setup, permissions and
operations.

## Print a model you downloaded

1. Open the STL, 3MF, OBJ or ZIP file, or drop it on the window.
2. In **Print Setup**, choose your printer, nozzle and filament. The default
   **Print profile** is a good start.
3. Choose **Preview** to slice the model. Check that the first layer touches the
   plate and that overhanging parts have support.
4. Choose **Export G-code** or press **Ctrl+E**. If the blue button says
   **Print…**, as it does for the Kobra 4, export with the down arrow icon in
   the header. Take the file to the printer on a USB drive.

If parts of the model hang in the air, turn on **Generate support** in **Print
Setup**. If the model lies on the wrong side, open the **Model Tools** menu at
the top right of the 3D view and choose **Orientation → Place Face on Bed**.

<img src="docs/images/preview.png" width="860" alt="Preview of a sliced tablet stand, cut open halfway up to show walls, infill and solid surfaces">

The preview shows the paths that the printer will follow. Move the slider to
look inside. The bottom bar shows the estimated time and filament weight.

## Change a model by hand

You can make small changes without a CAD program or an assistant. Add lettering,
drill holes, cut a large model into pieces or join several into one. For a first
project, choose **Try a Key Tag** on an empty plate.

<img src="docs/images/design.png" width="860" alt="The Emboss or Engrave dialog previews the raised text Kobra 4 on a blue key tag">

Projects can have several plates, colors and settings for individual parts.
You can paint support, seams and filament colors onto the surface. The
[user guide](docs/user-guide.md) explains each tool.

## Supported printers and experimental features

Version 0.6.0 is the first numbered release. The table shows what works, what is
experimental and what is not supported.

| Task | Status |
| --- | --- |
| Slice for the Kobra 1, 2, 3, 4, S1 and X families | The tests slice a model with each of the 39 printer and nozzle profiles in Anycubic Slicer Next 2.0.0.7. The Kobra 4 with a 0.4 mm nozzle and PLA is the reference. |
| Export for USB | G-code and sliced 3MF |
| [Print over your network](docs/lan-printing.md) | Experimental, for the Kobra 3, 3 V2, 3 Max, 3 Max V2, 4, S1, S1 Max and X. Tested with simulated printers only. Stay with the printer. |
| Printers from other manufacturers | Not supported |

The [comparison with Anycubic Slicer Next](GNOME-FEATURE-GAPS.md) covers 57
groups of tasks and shows what is still missing.

## Install on Ubuntu 26.04

There is no ready-made package yet. First install the required
[Anycubic Slicer Next](https://wiki.anycubic.com/en/software-and-app/new-page-anycubic-slicer-beta%28orca-version%29/anycubic-slicer-next-slicing-software-quick-start-guide)
for Linux. Then download the source code, build the Slicer Klein package and
install it:

```sh
sudo apt install build-essential ca-certificates curl git
git clone https://github.com/ckornacker/slicer-klein.git
cd slicer-klein
sudo apt build-dep .
debian/build-packages
sudo apt install ./build-deb/slicer-klein_*.deb
```

To import STEP files, also install the `slicer-klein-step` package from
`build-deb`. [Building from source](docs/building.md) covers other
distributions, offline builds and all options.

## Work on the code

The application is written in C++17 with GTK 4 and libadwaita. The project
model, geometry and slicing code don't depend on GTK. You need GTK 4.14,
libadwaita 1.8 and CMake 3.23 or newer. The [build guide](docs/building.md)
lists the other dependencies.

```sh
cmake --preset gnome
cmake --build --preset gnome --parallel 3
build-gnome/bin/slicer-klein
```

- [Architecture and tests](agents/gnome.md) names the owner of each piece of
  state, useful breakpoints and two worked examples.
- [MCP server](agents/mcp.md) documents the tools, permissions and protocol for
  AI assistants.
- [Engine notes](agents/installed-anycubic.md) describe the external slicing
  engine and its profiles.
- [Repository conventions](AGENTS.md) cover formatting, tests and translations.

The tests use simulated printers. They never contact real printers or your local
network.

## License

Slicer Klein is free software under the [GNU General Public License, version 3
or later](LICENSE.txt). [LICENSES](LICENSES) holds the licenses of bundled and
linked components.
