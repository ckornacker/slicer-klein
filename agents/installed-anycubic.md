# What the Linux installation tells us

The official public source for **Anycubic Slicer Next** is
[ANYCUBIC-3D/AnycubicSlicerNext](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext).
Slicer Klein invokes the installed CLI and reads the matching resources.
The upstream comparison below uses [revision 6103ed8b5](https://github.com/ANYCUBIC-3D/AnycubicSlicerNext/tree/6103ed8b511609658d00d0538cc7f0609cdb57da)
from February 2, 2026.

The public `develop` and `feat/plugin` trees also contain
`src/slic3r/Anycubic/plugins/`, including update, downloader and home dialog
code. This helps locate the host side of plugin interactions. Neither tree
inspection nor exported Workbench entry points establish a complete API for
authenticated printer operations. Recheck upstream branches when investigating
a newer package.

## Versions and coverage

The Linux installation inspected on December 26, 2026 was Debian package
`anycubicslicernext` version `1:2.0.0.7`. Its resources report `2.0.0.7`,
build timestamp `20261126040754` and Anycubic profile bundle
`1.3.2611.15`. These identifiers describe three different things. I found
no public tag establishing the corresponding source revision. In particular,
a matching Git branch head does not establish a matching binary.

| Entries in the Anycubic manifest | Upstream source | Installed | Installed for Kobra 4 |
| --- | ---: | ---: | ---: |
| Printer models | 15 | 16 | 1 |
| Machine profiles | 19 | 40 | 4 |
| Filament profiles | 45 | 405 | 56 |
| Process profiles | 42 | 211 | 24 |

Counts include inheritance bases where listed. The 40 machine entries yield
39 selectable nozzle profiles across all 16 models. For Kobra 4 the machine, process
and filament files referenced by those entries were present. The upstream revision
contains no Kobra 4 entries. A filament profile is specific to its nozzle,
so 56 entries do not imply 56 distinct materials.

## Evidence by question

| Question | Reliable source | Limits |
| --- | --- | --- |
| What can we print? | Installed `profiles/Anycubic.json` and individual machine, filament and process files. Resolve inheritance and check exact compatibility. | Profiles describe a configuration. They cannot detect the physical nozzle, loaded spool, bed or installed ACE units. |
| What will the engine generate? | Isolated CLI jobs, report, G-code and sliced 3MF. [Integration tests](../tests/WorkspaceTests.cpp) check exact output properties. | Test results cover the selected jobs. Physical fit, temperatures, motion and print quality still require hardware. |
| How does the desktop frontend work? | The upstream application uses C++ wxWidgets. The installed ELF links GTK 3, WebKitGTK and JavaScriptCore. Inspect installed `web/`, shaders, images, localizations and calibration assets. | UI strings, web assets and libraries indicate possible workflows. They do not prove a feature is enabled on a particular model. |
| Can we implement Workbench from the package? | The package includes Workbench, MQTT, discovery and cloud libraries. [Anycubic's LAN guide](https://wiki.anycubic.com/en/fdm-3d-printer/kobra-4-combo/lan-connection-guide) describes the user workflow. | We have no verified public contract for pairing, transfers, camera or firmware. The installed executable is stripped. Library names alone cannot specify protocol semantics or server behavior. |

The [GTK LAN workflow](../README.md#local-network-printing) uses a
[native C++ service](../src/application/lan/PrinterService.hpp) based on community
[LAN protocol observations](https://github.com/Nino6689/anycubic-lan/blob/main/docs/PROTOCOL.md).
The GTK app uses the installed engine to generate the reviewed G-code and
the linked LAN library to transfer it. Simulation tests exercise this path. The
vendor Workbench and cloud APIs remain unverified.

One actionable discrepancy is the Kobra 4 **0.8 mm** default process referencing
a Kobra X. [Profiles.cpp](../src/application/Profiles.cpp) checks for an exact
compatible Kobra 4 equivalent. The 0.25 mm profile uses brass temperature
fields. The other three use hardened-steel fields. Each profile was sliced
against the installed binary with assertions on the resulting G-code.
Other profiles can mix generic and nozzle-specific temperature and fan keys.
The installed catalog tests check each effective field in the G-code footer.
For multicolor printing, look for a tool selection in the inherited filament
change script. The single-extruder multi-material flag alone is also set on
profiles with no script or only a manual M600 pause.

The installed model files use names. [LAN Mode](../src/application/lan/Models.hpp)
also requires a numeric hardware ID. See the [community model table](https://github.com/bloodf/kobracontrol/blob/main/docs/models.md)
and [Kobra 3 Max V2 ID report](https://github.com/Jupsi/OpenCubic/releases/tag/v1.0.3).
Keep the LAN mapping separate from the catalog used for slicing and export.

## Recheck after a package update

The GTK menu **Installation and Updates** reads the local APT index. It does
not refresh that index or install software. These commands inspect package
files without reading a user's configuration, job history or account data.

```sh
dpkg-query -W anycubicslicernext
apt-cache policy anycubicslicernext
root=/usr/share/AnycubicSlicerNext/resources
for item in build-version.txt build-timestamp.txt; do
    cat "$root/$item"
    printf '\n'
done
readelf -d /usr/bin/AnycubicSlicerNext | grep NEEDED
python3 - "$root" <<'PY'
import json
import pathlib
import sys
for root in sys.argv[1:]:
    profiles = pathlib.Path(root) / "profiles"
    manifest = json.loads((profiles / "Anycubic.json").read_text())
    print(root, manifest["version"])
    for key in ("machine_model_list", "machine_list", "filament_list", "process_list"):
        rows = manifest[key]
        missing = [x["sub_path"] for x in rows if not (profiles / "Anycubic" / x["sub_path"]).is_file()]
        print(key, len(rows), "missing", missing)
PY
ctest --preset gnome -R '^gnome-kobra$' --output-on-failure
```

See [GNOME validation](gnome.md#validation) for display and offline tests.
