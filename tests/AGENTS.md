# Tests

| Change | Suites | Needs |
| --- | --- | --- |
| Project model, geometry, files, G-code parser | `gnome-workspace` | nothing |
| Profiles, engine command line, generated 3MF | `gnome-kobra` | engine |
| LAN protocol and validation | `gnome-lan` | nothing |
| LAN transfer, controls, camera transport | `gnome-lan-print` | free ports 9883, 18088 and 18910 |
| General UI, slicing from the window | `gnome-ui` | engine, display |
| Opening files, several windows | `gnome-open` | engine, display |
| Closing during work, error dialogs, text shortcuts | `gnome-lifecycle` | engine, display |
| Design dialogs, measuring, cutting | `gnome-design` | engine, display |
| Build plate, camera, grid | `gnome-plate` | engine, display |
| Printer selection and review | `gnome-printers` | engine, display |
| Printer toolbar, connection loss | `gnome-monitor-ui` | engine, display |
| First launch, reopening a model and native menus on macOS | `gnome-first-launch`, `gnome-first-launch-de`, `gnome-menus` | display |
| Camera unavailable | `gnome-monitor-no-video` | display |
| Camera window | `gnome-monitor` | display. Linux also needs the engine and [video plugins](../docs/lan-printing.md#video-plugins) |
| Mac camera decoder and malformed streams, including in the relocated app | `gnome-smoke`, `tests/MacBundle.sh` | macOS, display |
| Translations | `gnome-locale` | engine, display, the `de_DE.UTF-8` or `en_US.UTF-8` locale |
| MCP protocol, window socket | `mcp-stdio`, `gnome-mcp-ipc` | nothing |
| MCP editing and slicing | `mcp-project` | engine |
| MCP in a shared window | `gnome-mcp`, `gnome-mcp-print` | engine, display |
| Desktop entry, AppStream metadata | `data-desktop`, `data-metainfo` | `desktop-file-validate`, `appstreamcli` |

"Engine" means Anycubic Slicer Next with its profiles, in the default location
or set through `ANYCUBIC_ENGINE` and `ANYCUBIC_PROFILES`. The two `data-` tests
exist only if CMake finds their tools. The others report a missing engine or
display as skipped. On Linux without a GTK video player the monitor tests
check the disabled camera instead. On macOS, `gnome-monitor` uses the mock
slicer and requires native playback. `gnome-monitor-no-video` forces playback
off on both platforms.

## Running UI tests

`scripts/test-gnome-wayland.sh [build directory] [test name pattern]` starts a
private Weston session with its own configuration, so tests don't touch your
settings or desktop.

```sh
# All suites whose name starts with gnome-, with screenshots
SLICER_SCREENSHOTS=build-gnome/screenshots bash scripts/test-gnome-wayland.sh

# A narrow window
WIDTH=480 HEIGHT=670 SLICER_SCREENSHOTS=build-gnome/compact \
  bash scripts/test-gnome-wayland.sh build-gnome '^gnome-(ui|open|monitor-ui|design|locale|mcp)$'

# One group of cases without CTest, leaving out those that need the engine
build-gnome/tests/gnome_tests '[design]~[installed]'
```

Look at the screenshots after a visual change. Most tests check state, not
appearance.

UI tests in one session run one after another because Weston shows only the
front window. You can start the script several times with different patterns.
Run `gnome-lan-print` only once at a time, since its ports are fixed. The UI
tests wait for fixed times and can fail on a busy machine, so repeat a failure
alone before you look for a bug. Leaving fullscreen in the camera window can
only be checked in a normal desktop session.

## Writing tests

- Use small meshes and check numbers: dimensions, volume, open edges,
  triangle order, paint and settings that must survive.
- Test printer views with `MockPrinter`, which lives in memory. You can publish
  reports, drop the connection and delay replies. `gnome-lan-print` uses the
  real client against a simulated printer from `LanPrintTests.py`.
- Never put the address of a real printer into a test.
- `gnome_ui_tests` is one program for all UI suites. `tests/CMakeLists.txt`
  selects the part to run with a `SLICER_TEST_…` variable.

`tests/data/camera.flv` contains generated color bars. To recreate it:

```sh
gst-launch-1.0 -q videotestsrc pattern=smpte-rp-219 num-buffers=30 \
  ! video/x-raw,format=I420,width=1280,height=720,framerate=10/1 \
  ! openh264enc ! h264parse ! flvmux streamable=true \
  ! filesink location=tests/data/camera.flv
```
