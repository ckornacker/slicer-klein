# SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the native service over loopback. No discovery, printer or Python packages."""
import base64
import errno
import hashlib
import http.client
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import re
import socket
import socketserver
import ssl
import struct
import subprocess
import sys
import tempfile
import threading
import time
import traceback
from urllib.parse import urlsplit, parse_qs

DRIVER, OPENSSL = sys.argv[1:]
HOST = "127.0.0.1"
OTHER_CLIENT = "127.0.0.2"
TOKEN = "0123456789ABCDEF1234567890ABCDEF"
IV = "test-token"
ROOT = "anycubic/anycubicCloud/v1"
PAINTS = [dict(paint_index=0, paint_color=[255, 0, 3], material_type="PLA")]
MACHINE = "Anycubic Kobra 4 0.4 nozzle"
SLICE = (b"; HEADER_BLOCK_START\n; paint_info = " + json.dumps(PAINTS).encode()
         + b"\n; HEADER_BLOCK_END\n" + b"G1 X100 E0.2\n" * 28000
         + b"; printer_model = Anycubic Kobra 4\n; printer_settings_id = " + MACHINE.encode()
         + b"\n; nozzle_diameter = 0.4\n")


def md5(data):
    return hashlib.md5(data, usedforsecurity=False).hexdigest()


def encode(obj):
    return json.dumps(obj).encode()


class Printer:
    mode = "lan"
    ctrl = f"http://{HOST}:18910/ctrl"
    broker = f"mqtts://{HOST}:9883"
    serial = "private-serial"
    job = None
    commands = []
    failures = []
    # A video-only FLV header, PreviousTagSize0 and a marker to verify
    # the handoff preserves both the header and the unread response body.
    video = b"FLV\x01\x01\x00\x00\x00\x09" + bytes(4) + b"test"
    scenario = ""
    connections = 0
    exchanges = 0
    tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    model_id = 20028
    model = "Kobra 4"
    expected_slice = SLICE

    @property
    def device(self):
        return f"{self.model_id}/test-device"


printer = Printer()


class Http(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def send(self, data, status=200):
        self.send_response(status)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        if self.path == "/stream?ticket=private":
            if printer.scenario == "redirect":
                self.send_response(302)
                self.send_header("Location", "/unexpected")
                self.end_headers()
            elif printer.scenario == "bad-video":
                self.send(b"#EXTM3U\nnot-video")
            elif printer.scenario == "truncated":
                self.send(b"FLV")
            elif printer.scenario == "cancel-http":
                self.send_response(200)
                self.end_headers()
                self.wfile.write(b"FL")
                time.sleep(5)
            elif printer.scenario in ("close-reader", "cancel-full"):
                # Outrun the bounded pipe while the consumer stops reading.
                try:
                    self.send(printer.video + bytes(4 * 1024 * 1024))
                except (BrokenPipeError, ConnectionResetError):
                    pass  # The client closes without draining the response.
            else:
                self.send_response(200 if printer.scenario == "fallback" else 206)
                self.end_headers()
                self.wfile.write(printer.video[:3])
                time.sleep(0.03)
                self.wfile.write(printer.video[3:9])
                time.sleep(0.35)
                self.wfile.write(printer.video[9:])
            return
        assert self.path == "/info"
        if printer.scenario == "cancel":
            time.sleep(2)
            return
        self.send(encode(dict(ctrlType=printer.mode, ctrlInfoUrl=printer.ctrl, token=TOKEN,
                              cn=printer.serial, modelId=printer.model_id, modelName=printer.model)))

    def do_POST(self):
        path = urlsplit(self.path)
        assert path.path == "/ctrl"
        printer.exchanges += 1
        params = parse_qs(path.query)
        assert list(params) == ["ts", "nonce", "sign", "did"]
        ts, nonce, sign, did = (v[0] for v in params.values())
        assert abs(int(ts) - time.time() * 1000) < 10000
        assert re.fullmatch("[a-zA-Z0-9]{6}", nonce) and re.fullmatch("[A-Z0-9]{32}", did)
        assert sign == md5((md5(TOKEN[:16].encode()) + ts + nonce).encode())
        data = encode(dict(broker=printer.broker, deviceId="test-device",
                           username="private-user", password="private-password"))
        encrypted = subprocess.check_output(
            [OPENSSL, "enc", "-aes-128-cbc", "-K", TOKEN[16:].encode().hex(),
             "-iv", IV.encode().ljust(16, b"\0").hex()], input=data)
        self.send(encode(dict(code=200, data=dict(token=IV, info=base64.b64encode(encrypted).decode()))))


def packet(kind, data):
    length = len(data)
    header = bytearray([kind])
    while length >= 128:
        header.append(128 | (length % 128))
        length //= 128
    header.append(length)
    return bytes(header) + data


def mqtt_text(data):
    length = struct.unpack(">H", data[:2])[0]
    return data[2:2+length].decode(), data[2+length:]


def has_second_client():
    # macOS needs a loopback alias. CI sets one up. Local tests don't change
    # the network configuration or need administrator privileges.
    with socket.socket() as client:
        try:
            client.bind((OTHER_CLIENT, 0))
        except OSError as error:
            if sys.platform != "darwin" or error.errno != errno.EADDRNOTAVAIL or os.getenv("CI"):
                raise
            print(f"Skipping the second-client check. {OTHER_CLIENT} is not configured on lo0.", flush=True)
            return False
    return True


def download(data):
    url = urlsplit(data["url"])
    assert url.hostname == HOST and url.scheme == "http" and url.path.endswith("/" + data["filename"])
    assert data["md5"] == md5(printer.expected_slice) and data["filesize"] == len(printer.expected_slice)
    assert data["taskid"] == "-1" and data["filetype"] == 0 and data["project_type"] == 1
    if printer.scenario == "external":
        assert data["ams_settings"] == dict(use_ams=False, ams_box_mapping=[])
    else:
        assert data["ams_settings"] == dict(use_ams=True, ams_box_mapping=[
            dict(PAINTS[0], ams_index=2, ams_color=[255, 0, 3])])

    def get(status, path=url.path, source=HOST, method="GET", headers=None):
        client = http.client.HTTPConnection(HOST, url.port, source_address=(source, 0), timeout=5)
        try:
            client.request(method, path, headers=headers or {})
            response = client.getresponse()
            assert response.status == status, (response.status, status)
            return response.read()
        finally:
            client.close()

    if second_client:
        get(403, source=OTHER_CLIENT)
    get(404, path=url.path + "bad")
    get(404, method="HEAD")
    get(404, headers={"Range": "bytes=0-31"})
    assert get(200) == printer.expected_slice
    get(403)


class Broker(socketserver.BaseRequestHandler):
    """Minimal MQTT 3.1.1 fixture. The real libmosquitto client negotiates TLS."""
    def handle(self):
        printer.connections += 1
        self.infos = self.boxes = self.holders = 0
        self.active_queries = 0
        self.light = self.light_queries = 0
        if printer.scenario == "cancel-tls":
            time.sleep(3)
            return
        with printer.tls.wrap_socket(self.request, server_side=True) as self.stream:
            self.stream.settimeout(12)
            reader = self.stream.makefile("rb")
            with reader:
                while tag := reader.read(1):
                    length = 0
                    for shift in range(0, 28, 7):
                        n = reader.read(1)[0]
                        length |= (n & 127) << shift
                        if n < 128:
                            break
                    data = reader.read(length)
                    if tag == b"\x10":
                        proto, tail = mqtt_text(data)
                        assert proto == "MQTT" and tail[0] == 4
                        client, tail = mqtt_text(tail[4:])
                        username, tail = mqtt_text(tail)
                        password, tail = mqtt_text(tail)
                        assert client and username == "private-user" and password == "private-password"
                        self.stream.sendall(packet(0x20, b"\0\0"))
                    elif tag == b"\x82":
                        topic, tail = mqtt_text(data[2:])
                        assert topic == f"{ROOT}/printer/public/{printer.device}/#"
                        self.stream.sendall(packet(0x90, data[:2] + b"\0"))
                        self.report("info", {"state": "busy"}, retain=True)
                    elif tag == b"\x30":
                        topic, body = mqtt_text(data)
                        message = json.loads(body)
                        kind = message["type"]
                        assert topic == f"{ROOT}/web/printer/{printer.device}/{kind}"
                        if not self.receive(kind, message):
                            return
                    else:
                        assert tag == b"\xe0"
                        return

    def report(self, kind, data, state="done", code=200, action="query", retain=False):
        topic = f"{ROOT}/printer/public/{printer.device}/{kind}/report".encode()
        message = encode(dict(type=kind, data=data, state=state, code=code, action=action))
        self.stream.sendall(packet(0x31 if retain else 0x30, struct.pack(">H", len(topic)) + topic + message))

    def receive(self, kind, message):
        action = message["action"]
        if action in ("query", "getInfo"):
            assert message["data"] == {}
            if kind == "info":
                self.infos += 1
                if printer.scenario == "lost" and self.infos > 1:
                    return False
                if printer.job:
                    self.active_queries += 1
                if printer.scenario == "changed-task" and self.active_queries >= 2:
                    printer.job["filename"] = "another.gcode"
                busy = printer.job or printer.scenario == "busy" and self.infos > 1
                stream = f"http://{HOST}:18088/stream?ticket=private" if printer.scenario == "fallback" else ""
                self.report(kind, dict(printerName="Studio", model="Anycubic " + printer.model, version="1.2.1.3",
                                       state="busy" if busy else "free", project=printer.job,
                                       temp=dict(curr_hotbed_temp=60, curr_nozzle_temp=210),
                                       urls=dict(fileUploadurl="secret-url", rtspUrl=stream)))
            elif kind == "multiColorBox":
                assert action == "getInfo"
                self.boxes += 1
                if self.boxes > 1 and printer.scenario in ("missing-ace", "camera", "success"):
                    # An interim acknowledgement carries no inventory.
                    self.report(kind, {}, state="pending", action=action)
                    if printer.scenario == "missing-ace":
                        return True
                    time.sleep(0.1)
                color = [0, 0, 0] if printer.scenario == "filament" and self.boxes > 1 else [255, 0, 3]
                self.report(kind, dict(multi_color_box=[dict(id=0, slots=[
                    dict(index=2, type="PLA", edit_status=1, color=color),
                    dict(index=3, type="PLA", edit_status=2, color=[255, 0, 3])])]), action=action)
            elif kind == "extfilbox":
                self.holders += 1
                if printer.scenario in ("external", "missing-holder"):
                    if self.holders > 1:
                        self.report(kind, {}, state="pending")
                        self.report(kind, {"current_filament": "0-2"}, action="auto")
                        if printer.scenario == "missing-holder":
                            return True
                        time.sleep(0.1)
                    self.report(kind, {"type": "PLA", "loaded": 1})
            elif kind == "light":
                self.light_queries += 1
                if printer.scenario != "stale-light" or self.light_queries <= 2:
                    self.report(kind, {"lights": [dict(type=2, status=1), dict(type=3, status=self.light)]})
            elif kind == "peripherie":
                self.report(kind, {"camera": 1})
            return True

        assert message["msgid"] and message["timestamp"]
        printer.commands.append(action)
        data = message["data"]
        if kind == "light":
            assert action == "control"
            self.light = 1 - self.light
            assert data == dict(type=3, status=self.light, brightness=self.light * 100)
            if printer.commands.count("control") == 3:
                self.light = 0
                self.report(kind, None, "failed", 501, action)
            else:
                self.report(kind, data, action=action)
            return True
        if kind == "video":
            assert data is None
            if action == "stopCapture":
                self.stopped = time.monotonic()
            else:
                assert action == "startCapture" and time.monotonic() - self.stopped >= 0.95
                self.report(kind, {}, action="stopCapture")
                if printer.scenario == "fallback":
                    return True
                host = "127.0.0.2" if printer.scenario == "bad-url" else HOST
                self.report(kind, dict(urls=dict(rtspUrl=f"http://{host}:18088/stream?ticket=private")), action=action)
            return True
        assert kind == "print"
        if action == "start":
            assert self.infos >= 2
            assert (self.holders if printer.scenario == "external" else self.boxes) >= 2
            if printer.scenario == "cancel-start":
                return True
            if printer.scenario == "disconnect":
                return False
            if printer.scenario == "refused":
                self.report(kind, None, "failed", 10115, action)
                return True
            if printer.scenario != "no-download":
                download(data)
            if printer.scenario in ("no-download", "wrong-job"):
                name = data["filename"] if printer.scenario == "no-download" else "other.gcode"
                self.report(kind, dict(taskid="-1", filename=name), "preheating", action=action)
                # Disconnect after a report that by itself cannot confirm the start.
                time.sleep(0.25)
                return False
            printer.job = dict(task_id=-1, filename=data["filename"], state="preheating", print_status=6)
            self.report(kind, dict(taskid="-1", filename=data["filename"]), "preheating", action=action)
        else:
            assert data == {"taskid": "-1"}
            if action == "stop":
                printer.job = None
            else:
                assert action in ("pause", "resume")
                printer.job.update(state="paused" if action == "pause" else "printing", pause=action == "pause")
        return True


def run(scenario, commands=()):
    printer.scenario = scenario
    printer.model_id, printer.model = ("20025", "Kobra S1") if scenario in ("external", "wrong-model") else (20028, "Kobra 4")
    printer.expected_slice = SLICE.replace(b"Kobra 4", b"Kobra S1") if scenario == "external" else SLICE
    slice_file.write_bytes(printer.expected_slice)
    printer.job = None
    printer.connections = printer.exchanges = 0
    printer.commands.clear()
    env = dict(os.environ)
    if scenario in ("camera", "fallback"):
        env["PATH"] = "/nonexistent"
    result = subprocess.run([DRIVER, scenario, str(slice_file)], capture_output=True, timeout=25, env=env)
    output = result.stdout + result.stderr
    assert b"private" not in output and b"test-device" not in output and b"http://" not in output
    assert not printer.failures, printer.failures
    assert result.returncode == 0, (scenario, output)
    assert printer.commands == list(commands), (scenario, printer.commands)
    if scenario not in ("cloud", "unavailable", "cancel"):
        assert printer.connections == printer.exchanges == 1, (scenario, printer.connections, printer.exchanges)
    print("passed", scenario, flush=True)


def exercise():
    run("cancel")
    printer.mode = "cloud"
    run("cloud")
    printer.mode = "lan"
    printer.ctrl = f"http://{HOST}:18910/other"
    run("unavailable")
    printer.ctrl = f"http://{HOST}:18910/ctrl"
    printer.broker = "mqtts://127.0.0.2:9883"
    run("unavailable")
    printer.broker = f"mqtts://{HOST}:9883"
    run("cancel-tls")
    run("late-cancel")
    run("lost")
    for scenario in ("slice", "changed", "wrong-model", "busy", "filament", "missing-ace", "missing-holder"):
        run(scenario)
    for scenario in ("refused", "disconnect", "no-download", "wrong-job", "cancel-start", "changed-task"):
        run(scenario, ["start"])
    commands = ["start", "pause", "resume", "stop"]
    run("external", commands)
    run("light", ["control"] * 3)
    run("stale-light")
    capture = ["stopCapture", "startCapture", "stopCapture"]
    run("cancel-camera", ["stopCapture"])
    for scenario in ("bad-url", "bad-video", "truncated", "redirect", "cancel-http", "close-reader", "cancel-full", "fallback"):
        run(scenario, capture)
    run("camera", commands + capture)


class Server(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


def failed(*args):
    printer.failures.append(traceback.format_exc())


with tempfile.TemporaryDirectory() as folder:
    second_client = has_second_client()
    slice_file = Path(folder) / "plate.gcode"
    key, cert = Path(folder)/"server.key", Path(folder)/"server.pem"
    subprocess.run([OPENSSL, "req", "-x509", "-nodes", "-newkey", "rsa:2048", "-keyout", key,
                    "-out", cert, "-days", "1", "-subj", "/CN=test-printer"], check=True, stderr=subprocess.PIPE)
    printer.tls.load_cert_chain(cert, key)
    with ThreadingHTTPServer((HOST, 18910), Http) as api, ThreadingHTTPServer((HOST, 18088), Http) as video, \
            Server((HOST, 9883), Broker) as broker:
        servers = (api, video, broker)
        for server in servers:
            server.handle_error = failed
            threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            exercise()
        finally:
            for server in servers:
                server.shutdown()
