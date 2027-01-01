# Build and install from source

At runtime Slicer Klein needs Anycubic Slicer Next for your platform. It supplies
the slicing executable, printer presets and matching plate artwork.
The [engine notes](engine.md) describe how Slicer Klein uses it.
See [Build on macOS](#build-on-macos) for the experimental Mac build.

## Required tools and libraries

- Build tools: CMake 3.23+, Make, pkg-config, gettext and a C++17 compiler
- Interface: GTK 4.14+, libadwaita 1.8+, GLib 2.78+ with GIO Unix and GLib
  tools, epoxy and Pango/Cairo
- Files: libarchive and libxml2. STEP import on Linux also needs Gmsh headers and its shared library.
- LAN printing: libsoup 3, libmosquitto 2 and OpenSSL 3 or newer

Tests use Python 3 and the OpenSSL command-line tool, and Linux UI tests run
in Weston. The camera test also uses the [video playback dependencies](lan-printing.md#video-plugins).
The default build uses bundled Eigen, NanoSVG, JSON and Catch2 headers.
CMake fetches the Manifold and cxxmcp source archives from their upstream
GitHub tags and verifies their SHA-256 checksums. The `FetchContent_Declare`
calls in `src/application/CMakeLists.txt` and `src/mcp/CMakeLists.txt` set the
versions.
At runtime, use the Adwaita icon theme and a driver with desktop OpenGL 3.3.

## Build on macOS

The experimental macOS build includes the [MCP server](mcp.md), GTK and its
libraries, icon themes and translations in `Slicer Klein.app`. The app runs
without Homebrew. To build it, install [Homebrew](https://brew.sh/) and the
Xcode Command Line Tools, then run these commands from the checkout.

```sh
brew bundle install --no-upgrade
cmake --preset macos
cmake --build --preset macos --parallel 3
```

Open `build-macos/bin/Slicer Klein.app` or drag it to Applications. The app
has an ad hoc signature for testing. Until it is signed with a Developer ID
and notarized by Apple, macOS may block downloaded copies.

Install Anycubic Slicer Next separately as `/Applications/AnycubicSlicerNext.app`
or `/Applications/Anycubic Slicer Next.app`. If Slicer Klein cannot find it,
choose the app in the setup window. Slicer Klein and its MCP server remember
this choice. Choose only a copy you trust.

To override the saved location, run the executable from Terminal.
`ANYCUBIC_ENGINE` accepts an app or its
executable. Set `ANYCUBIC_PROFILES` only if you need to specify a different
location for the matching profiles.

```sh
export ANYCUBIC_ENGINE="$HOME/Applications/AnycubicSlicerNext.app"
"build-macos/bin/Slicer Klein.app/Contents/MacOS/Slicer Klein"
```

- STEP and STP import are disabled. Convert those parts before opening a
  ZIP containing them. A mixed archive fails as a whole.
- The engine may omit `result.json`, its job status and warning report.
  Klein then requires a successful exit, matching settings in the G-code
  and identical G-code in the sliced 3MF. Review the preview before printing.
  Unattended starts are blocked for these slices. A malformed report fails
  the job. Linux still requires the report.
- Homebrew's GTK 4 build disables GStreamer playback. Expect the printer
  camera to be unavailable with that build. The LAN client works independently
  of video playback.

The transfer test uses `127.0.0.2` to check that a second client cannot
download a print. On a Mac without that address on `lo0`, the test reports
that it omitted this check. The macOS workflow adds the address on the runner.

The first two checks use a test engine, temporary files and loopback sockets.
The smoke test needs a graphical session and checks the OpenGL viewport and
slice preview. The bundle test creates `build-macos/Slicer-Klein-arm64.dmg`,
copies the app out of the disk image and checks its signature, server and
GTK modules. The last command uses your installed engine and profiles. Check
for skips when the display or vendor installation is missing.

```sh
ctest --preset macos -R '^gnome-(workspace|engine|smoke|menus|first-launch|monitor-no-video|lan|lan-print|mcp-ipc)$|^mcp-(stdio|files)$'
bash tests/MacBundle.sh build-macos
ctest --preset macos -R '^gnome-(kobra|open|locale)$|^mcp-project$'
```

The release workflow builds the DMG from the same commit as the Linux
packages. It adds the version to the filename and includes the DMG in
`SHA256SUMS`.

## Build and run on Linux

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
