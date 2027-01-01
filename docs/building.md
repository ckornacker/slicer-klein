# Build and install from source

To run Slicer Klein, install [Anycubic Slicer Next](https://www.anycubic.com/slicerNextDownload)
for your computer. It slices the models and supplies the [printer profiles](engine.md)
and build plate images.

Build instructions for [macOS](#build-on-macos) and [Linux](#build-and-run-on-linux)
are below.

## Required tools and libraries

- Build tools: CMake 3.28+, Make, pkg-config, gettext and a C++17 compiler
- Interface: GTK 4.14+, libadwaita 1.8+, GLib 2.78+ with GIO Unix and GLib
  tools, epoxy and Pango/Cairo
- Models and settings: Eigen, NanoSVG, Manifold and nlohmann JSON 3.11+
- MCP server: cxxmcp and tl::expected. The app and server share the installed JSON headers.
- Files: libarchive and libxml2. STEP import on Linux also needs Gmsh headers and its shared library.
- LAN printing: libsoup 3, libmosquitto 2 and OpenSSL 3 or newer

Tests use Catch2 3, Python 3 and the OpenSSL command-line tool. Linux UI tests run
in Weston. The camera test also uses the [video playback dependencies](lan-printing.md#video-plugins).
CMake verifies the SHA-256 checksum of each source archive it downloads.
The `FetchContent_Declare` calls in the CMake files specify the revisions.

At runtime, use the Adwaita icon theme and a driver with desktop OpenGL 3.3.

## Build on macOS

The [Mac download](../README.md#macos) runs without Homebrew. The app includes
the [MCP server](mcp.md), GTK, libraries, icons and translations.

To build it yourself, install [Homebrew](https://brew.sh/) and the Xcode
Command Line Tools. Run these commands in the Slicer Klein folder. Homebrew
installs the packages in [Brewfile](../Brewfile). CMake fetches Manifold,
NanoSVG and, when MCP is enabled, cxxmcp.

```sh
brew bundle install --no-upgrade
cmake --preset macos
cmake --build --preset macos --parallel 3
```

Open `build-macos/bin/Slicer Klein.app` or drag it to **Applications**.

Slicer Klein looks for `AnycubicSlicerNext.app` or `Anycubic Slicer Next.app`
in **Applications**. If the app is somewhere else, choose it when Slicer
Klein first opens. Slicer Klein and its MCP server remember that choice.
Only choose a copy you trust.

To try a different copy without changing the saved location, start Slicer
Klein from Terminal. Set `ANYCUBIC_ENGINE` to the path of the app or the
program inside it. Set `ANYCUBIC_PROFILES` only if the matching profiles are
in a separate folder.

```sh
export ANYCUBIC_ENGINE="$HOME/Applications/AnycubicSlicerNext.app"
"build-macos/bin/Slicer Klein.app/Contents/MacOS/Slicer Klein"
```

- Convert STEP and STP files to STL before opening them on a Mac. If a ZIP
  contains a STEP or STP file, Slicer Klein can’t open the ZIP.
- If Anycubic Slicer Next leaves out its [report](engine.md#missing-warnings-on-a-mac),
  Slicer Klein shows a warning and blocks unattended printing. Check the
  preview before printing.

The printer camera uses macOS VideoToolbox for H.264 playback. It needs no
additional video plugins.

The transfer test checks that a second computer can’t download the print
file. It simulates that computer using `127.0.0.2`. If the address is missing
from `lo0`, the test skips just that check and says so. GitHub Actions adds
the address before running the test.

Run the tests from Terminal so the windows can open. The first two commands
use a simulated slicer. The second creates `build-macos/Slicer-Klein-arm64.dmg`,
copies the app from it and checks the signature, MCP server, GTK modules
and camera playback with a generated video clip.
The last command uses the installed copy of Anycubic Slicer Next. Check the
results for skipped tests.

```sh
ctest --preset macos -R '^gnome-(workspace|engine|smoke|menus|first-launch(-de)?|monitor(-no-video)?|lan|lan-print|mcp-ipc)$|^mcp-(stdio|files)$'
bash tests/MacBundle.sh build-macos
ctest --preset macos -R '^gnome-(kobra|open|locale)$|^mcp-project$'
```

The release workflow builds the DMG from the same commit as the Linux
packages. It adds the version to the filename and includes the DMG in
`SHA256SUMS`.

## Build and run on Linux

Install the development packages for your distribution. On Ubuntu 26.04,
enable Universe and run `sudo apt build-dep .` from the checkout to install
the packages in [debian/control](../debian/control). CMake fetches
Manifold and, when MCP is enabled, cxxmcp.

```sh
cmake --preset gnome
cmake --build --preset gnome --parallel 3
build-gnome/bin/slicer-klein
```

Append file paths to the launch command to open them. To omit tests,
configure with `-DBUILD_TESTING=OFF`. To build without Gmsh and STEP import,
pass `-DKLEIN_STEP=OFF`. The `debug` preset builds in `build-debug`.

## Build offline or bundle Gmsh

For offline builds, unpack the source archives that CMake would download.
Pass the corresponding options at configure time.

- `-DFETCHCONTENT_SOURCE_DIR_MANIFOLD=/path/to/manifold` for the geometry library
- `-DFETCHCONTENT_SOURCE_DIR_CXXMCP=/path/to/cxxmcp` for the MCP server
- `-DFETCHCONTENT_SOURCE_DIR_NANOSVG=/path/to/nanosvg` for the Homebrew build

For an external Gmsh SDK, set `-DCMAKE_PREFIX_PATH=/path/to/sdk` to its
prefix containing `include/gmsh.h` and `lib/libgmsh.so`. Use
`-DGNOME_BUNDLE_GMSH=ON` to install a private copy of that library with the
STEP helper. The default installation
expects the system MQTT client library (`libmosquitto1` on Ubuntu). For a
local SDK with no system copy, use `-DGNOME_BUNDLE_MOSQUITTO=ON` to install
the library privately alongside Gmsh.

## Install to your home directory on Linux

```sh
cmake --install build-gnome --prefix "$HOME/.local"
update-desktop-database "$HOME/.local/share/applications"
```

For STEP import, keep `slicer-klein-step` beside `slicer-klein`. The desktop
launcher uses the ID `io.github.ckornacker.SlicerKlein` and expects the
installation’s bin directory on `PATH`. For a different trusted engine
installation, override both defaults with paths from that installation.

```sh
export ANYCUBIC_ENGINE=/usr/bin/AnycubicSlicerNext
export ANYCUBIC_PROFILES=/usr/share/AnycubicSlicerNext/resources/profiles/Anycubic
```

## Build a Debian package

On Ubuntu 26.04, enable Universe and start in a Git checkout with a clean
shell so the compiler uses the distribution libraries. Run the build as
your usual user.

```sh
sudo apt update
sudo apt install build-essential ca-certificates curl git
sudo apt build-dep .
debian/build-packages
sudo apt install "./build-deb/slicer-klein_$(dpkg-parsechangelog -SVersion)_$(dpkg --print-architecture).deb"
```

The unsigned package includes the application, MCP server,
desktop integration, German translations and manual pages. Install
Anycubic Slicer Next separately for its engine and printer profiles.

For STEP and STP import, install the optional converter. This also handles
STEP models inside ZIP archives. The command keeps the Gmsh runtime libraries
and skips their recommended development packages and documentation.

```sh
sudo apt install --no-install-recommends "./build-deb/slicer-klein-step_$(dpkg-parsechangelog -SVersion)_$(dpkg --print-architecture).deb"
```

Both packages are built together, so building always requires the Gmsh headers.

## Build an AppImage

The AppImage contains all libraries of Ubuntu 26.04 that Slicer Klein needs, so
it also runs on Ubuntu 24.04. Build it on Ubuntu 26.04 with both packages
installed. The build also needs `squashfs-tools`, `libglib2.0-bin` and the
GStreamer plugins `gstreamer1.0-gl`, `-plugins-base`, `-plugins-good` and
`-plugins-bad`.

```sh
python3 scripts/build-appimage.py build-appimage/Slicer_Klein.AppImage build-deb/slicer-klein*_amd64.deb
```

Next to the AppImage, the script writes the list of bundled packages with their
versions and links to their source code. The list and all licenses are also
inside the AppImage. The script stops if a package has no license file or may
only be available under version 2 of the GPL.

Graphics drivers, the video decoder for the printer camera and Anycubic Slicer
Next are not included. The start scripts in `data/appimage` take them from the
system.

## Rebuild for another release

Rebuild for each target release. The same source package works with
standard Debian build tools on systems providing the versions in
[debian/control](../debian/control), including libadwaita 1.8 or newer.
See [debian/README.source](../debian/README.source) for offline builds,
`sbuild`, tests and the Ubuntu and Debian CI targets.
