"""Simulated firmware and isolated loopback downloads. Never discover or contact hardware."""
import asyncio
import base64
from contextlib import asynccontextmanager
from dataclasses import replace
import hashlib
import importlib.util
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
from types import SimpleNamespace
import sys
import unittest
from unittest.mock import AsyncMock, patch

try:
    import aiohttp
    from anycubic_lan import (AceBox, AceSlot, Job, PrinterState, ReportCode,
                              ReportKind, parse_message)
    from yarl import URL
except ImportError:
    sys.exit(77)

spec = importlib.util.spec_from_file_location("lan", Path(__file__).parents[1] / "src/application/lan.py")
lan = importlib.util.module_from_spec(spec)
spec.loader.exec_module(lan)

PAINTS = [dict(paint_index=0, paint_color=[255, 0, 3], material_type="PLA")]
MACHINE = "Anycubic Kobra 4 0.4 nozzle"
SLICE = (b"; HEADER_BLOCK_START\n; paint_info = " + json.dumps(PAINTS).encode()
         + b"\n; HEADER_BLOCK_END\n" + b"G1 X100 E0.2\n" * 28000
         + b"; printer_model = Anycubic Kobra 4\n; printer_settings_id = " + MACHINE.encode()
         + b"\n; nozzle_diameter = 0.4\n")
HOST = "192.168.10.42"


def mock_printer():
    state = PrinterState(printer_name="Lab", model="Anycubic Kobra 4", printer_state="free",
                         ace_boxes=(AceBox(id=0, slots=(
                             AceSlot(index=0, material="PLA", color=(125, 22, 33), edit_status=0),
                             AceSlot(index=1, material="PETG", color=(17, 44, 80), edit_status=1),
                             AceSlot(index=2, material="PLA", color=(255, 0, 3), edit_status=1),
                             AceSlot(index=3, material="PLA", color=(2, 0, 1), edit_status=2))),))
    info = SimpleNamespace(host=HOST, model_id=20028, discovery=SimpleNamespace(model_name="Kobra 4"),
                           serial="private serial", device_id="private id")
    client = SimpleNamespace(connection=info, is_connected=True, state=state,
                             send_command=AsyncMock(), query=AsyncMock())
    report = lan.report_for(client)
    request = dict(op="start", address=HOST, device=report["device"], paints=PAINTS,
                   targets=[report["slots"][-1]], machine=MACHINE, size=len(SLICE))
    return client, request


class PrintTests(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        self.client, self.request = mock_printer()

    def test_device_and_spool_recheck(self):
        client, req = self.client, self.request
        self.assertNotIn("private", json.dumps(lan.report_for(client)))
        mapped = lan.mapping(client, req, PAINTS)
        self.assertEqual(mapped["ams_box_mapping"], [dict(PAINTS[0], ams_index=2, ams_color=[255, 0, 3])])
        slots = lan.report_for(client)["slots"]
        self.assertEqual(len(slots), 3)
        two = [PAINTS[0], dict(PAINTS[0], paint_index=1)]
        for selected in ([slots[0], slots[0]], ["external", slots[2]], [slots[1], slots[0]],
                         [dict(slots[0], color="#111111"), slots[2]], [dict(slots[0], box=1), slots[2]]):
            with self.assertRaisesRegex(lan.Problem, "filament"):
                lan.mapping(client, dict(req, targets=selected), two)
        result = lan.mapping(client, dict(req, targets=[slots[2], slots[0]]), two)
        self.assertEqual([x["ams_index"] for x in result["ams_box_mapping"]], [2, 0])
        external = dict(req, targets=["external"])
        self.assertEqual(lan.mapping(client, external, PAINTS), {"use_ams": False, "ams_box_mapping": []})
        for holder in ({"loaded": 0}, {"type": "PETG"}):
            client.state = replace(client.state, external_filament_box=holder)
            with self.assertRaisesRegex(lan.Problem, "filament"):
                lan.mapping(client, external, PAINTS)
        for override in (dict(printer_state="busy"), dict(printer_state=None), dict(job=Job(task_id=-1)),
                         dict(job=Job(task_id=-1, pause=True)), dict(errors={"info": ReportCode("info", 12)}),
                         dict(model="Kobra 4 Max"), dict(ace_boxes=())):
            client.state = replace(mock_printer()[0].state, **override)
            with self.assertRaises(lan.Problem):
                lan.mapping(client, req, PAINTS)
        client.state = mock_printer()[0].state
        client.connection.model_id = 20030
        self.assertFalse(lan.report_for(client)["kobra"])
        client.connection.model_id = 20028
        client.connection.serial = "other"
        with self.assertRaisesRegex(lan.Problem, "changed"):
            lan.mapping(client, req, PAINTS)
        client.send_command.assert_not_called()

    def test_spool_checks_the_slice(self):
        for body in (SLICE[:-1], SLICE + b"X", SLICE.replace(b"Kobra 4", b"Kobra X"),
                     SLICE.replace(b"0.4", b"0.8"), SLICE.replace(b"PLA", b"ABS")):
            with self.assertRaisesRegex(lan.Problem, "slice"):
                lan.spool(io.BytesIO(body), io.BytesIO(), self.request)
        file = io.BytesIO()
        digest, paints = lan.spool(io.BytesIO(SLICE), file, self.request)
        self.assertEqual(digest, hashlib.md5(SLICE, usedforsecurity=False).hexdigest())
        self.assertEqual(file.getvalue(), SLICE)
        self.assertEqual(paints, PAINTS)

    def test_network_boundaries(self):
        self.assertTrue(lan.candidate(b"", (HOST, 1900)))
        self.assertTrue(lan.candidate(b"ST: ac:3dprinter:", (HOST, 1900)))
        for peer, data in [((HOST, 1901), b""), ((HOST, 1900), b"television"), (("8.8.8.8", 1900), b"")]:
            self.assertFalse(lan.candidate(data, peer))
        session = lan.PrinterSession(None, HOST)
        for url in ("http://192.168.10.41:18910/ctrl", "http://192.168.10.42:18910/other",
                    "http://192.168.10.42:80/ctrl", "http://example.org:18910/ctrl"):
            with self.assertRaises(ValueError):
                session.request("POST", URL(url))

    async def test_disabled_lan_and_missing_connection(self):
        from anycubic_lan import LanModeDisabledError
        with patch("anycubic_lan.handshake", AsyncMock(side_effect=LanModeDisabledError("private"))):
            report = await lan.collect(HOST, None)
            self.assertEqual(report, {"address": HOST, "status": "unavailable", "reason": "cloud"})
        with patch("anycubic_lan.handshake", AsyncMock(side_effect=ConnectionError("private"))):
            with self.assertRaises(ConnectionError):
                await lan.run(self.request, None, io.BytesIO(SLICE))
        self.client.send_command.assert_not_called()

    async def test_camera_is_confined_to_printer(self):
        for url in ("http://other:18088/flv", f"http://{HOST}:8080/flv", f"http://user@{HOST}:18088/flv"):
            self.client.state = replace(self.client.state, camera_url=url)
            with self.assertRaisesRegex(lan.Problem, "camera"):
                await lan.camera(self.client, self.request, None)
        self.client.send_command.assert_not_called()

    @unittest.skipUnless(shutil.which("ffmpeg"), "Optional camera decoder unavailable")
    async def test_camera_on_shared_monitor_with_partial_content(self):
        fixture = subprocess.check_output([
            "ffmpeg", "-v", "error", "-f", "lavfi", "-i", "color=c=red:size=160x90:rate=10",
            "-frames:v", "10", "-c:v", "flv", "-f", "flv", "pipe:1"])
        stream_url = f"http://{HOST}:18088/flv"
        self.client.state = replace(self.client.state, camera_url=stream_url)
        self.request.update(op="watch")

        async def chunks(size):
            yield fixture

        @asynccontextmanager
        async def response(url, *, allow_redirects, timeout):
            self.assertEqual(str(url), stream_url)
            self.assertFalse(allow_redirects)
            yield SimpleNamespace(status=206, content=SimpleNamespace(iter_chunked=chunks))

        received = asyncio.Event()
        packets = []

        def capture(packet):
            packets.append(packet)
            if "frame" in packet or "camera_error" in packet:
                received.set()

        read, write = os.pipe()
        with os.fdopen(read, "rb") as source, os.fdopen(write, "wb", buffering=0) as control, patch.object(lan, "emit", capture):
            monitor = asyncio.create_task(lan.monitor(self.client, self.request, SimpleNamespace(get=response), source))
            control.write(b"camera\n")
            await asyncio.wait_for(received.wait(), 10)
            control.write(b"close\n")
            control.close()
            await asyncio.wait_for(monitor, 5)
        self.assertEqual(packets[0]["status"], "idle")
        frame = base64.b64decode(packets[1]["frame"])
        self.assertEqual(len(frame), 640 * 360 * 3)
        self.assertGreater(frame[0], 220)
        self.client.send_command.assert_awaited_once_with("video", "startCapture", {})

    async def test_unrelated_or_partial_report_cannot_confirm(self):
        client = self.client
        done = asyncio.Event()
        client.state = replace(client.state, job=Job(task_id=-1, state="printing", filename="other.gcode"))
        with self.assertRaisesRegex(lan.Problem, "uncertain"):
            await lan.wait_for_job(client, "expected.gcode", done, 0.001)
        client.state = replace(client.state, job=Job(task_id=-1, state="preheating", filename="expected.gcode"))
        with self.assertRaisesRegex(lan.Problem, "uncertain"):
            await lan.wait_for_job(client, "expected.gcode", done, 0.001)
        done.set()
        state = await lan.wait_for_job(client, "expected.gcode", done, 1)
        self.assertEqual(state["status"], "printing")
        client.state = client.state.apply(parse_message(dict(type="print", action="start", state="failed", code=10115)))
        with self.assertRaisesRegex(lan.Problem, "10115"):
            await lan.wait_for_job(client, "expected.gcode", done, 1)

    async def test_controls_match_the_job_even_when_task_id_is_reused(self):
        client, request = self.client, self.request
        client.state = replace(client.state, printer_state="busy", job=Job(task_id=-1, filename="first.gcode"))
        request.update(op="pause", task=lan.report_for(client)["task"])
        client.pause = AsyncMock()
        client.state = replace(client.state, job=Job(task_id=-1, filename="next.gcode"))
        with self.assertRaisesRegex(lan.Problem, "changed"):
            await lan.control(client, request)
        client.pause.assert_not_called()
        for op, status in (("pause", "paused"), ("resume", "printing"), ("stop", "idle")):
            request.update(op=op, task=lan.report_for(client)["task"])

            async def perform():
                client.state = replace(client.state, printer_state="free" if op == "stop" else "busy",
                                       job=None if op == "stop" else replace(client.state.job, pause=op == "pause"))
            setattr(client, op, AsyncMock(side_effect=perform))
            with patch.object(asyncio, "sleep", AsyncMock()):
                self.assertEqual((await lan.control(client, request))["status"], status)
            getattr(client, op).assert_awaited_once()

    async def test_real_download_and_start(self):
        client, req = self.client, self.request
        req["address"] = "127.0.0.1"
        client.connection.host = req["address"]
        file = io.BytesIO()
        digest, paints = lan.spool(io.BytesIO(SLICE), file, req)
        progress = []

        async def receive(kind, action, packet):
            self.assertEqual((kind, action), (ReportKind.PRINT, "start"))
            self.assertEqual(packet["filesize"], len(SLICE))
            self.assertEqual(packet["md5"], digest)
            self.assertEqual(packet["filetype"], 0)
            self.assertEqual((packet["taskid"], packet["file_key"], packet["file_name"]), ("-1", "", ""))
            self.assertTrue(packet["filename"].endswith(".gcode"))
            self.assertEqual(packet["ams_settings"]["ams_box_mapping"][0]["ams_index"], 2)
            url = packet["url"]
            self.assertEqual(URL(url).host, "127.0.0.1")
            wrong_peer = aiohttp.TCPConnector(local_addr=("127.0.0.2", 0))
            async with aiohttp.ClientSession(connector=wrong_peer) as session:
                async with session.get(url) as response:
                    self.assertEqual(response.status, 403)
            async with aiohttp.ClientSession() as session:
                async with session.get(url + "bad") as response:
                    self.assertEqual(response.status, 404)
                async with session.get(url) as response:
                    self.assertEqual(await response.read(), SLICE)
                async with session.get(url) as response:
                    self.assertEqual(response.status, 403)
            client.state = client.state.apply(parse_message(
                dict(type="print", action="start", state="preheating", code=200,
                     data=dict(filename=packet["filename"], taskid="-1"))))

        client.send_command = AsyncMock(side_effect=receive)
        with patch.object(lan, "local_address", return_value="127.0.0.1"):
            result = await lan.start(client, req, file, digest, paints, progress.append)
            self.assertEqual(progress[-1], 100)
            self.assertEqual(result["status"], "printing")
            client.send_command.assert_awaited_once()
            client.state = mock_printer()[0].state
            client.send_command = AsyncMock(side_effect=ConnectionError("private"))
            with self.assertRaisesRegex(lan.Problem, "uncertain"):
                await lan.start(client, req, file, digest, paints, progress.append)
            client.send_command.assert_awaited_once()


if __name__ == "__main__":
    unittest.main(verbosity=2)
