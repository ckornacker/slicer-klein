#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""A single, deterministic slice. The executable's name selects the failure mode."""
import json
import os
from pathlib import Path
import sys
import xml.etree.ElementTree as ET
import zipfile

mode = Path(sys.argv[0]).name
if "SLICER_TEST_BUNDLE" in os.environ:
    assert os.environ["XDG_DATA_DIRS"] == "/usr/share"
    assert not {"GSETTINGS_SCHEMA_DIR", "GIO_MODULE_DIR", "GDK_PIXBUF_MODULE_FILE", "FONTCONFIG_FILE"} & os.environ.keys()
if "--debug" in sys.argv:
    print("default_status_callback: percent=42, message=Test slice, message_type=0", flush=True)
assert Path("data").is_dir()
model = "part-1.stl"
if sys.argv[-1] == "input.3mf":
    with zipfile.ZipFile("input.3mf") as project:
        model = ET.fromstring(project.read("Metadata/model_settings.config")).find("object/metadata[@key='name']").get("value")
else:
    assert Path(model).is_file()
assert sys.argv[sys.argv.index("--export-3mf") + 1] == "job.3mf"
assert sys.argv[sys.argv.index("--load-settings") + 1] == "machine.json;process.json"
ids = [json.loads(Path(kind + ".json").read_text())["name"] for kind in ("machine", "process", "filament")]
nozzle = "0.8" if mode == "wrong-nozzle" else "0.4"
code = (f"M83\nG1 X1 Y2 Z0.2\nG1 X5 F1200 E1\n; nozzle_diameter = {nozzle}\n"
        f"; printer_settings_id = {ids[0]}\n; print_settings_id = {ids[1]}\n"
        f'; filament_settings_id = "{ids[2]}"\n')
Path("plate_1.gcode").write_text(code)
if mode != "missing-package":
    with zipfile.ZipFile("job.3mf", "w") as archive:
        # The engine names this entry after the model and puts it before the G-code.
        archive.writestr(f"3D/Objects/{model}_1.model", "<model/>")
        archive.writestr("Metadata/plate_1.gcode", code + ("G1 X3\n" if mode == "mismatch" else ""))
        if mode == "duplicate":
            archive.writestr("Metadata/plate_1.gcode", code + "G1 X3\n")
if mode == "failed":
    sys.exit(1)
if mode == "incomplete":
    Path("result.json").write_text(json.dumps({"return_code": 0, "sliced_plates": [{}]}))
if mode == "corrupt":
    Path("result.json").write_text("{")
if mode in ("Test Engine", "rejected"):
    Path("result.json").write_text(json.dumps({
        "return_code": int(mode == "rejected"),
        "sliced_plates": [{"warning_message": "test warning"}],
    }))
