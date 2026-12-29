# Build and install from source

At runtime Slicer Klein needs Anycubic Slicer Next for Linux, which supplies
the slicing executable, printer presets and matching plate artwork.
The [engine notes](engine.md) describe how Slicer Klein uses it.

## Required tools and libraries

- Build tools: CMake 3.23+, Make, pkg-config, gettext and a C++17 compiler
  with floating point `from_chars`
- Interface: GTK 4.14+, libadwaita 1.8+, GLib 2.78+ with GIO Unix and GLib
  tools, epoxy and Pango/Cairo
- Files and STEP import: libarchive, libxml2, Gmsh headers and shared library
- LAN printing: libsoup 3, libmosquitto 2 and OpenSSL 3

Tests use Python 3 and the OpenSSL command-line tool, and the UI tests run in
Weston. The camera test also uses the [video playback dependencies](lan-printing.md#video-plugins).
The default build uses bundled Eigen, NanoSVG, JSON and Catch2 headers.
CMake fetches the Manifold and cxxmcp source archives from their upstream
GitHub tags and verifies their SHA-256 checksums. The `FetchContent_Declare`
calls in `src/application/CMakeLists.txt` and `src/mcp/CMakeLists.txt` set the
versions.
At runtime, use the Adwaita icon theme and a driver with desktop OpenGL 3.3.

## Build and run with the CMake preset

```sh
cmake --preset gnome
cmake --build --preset gnome --parallel 3
build-gnome/bin/slicer-klein
```

Append file paths to the launch command to open them. To omit tests,
configure with `-DBUILD_TESTING=OFF`. To build without Gmsh and STEP import,
pass `-DKLEIN_STEP=OFF`. The `debug` preset builds in `build-debug`.

## Use system libraries, build offline or bundle Gmsh

For distribution libraries, pass `-DKLEIN_USE_SYSTEM_DEPS=ON`. This requires
Eigen, NanoSVG and nlohmann JSON 3.11+ with their CMake packages. MCP
also uses the installed tl::expected and shares the application's JSON
headers. Tests use Catch2 3. The [Debian build](#build-a-debian-package)
selects this configuration and lists the packages in [debian/control](../debian/control).

For an offline build, unpack those two archives and pass
`-DFETCHCONTENT_SOURCE_DIR_MANIFOLD=/path/to/manifold` and
`-DFETCHCONTENT_SOURCE_DIR_CXXMCP=/path/to/cxxmcp` at configure time.
For an external Gmsh SDK, set `-DCMAKE_PREFIX_PATH=/path/to/sdk` to its
prefix containing `include/gmsh.h` and `lib/libgmsh.so`. Use
`-DGNOME_BUNDLE_GMSH=ON` to install a private copy of that library with the
STEP helper. The default installation
expects the system MQTT client library (`libmosquitto1` on Ubuntu). For a
local SDK with no system copy, use `-DGNOME_BUNDLE_MOSQUITTO=ON` to install
the library privately alongside Gmsh.

## Install to your home directory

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
installed. The build also needs `squashfs-tools`, `libglib2.0-dev-bin` and the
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
