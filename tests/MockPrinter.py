"""Non-networking helper installed beside the UI test binary only."""
import base64
import json
import os
from pathlib import Path
import sys

folder = Path(os.environ["XDG_CONFIG_HOME"])
req = json.loads(sys.stdin.buffer.readline())
op = req["op"]
host = "192.168.10.42"
report = dict(address=host, device="mock-device", kobra=True, status="idle", task="", name="Studio",
              model="Anycubic Kobra 4", firmware="1.2.1.3", job="", camera=True,
              metrics=dict(nozzle=26, bed=24), slots=[
                  dict(box=0, index=2, material="PLA", color="#F2754E"),
                  dict(box=0, index=3, material="PETG", color="#127ABC")])


def update_status():
    previous = (folder / "control").read_text() if (folder / "control").exists() else ""
    if previous != "stop" and (folder / "sent.gcode").exists():
        report.update(status="paused" if previous == "pause" else "printing", task="mock-task", job="Plate123.gcode",
                      metrics=dict(nozzle=210, bed=60, progress=35, minutes=23, layer=70, total=200))


if op in ("check", "find"):
    update_status()
    if op == "check":
        assert req["addresses"] == host
    reports = [report]
    if op == "find":
        reports.append(dict(address="192.168.10.43", status="unavailable", reason="cloud"))
    print(json.dumps({"reports": reports}))
else:
    assert req["address"] == host and req["device"] == report["device"]
    if op == "start":
        body = sys.stdin.buffer.read()
        assert len(body) == req["size"] and b"; printer_model = Anycubic Kobra 4" in body
        assert req["targets"] == report["slots"][:1]
        assert req["paints"][0]["material_type"] == "PLA"
        (folder / "sent.gcode").write_bytes(body)
        print('{"transfer":100}', flush=True)
    if op in ("pause", "resume", "stop"):
        assert req["task"] == "mock-task"
        (folder / "control").write_text(op)
    update_status()
    print(json.dumps(report), flush=True)
    if op == "watch":
        for line in sys.stdin.buffer:
            if line.strip() == b"camera":
                frame = base64.b64encode(bytes((20, 72, 147)) * (640 * 360)).decode()
                print(json.dumps({"frame": frame}), flush=True)
            elif line.strip() == b"close":
                print(json.dumps(report), flush=True)
