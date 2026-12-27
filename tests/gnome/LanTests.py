"""Offline unit tests. No connection or discovery is performed."""

import asyncio
import importlib.util
import pathlib
import sys
from unittest.mock import AsyncMock, patch

spec = importlib.util.spec_from_file_location("lan", pathlib.Path(__file__).parents[2] / "src/application/lan.py")
lan = importlib.util.module_from_spec(spec)
spec.loader.exec_module(lan)

assert lan.addresses("192.168.0.1,10.0.0.2 192.168.0.1") == ["192.168.0.1", "10.0.0.2"]
for invalid in ("", "host", "127.0.0.1", "169.254.169.254", "8.8.8.8", "1.2.3.4:42"):
    try:
        lan.addresses(invalid)
    except ValueError:
        continue
    raise AssertionError(invalid)

try:
    from anycubic_lan import AceBox, AceSlot, Job, PrinterState, Temperatures
except ImportError:
    sys.exit(77)

state = PrinterState(printer_name="Lab", printer_state="busy", firmware_version="1",
                     file_upload_url="secret", camera_url="secret",
                     job=Job(task_id=-1, filename="cup", progress=42, remain_time=12, current_layer=5),
                     temperatures=Temperatures(bed=60, nozzle=210),
                     ace_boxes=(AceBox(id=1, slots=(AceSlot(index=0, material="PLA", color=(255, 0, 3)),
                                                   AceSlot(index=1, edit_status=2))),))
report = lan.snapshot("10.0.0.1", "Kobra 4", state)
assert report["status"] == "printing"
assert report["metrics"] == dict(progress=42, minutes=12, layer=5, bed=60, nozzle=210)
assert report["slots"] == [dict(index=0, box=1, material="PLA", color="#FF0003")]
assert "secret" not in repr(report)
with patch.object(lan, "query", AsyncMock(side_effect=RuntimeError("secret"))):
    assert asyncio.run(lan.collect("10.0.0.2", None)) == dict(address="10.0.0.2", status="unavailable")
