# SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Black-box July 2026 stdio tests. No network or printer transport."""
import base64
from contextlib import ExitStack
import json
import math
import os
from pathlib import Path
import plistlib
import select
import socket
import subprocess
import sys
import tempfile
import time
import uuid
import xml.etree.ElementTree as ET
import zipfile

PREFIX = "io.modelcontextprotocol/"
VERSION = "2026-07-28"
META = {PREFIX + "protocolVersion": VERSION, PREFIX + "clientCapabilities": {}}


class Client:
    def __init__(self, binary, root):
        self.process = subprocess.Popen([binary, "--root", str(root)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        # Debug logging must stay off the protocol stream.
                                        # Like many clients, start the server without a locale.
                                        env={**{k: v for k, v in os.environ.items() if k != "LANG" and not k.startswith("LC_")},
                                             "XDG_RUNTIME_DIR": str(root), "G_MESSAGES_DEBUG": "all"})
        self.serial = 0
        self.outputs = {}

    def send(self, method, meta=META, **params):
        self.serial += 1
        self.process.stdin.write((json.dumps(dict(jsonrpc="2.0", id=self.serial, method=method,
                                                  params=dict(_meta=meta, **params))) + "\n").encode())
        self.process.stdin.flush()
        return self.serial

    def cancel(self, request_id):
        message = dict(jsonrpc="2.0", method="notifications/cancelled", params=dict(requestId=request_id))
        self.process.stdin.write((json.dumps(message) + "\n").encode())
        self.process.stdin.flush()

    def read(self):
        message = json.loads(self.process.stdout.readline())
        assert message["jsonrpc"] == "2.0"
        return message

    def rpc(self, method, meta=META, error=None, **params):
        request_id = self.send(method, meta, **params)
        message = self.read()
        if "progressToken" in meta and not error:
            for i in range(2):
                assert message["method"] == "notifications/progress"
                assert message["params"]["progressToken"] == meta["progressToken"]
                assert message["params"]["progress"] == i
                message = self.read()
        assert message["id"] == request_id, message
        if error:
            assert message["error"]["code"] == error, message
            return message["error"]
        result = message["result"]
        assert result["resultType"] == "complete"
        assert result["_meta"][PREFIX + "serverInfo"]["name"] == "slicer-klein"
        return result

    def call(self, tool, fail=False, meta=META, **args):
        reply = self.rpc("tools/call", meta, name=tool, arguments=args)
        result = reply["structuredContent"]["data"]
        assert reply["isError"] == fail, (tool, result)
        schema = self.outputs[tool]
        assert any(set(v["required"]) <= result.keys() for v in schema["anyOf"]), (tool, result.keys())
        types = {"number": (int, float), "integer": int, "object": dict, "array": list, "boolean": bool, "string": str}
        for key, prop in schema["properties"].items():
            if key in result:
                assert isinstance(result[key], types[prop["type"]]), (tool, key, result[key])
                if "enum" in prop:
                    assert result[key] in prop["enum"], (tool, key, result[key])
        assert json.loads(reply["content"][0]["text"])["data"] == result
        if tool == "render_view" and not fail:
            block = reply["content"][1]
            assert block["type"] == "image" and block["mimeType"] == "image/png"
            self.image = base64.b64decode(block["data"], validate=True)
            assert self.image[:8] == b"\x89PNG\r\n\x1a\n"
            assert int.from_bytes(self.image[16:20], "big") == result["width_px"]
        return result

    def close(self):
        self.process.stdin.close()
        assert self.process.wait(timeout=10) == 0


class Workspace:
    """A client-side handle. The server never selects a default workspace."""
    def __init__(self, client, **options):
        self.client = client
        opened = client.call("workspace_create", **options)
        self.id = opened["workspace_id"]
        assert opened["write"] and not opened["live"] and not opened["printer_review"]
        assert not opened["unattended_print"]

    def call(self, tool, fail=False, meta=META, **args):
        data = self.client.call(tool, fail, meta, workspace_id=self.id, **args)
        if not fail:
            assert data["workspace_id"] == self.id
        return data

    def resource(self, path, error=None):
        uri = f"klein://workspaces/{self.id}/{path}"
        reply = self.client.rpc("resources/read", uri=uri, error=error)
        if not error:
            assert reply["contents"][0]["uri"] == uri
            data = json.loads(reply["contents"][0]["text"])
            assert data["workspace_id"] == self.id
            return data


def revision(p):
    return dict(document_id=p["document_id"], expected_generation=p["generation"])


def protocol(c):
    tools = c.rpc("tools/list")["tools"]
    assert {t["name"] for t in tools} >= {"edit_preview", "project_inspect", "slice_start", "print_request_review"}
    assert all(t["inputSchema"]["additionalProperties"] is False for t in tools)
    assert [t["name"] for t in tools] == sorted(set(t["name"] for t in tools))
    assert all(t["outputSchema"]["required"] == ["data"] for t in tools)
    c.outputs = {t["name"]: t["outputSchema"]["properties"]["data"] for t in tools}
    printer = next(t for t in tools if t["name"] == "printer_request")
    start = next(t for t in tools if t["name"] == "print_start_unattended")
    assert start["annotations"] == dict(readOnlyHint=False, destructiveHint=True, idempotentHint=False, openWorldHint=True)
    assert set(start["inputSchema"]["required"]) == {"workspace_id", "document_id", "expected_generation", "printer_id", "slice_id"}
    actions = printer["inputSchema"]["properties"]["action"]["enum"]
    assert {"last", "status", "refresh"} <= set(actions)
    assert not any(word in json.dumps(printer).lower() for word in ("camera", "light"))
    assert sorted(actions) == sorted(a for v in printer["inputSchema"]["oneOf"]
                                     for a in v["properties"]["action"]["enum"])
    preview = next(t for t in tools if t["name"] == "edit_preview")
    items = preview["inputSchema"]["properties"]["operations"]["items"]
    assert sorted(branch["properties"]["op"]["enum"][0] for branch in items["oneOf"]) == items["properties"]["op"]["enum"]
    c.rpc("ping", {**META, PREFIX + "clientInfo": {"version": "1"}}, -32602)
    c.rpc("ping", {**META, PREFIX + "clientCapabilities": []}, -32602)
    c.rpc("ping", {**META, "progressToken": False}, -32602)
    c.rpc("ping", {**META, PREFIX + "clientInfo": {"name": "tester", "version": "1"}})
    assert VERSION in c.rpc("initialize", {}, -32601)["message"]
    discovery = c.rpc("server/discover")
    assert VERSION in discovery["supportedVersions"]
    assert set(discovery["capabilities"]) == {"tools", "resources", "prompts"}
    for method in ["server/discover", "ping", "tools/list"]:
        for key in META:
            c.rpc(method, {k: v for k, v in META.items() if k != key}, -32602)
        err = c.rpc(method, {**META, PREFIX + "protocolVersion": "2099"}, -32022)
        assert err["data"] == {"requested": "2099", "supported": [VERSION]}
    c.rpc("tools/call", name="none", error=-32602)
    c.rpc("unknown", error=-32601)
    for uri in ["file:///etc/passwd", "klein://project/summary", "klein://profiles/installed",
                "klein://workspaces//project/summary", "klein://workspaces/bad/slices/1/layers/-1"]:
        c.rpc("resources/read", uri=uri, error=-32602)
    assert "workspace_id" in discovery["instructions"]
    assert "3d print" in discovery["instructions"][:100].lower()
    assert "3d print" in next(t for t in tools if t["name"] == "capabilities")["description"].lower()
    assert {t["name"] for t in tools if "workspace_id" not in t["inputSchema"]["required"]} == {
        "workspace_create", "instances_list", "instance_attach", "capabilities"}
    for variant in printer["inputSchema"]["oneOf"]:
        assert "workspace_id" in variant["required"]
    c.call("project_inspect", True)
    c.call("instance_attach", True)
    c.call("workspace_close", True)
    c.call("printer_request", True, action="last")
    for invalid in [None, "", 42, "unknown", "x" * 36]:
        c.call("project_inspect", True, workspace_id=invalid)
    docs = c.call("capabilities")
    assert "operations" in docs and "document_id" not in docs and "live" not in docs
    assert docs["catalog_version"] == discovery["_meta"][PREFIX + "serverInfo"]["version"]
    fields = next(t for t in tools if t["name"] == "capabilities")["inputSchema"]["properties"]
    assert docs["topics"] == fields["topic"]["enum"]
    for topic in docs["topics"]:
        guide = c.call("capabilities", topic=topic)
        assert guide["topic"] == topic and guide["guide"]
        resource = c.rpc("resources/read", uri=f"klein://docs/guides/{topic}")
        assert json.loads(resource["contents"][0]["text"]) == guide
    c.call("capabilities", True, topic="geometry", op="shape")
    c.rpc("resources/read", uri="klein://docs/guides/unknown", error=-32602)
    for branch in items["oneOf"]:
        op = branch["properties"]["op"]["enum"][0]
        assert c.call("capabilities", op=op) == dict(branch, description=docs["operations"][op])
    for entry in c.rpc("resources/list")["resources"]:
        assert entry["uri"].startswith("klein://docs/")
        result = c.rpc("resources/read", uri=entry["uri"])
        assert result["ttlMs"] == 0 and result["cacheScope"] == "private"
        assert json.loads(result["contents"][0]["text"]) == docs
    op = c.rpc("resources/read", uri="klein://docs/operations/shape")
    assert json.loads(op["contents"][0]["text"]) == c.call("capabilities", op="shape")
    c.process.stdin.write(b"broken\n" + b"x" * (1024 * 1024 + 1) + b"\n")
    c.process.stdin.flush()
    assert c.read()["error"]["code"] == -32700
    assert c.read()["error"]["code"] == -32600
    c.rpc("ping")
    templates = {t["uriTemplate"] for t in c.rpc("resources/templates/list")["resourceTemplates"]}
    assert templates == {"klein://docs/operations/{op}", "klein://docs/guides/{topic}", "klein://workspaces/{workspace_id}/project/summary",
                         "klein://workspaces/{workspace_id}/profiles/installed",
                         "klein://workspaces/{workspace_id}/slices/{id}/layers/{layer}"}
    for entry in c.rpc("prompts/list")["prompts"]:
        assert c.rpc("prompts/get", name=entry["name"])["messages"][0]["role"] == "user"


def ipc(c, root):
    """Two fake desktop windows on one transport. No profiles or GUI needed."""
    runtime = root / "klein-mcp"
    runtime.mkdir(mode=0o700, exist_ok=True)

    # A window that exits without unlinking its socket leaves the file behind.
    stale = runtime / str(uuid.uuid4())
    with socket.socket(socket.AF_UNIX) as window:
        window.bind(str(stale))
        window.listen()
        (runtime / str(uuid.uuid4())).symlink_to(stale)
        assert c.call("instances_list")["instances"] == [stale.name]
        # Listing windows must not queue a connection or prompt for access.
        assert not select.select([window], [], [], 0)[0]
    assert stale.is_socket()
    assert c.call("instances_list")["instances"] == []

    def receive(peer):
        length = int.from_bytes(peer.recv(4, socket.MSG_WAITALL), "big")
        assert 0 < length <= 1024 * 1024
        request = json.loads(peer.recv(length, socket.MSG_WAITALL))
        assert request["version"] == 2
        return request

    def reply(peer, **data):
        body = json.dumps(data).encode()
        peer.sendall(len(body).to_bytes(4, "big") + body)

    def attach(stack, token=META):
        instance = str(uuid.uuid4())
        listener = stack.enter_context(socket.socket(socket.AF_UNIX))
        listener.bind(str(runtime / instance))
        listener.listen()
        listener.settimeout(5)
        instances = c.call("instances_list")["instances"]
        assert instance in instances and stale.name not in instances
        request = c.send("tools/call", meta=token, name="instance_attach", arguments=dict(instance_id=instance))
        peer = stack.enter_context(listener.accept()[0])
        peer.settimeout(5)
        handshake = receive(peer)
        assert handshake["name"] == "capabilities"
        workspace = handshake["arguments"]["workspace_id"]
        return peer, workspace, request

    def approve(peer, workspace, request, write):
        reply(peer, document_id="doc", generation=3, live=True, write=write, files=False,
              printer_review=False, engine_installed=True)
        message = c.read()
        assert message["id"] == request
        data = message["result"]["structuredContent"]["data"]
        assert data["workspace_id"] == workspace and data["live"] and data["write"] == write
        assert not data["unattended_print"]

    with ExitStack() as stack:
        # A second approval and calls must finish while the first is stalled.
        a, first, one = attach(stack)
        b, second, two = attach(stack)
        assert first != second
        approve(b, second, two, False)
        assert first not in str(c.call("instances_list"))
        approve(a, first, one, True)
        args = dict(workspace_id=first)
        active = c.send("tools/call", meta={**META, "progressToken": "first"}, name="project_inspect", arguments=args)
        assert receive(a)["arguments"] == args
        assert c.read()["params"]["progress"] == 0
        waiting = c.send("resources/read", uri=f"klein://workspaces/{first}/project/summary")
        c.serial -= 1
        assert c.send("ping") == waiting
        assert c.read()["error"]["code"] == -32600
        c.rpc("ping")
        other = c.send("tools/call", name="project_inspect", arguments=dict(workspace_id=second))
        assert receive(b)["arguments"]["workspace_id"] == second
        reply(b, document_id="other")
        message = c.read()
        assert message["id"] == other and message["result"]["structuredContent"]["data"]["document_id"] == "other"
        c.cancel(waiting)
        c.cancel(active)
        assert a.recv(1) == b""
        c.call("project_inspect", True, **args)
        c.call("workspace_close", True, workspace_id=second, discard=True)
        assert c.call("workspace_close", workspace_id=second)["closed"]
        assert b.recv(1) == b""
        c.call("project_inspect", True, workspace_id=second)
        stalled, _, active = attach(stack, {**META, "progressToken": "attach"})
        assert c.read()["params"]["progress"] == 0
        c.cancel(active)
        assert stalled.recv(1) == b""
        c.rpc("ping")
        pending, _, _ = attach(stack)
        c.close()
        assert pending.recv(1) == b""
        assert c.process.stdout.read() == b""


def isolation(client, root):
    """Interleave drafts, commits, histories and engine jobs on the same transport."""
    a = Workspace(client)
    b = Workspace(client, machine="Anycubic Kobra 4 0.4 nozzle")
    assert a.id != b.id
    assert a.call("capabilities")["files"]
    pa = a.resource("project/summary")
    pb = b.call("project_inspect")
    assert pa["document_id"] != pb["document_id"]
    assert b.resource("profiles/installed")["machine"] == pb["machine"]
    client.call("project_inspect", True)
    client.call("instance_attach", True)
    a.call("project_inspect", True, plate_id=pb["plate_id"])
    a.call("project_new", True, **revision(pb))
    da = a.call("edit_preview", **revision(pa), operations=[dict(op="shape", kind="box", height_mm=3)])
    db = b.call("edit_preview", **revision(pb), operations=[dict(op="shape", kind="cylinder", height_mm=5)])
    b.call("project_inspect", True, draft_id=da["draft_id"])
    frame = a.call("render_view", draft_id=da["draft_id"])
    b.call("pick_surface", True, frame_id=frame["frame_id"], x_px=128, y_px=128)
    b.call("edit_commit", True, **revision(pb), draft_id=da["draft_id"], operation_id="same")
    ca = a.call("edit_commit", **revision(pa), draft_id=da["draft_id"], operation_id="same")
    cb = b.call("edit_commit", **revision(pb), draft_id=db["draft_id"], operation_id="same")
    ja = a.call("slice_start", **revision(ca))
    jb = b.call("slice_start", **revision(cb))
    assert ja["job_id"] != jb["job_id"]
    b.call("job_cancel", True, job_id=ja["job_id"])
    a.call("job_cancel", job_id=ja["job_id"])
    a.call("history_move", **revision(ca), direction="undo")
    assert not a.call("project_inspect")["models"]
    assert collect(a, ja)["state"] == "cancelled"
    sliced = collect(b, jb)
    assert sliced["state"] == "complete", sliced
    sid = sliced["slices"][0]["slice_id"]
    assert b.resource(f"slices/{sid}/layers/1")["slice_id"] == sid
    a.resource(f"slices/{sid}/layers/1", error=-32602)
    a.call("slice_inspect", True, slice_id=sid)
    assert b.call("project_inspect")["models"][0]["bounds"]["size_mm"][2] == 5
    b.call("workspace_close", True)
    b.call("workspace_close", True, discard=True)
    b.call("workspace_close", True, discard=True, **revision(pb))
    assert b.call("workspace_close", discard=True, **revision(cb))["closed"]
    b.call("project_inspect", True)
    b.resource("project/summary", error=-32602)
    current = a.call("project_inspect")
    assert current["can_redo"]
    # Queue reads on either side of a mutation. Both resources and tools
    # must observe the same arrival order for this workspace.
    before = client.send("resources/read", uri=f"klein://workspaces/{a.id}/project/summary")
    move = client.send("tools/call", name="history_move",
                       arguments=dict(workspace_id=a.id, **revision(current), direction="redo"))
    after = client.send("resources/read", uri=f"klein://workspaces/{a.id}/project/summary")
    messages = [client.read() for _ in range(3)]
    assert [m["id"] for m in messages] == [before, move, after]
    assert not json.loads(messages[0]["result"]["contents"][0]["text"])["models"]
    restored = json.loads(messages[2]["result"]["contents"][0]["text"])
    assert restored["models"] and restored["generation"] > current["generation"]
    a.call("slice_start", **revision(restored))
    a.call("workspace_close", discard=True, **revision(restored))
    a.call("workspace_close", True)
    client.call("workspace_create", True, machine="unknown")
    pinned_directory(client, root)


def pinned_directory(client, root):
    # New workspaces must use the original pinned exchange directory.
    original = root.with_name("original")
    root.rename(original)
    try:
        root.mkdir(mode=0o700)
        extra = [Workspace(client) for _ in range(8)]
        client.call("workspace_create", True)
        p = extra[0].call("project_inspect")
        extra[0].call("project_save", **revision(p), path="pinned.3mf")
        assert (original / "pinned.3mf").is_file() and not (root / "pinned.3mf").exists()
        extra[0].call("project_save", True, **revision(p), path="pinned.3mf")
        extra[0].call("project_save", **revision(p), path="pinned.3mf", overwrite=True)
        assert [f.name for f in original.iterdir() if f.name.startswith(".klein-")] == []
        assert (original / "pinned.3mf").stat().st_mode & 0o777 == 0o600
        for w in extra:
            w.call("workspace_close")
    finally:
        root.rename(root.with_name("replacement"))
        original.rename(root)


def named_export(client, root):
    """A model name that needs UTF-8 ends up as a file name inside the sliced 3MF."""
    c = Workspace(client)
    p = c.call("project_inspect")
    # Only a model with its own settings keeps its name on the way to the engine.
    draft = c.call("edit_preview", **revision(p), operations=[
        {"op": "shape", "kind": "box", "as": "box", "name": "Gehäuse"},
        {"op": "settings", "scope": "object", "target": "box", "values": {"sparse_infill_density": "40"}}])
    p = c.call("edit_commit", **revision(p), draft_id=draft["draft_id"], operation_id="name")
    sliced = collect(c, c.call("slice_start", **revision(p)))
    assert sliced["state"] == "complete", sliced
    sid = sliced["slices"][0]["slice_id"]
    for fmt, path in [("package", "named.3mf"), ("gcode", "named.gcode")]:
        c.call("export_file", **revision(p), format=fmt, path=path, slice_id=sid)
    with zipfile.ZipFile(root / "named.3mf") as package:
        assert any("Gehäuse" in name for name in package.namelist()), package.namelist()
        assert package.read("Metadata/plate_1.gcode") == (root / "named.gcode").read_bytes()
    c.call("workspace_close", discard=True, **revision(p))


def check_hole(c, sid):
    """First layer extrusion centerlines should skirt the 5 mm ring hole."""
    offset = 0
    nearest = math.inf
    while True:
        moves = c.call("slice_inspect", slice_id=sid, detail="moves", layer=1, offset=offset, limit=200)
        for move in moves["items"]:
            x, y = move["start_mm"][:2]
            dx, dy = move["end_mm"][0] - x, move["end_mm"][1] - y
            length2 = dx * dx + dy * dy
            x, y = x - 109, y - 130
            t = max(0, min(1, -(x * dx + y * dy) / length2)) if length2 else 0
            nearest = min(nearest, math.hypot(x + t * dx, y + t * dy))
        if "next_offset" not in moves:
            break
        offset = moves["next_offset"]
    assert 2.45 < nearest < 3.2, nearest


def collect(c, job):
    for _ in range(500):
        status = c.call("job_status", job_id=job["job_id"])
        if status["state"] != "running":
            return status
        time.sleep(.1)
    raise AssertionError("slice timed out")


def compatibility(client, root, engine):
    """Check what the installed engine keeps when it loads and exports a saved project."""
    c = Workspace(client)
    p = c.call("project_inspect")
    settings_path = "Metadata/project_settings.config"
    extras_path = "Metadata/slicer-klein.json"
    c.call("project_save", **revision(p), path="stock.3mf")
    with zipfile.ZipFile(root / "stock.3mf") as package:
        stock_start = json.loads(package.read(settings_path))["machine_start_gcode"]
    unapproved = "; KLEIN-UNAPPROVED-START"
    draft = c.call("edit_preview", **revision(p), operations=[
        {"op": "settings", "scope": "global", "values": {"sparse_infill_density": "37"}},
        {"op": "commands", "values": {"machine_start_gcode": unapproved}},
        {"op": "material", "slot": 2, "color": "#2080FF"},
        {"op": "shape", "kind": "box", "as": "box", "name": "First box"},
        {"op": "settings", "scope": "object", "target": "box", "values": {"wall_loops": "5"}},
        {"op": "paint", "target": "box", "facet": 0, "mark": 1},
        {"op": "layer_action", "z_mm": 1.2, "slot": 0},
        {"op": "add_plate", "name": "Other"}, {"op": "shape", "kind": "cylinder", "name": "Second cylinder", "slot": 2}])
    p = c.call("edit_commit", **revision(p), draft_id=draft["draft_id"], operation_id=str(uuid.uuid4()))
    c.call("project_save", **revision(p), path="native.3mf")
    c.call("export_file", **revision(p), path="plain.3mf", format="generic")
    with zipfile.ZipFile(root / "plain.3mf") as package:
        assert not any(n.startswith("Metadata/") for n in package.namelist())
        model = package.read("3D/3dmodel.model")
        assert b"BambuStudio" not in model and b"paint_supports" not in model
    with zipfile.ZipFile(root / "native.3mf") as package:
        assert b"BambuStudio" in package.read("3D/3dmodel.model")
        saved = {name: package.read(name) for name in package.namelist()}
    assert stock_start and json.loads(saved[settings_path])["machine_start_gcode"] == stock_start
    assert json.loads(saved[extras_path])["commands"]["machine_start_gcode"] == unapproved

    def metadata(node):
        return {m.get("key"): m.get("value") for m in node.findall("metadata")}

    with tempfile.TemporaryDirectory() as work:
        subprocess.run([engine, "--datadir", work, "--outputdir", work, "--export-3mf", "copy.3mf", root / "native.3mf"],
                       cwd=work, env=dict(os.environ, TMPDIR=work), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                       timeout=60, check=True)
        with zipfile.ZipFile(Path(work) / "copy.3mf") as package:
            models = b"".join(package.read(n) for n in package.namelist() if n.endswith(".model"))
            config = ET.fromstring(package.read("Metadata/model_settings.config"))
            settings = json.loads(package.read(settings_path))
            actions = ET.fromstring(package.read("Metadata/custom_gcode_per_layer.xml"))
    assert models.count(b"<mesh>") == 2 and models.count(b'paint_supports="4"') == 1
    objects = {o.get("id"): metadata(o) for o in config.findall("object")}
    plates = [[objects[metadata(i)["object_id"]] for i in plate.findall("model_instance")] for plate in config.findall("plate")]
    assert [[o["name"] for o in plate] for plate in plates] == [["First box"], ["Second cylinder"]], plates
    assert plates[0][0]["wall_loops"] == "5" and plates[1][0]["extruder"] == "2"
    assert settings["sparse_infill_density"] == "37%" and settings["filament_colour"][1] == "#2080FF"
    assert settings["machine_start_gcode"] == stock_start and unapproved not in json.dumps(settings)
    assert any(plate.find("plate_info").get("id") == "1" and
               any(layer.get("type") == "1" and float(layer.get("top_z")) == 1.2 for layer in plate.findall("layer"))
               for plate in actions.findall("plate"))

    # Stale extras make the document a foreign copy. Damaged data must leave the current document intact.
    for change in ("version", "unreadable", "missing", "number", "preset", "plates", "id", "position", "matrix"):
        extras = json.loads(saved[extras_path])
        extras["commands"] = {"machine_end_gcode": "; review me"}
        extras["plates"][0]["custom"] = [[2.3, "; layer to review"]]
        first = extras["plates"][0]["parts"][0]
        if change == "version":
            extras["version"] = 2
        elif change == "missing":
            del first["rotation"]
        elif change == "plates":
            extras["plates"].pop()
        elif change == "id":
            first["id"] += 123
        elif change == "position":
            first["position"][0] += 1
        with zipfile.ZipFile(root / "edited.3mf", "w") as archive:
            for name, data in saved.items():
                if name == extras_path:
                    data = "{" if change == "unreadable" else json.dumps(extras)
                elif change == "matrix" and name == "3D/3dmodel.model":
                    data = data.replace(b'transform="1 ', b'transform="0.5 ', 1)
                    assert data != saved[name]
                elif change == "number" and name == settings_path:
                    damaged = json.loads(data)
                    damaged["wipe_tower_x"][0] = "not a number"
                    data = json.dumps(damaged)
                elif change == "preset" and name == settings_path:
                    data = json.dumps({**json.loads(data), "wall_loops": "13"})
                archive.writestr(name, data)
        before = c.call("project_inspect")
        if change in ("version", "unreadable", "missing", "number"):
            error = c.call("project_open", True, **revision(before), path="edited.3mf")
            expected = "Unsupported project version." if change == "version" else "Cannot read the Slicer Klein project data."
            assert error["error"] == expected, error
            assert revision(c.call("project_inspect")) == revision(before)
        elif change == "preset":
            assert not c.call("project_open", **revision(before), path="edited.3mf")["foreign_copy"]
            after = c.call("project_inspect")
            assert after["overrides"] == {"sparse_infill_density": "37"} and after["commands_require_review"]
        else:
            assert c.call("project_open", **revision(before), path="edited.3mf", discard=True)["foreign_copy"]
            after = c.call("project_inspect")
            assert after["plates"][1]["name"] != "Other" and not after["commands_require_review"]
            assert "command_keys" not in after and "custom_layers_mm" not in after
    c.call("workspace_close", discard=True, **revision(c.call("project_inspect")))


def project(c, root):
    caps = c.call("capabilities")
    assert len(caps["operations"]) >= 40
    p = c.call("project_inspect")
    assert not p["models"] and "Kobra 4" in p["machine"]
    for topic in caps["topics"]:
        guide = c.call("capabilities", topic=topic)
        if "example" in guide:
            example = c.call("edit_preview", **revision(p), operations=guide["example"])
            assert not example["issue"] and not example["warnings"], topic
    old = c.call("edit_preview", **revision(p), operations=caps["example"])
    missing = c.call("export_file", True, **revision(p), format="gcode", path="test.gcode")
    assert missing["error_code"] == "slice_required" and "slice_id" in missing["error"]
    assert c.call("profiles_list", machine=p["machine"])["filaments"]
    assert c.call("settings_list", search="layer_height")["fields"]
    c.call("edit_preview", True, **revision(p), operations=[{"op": "shape", "kind": "box", "width_mm": -2}])
    c.call("edit_preview", True, **revision(p), operations=[{"op": "shape", "kind": "box", "junk": 1}])
    draft = c.call("edit_preview", **revision(p), operations=caps["example"], meta={**META, "progressToken": 1})
    expired = c.call("edit_commit", True, **revision(p), operation_id="old", draft_id=old["draft_id"])
    assert expired["error_code"] == "expired_draft"
    assert c.call("model_inspect", draft_id=draft["draft_id"], target=draft["aliases"]["tag"])["flat_base"]
    assert draft["models"][0]["bounds"]["size_mm"] == [60, 18, 4], draft
    assert not c.call("project_inspect")["models"]
    frame = c.call("render_view", draft_id=draft["draft_id"], view="top", width_px=600, height_px=300)
    x = int(frame["width_px"] / 2 + (109 - frame["center_mm"][0]) * frame["px_per_mm"])
    miss = c.call("pick_surface", True, frame_id=frame["frame_id"], x_px=x, y_px=150)
    assert "No surface" in miss["error"]
    hit = c.call("pick_surface", frame_id=frame["frame_id"], x_px=200, y_px=150, to_px=[220, 150])
    assert abs(hit["normal"][2] - 1) < .001 and hit["target"] == draft["aliases"]["tag"]
    assert abs(hit["distance_mm"] - 20 / frame["px_per_mm"]) < .001
    commit = dict(**revision(p), operation_id="first", draft_id=draft["draft_id"])
    saved = c.call("edit_commit", **commit)
    assert c.call("edit_commit", **commit) == saved
    c.call("pick_surface", True, frame_id=frame["frame_id"], x_px=200, y_px=150)
    stale = c.call("edit_preview", True, **revision(p), operations=caps["example"])
    assert stale["error_code"] == "stale_revision"
    obsolete = c.call("slice_start", **revision(saved))
    undo = c.call("history_move", **revision(saved), direction="undo")
    assert not c.call("project_inspect")["models"]
    redo = c.call("history_move", **revision(undo), direction="redo")
    assert redo["generation"] > undo["generation"] > saved["generation"]
    stale = collect(c, obsolete)
    assert stale["state"] == "failed" and "Document changed" in stale["message"] and not stale["slices"], stale
    assert c.call("edit_commit", **commit) == saved
    assert c.call("project_inspect")["generation"] == redo["generation"]
    c.call("project_save", True, **revision(redo), path="../bad.3mf")
    c.call("project_save", **revision(redo), path="test.3mf")
    c.call("project_save", True, **revision(redo), path="test.3mf")
    c.call("project_save", **revision(redo), path="test.3mf", overwrite=True)
    os.link(root / "test.3mf", root / "hard.3mf")
    c.call("project_open", True, **revision(redo), path="hard.3mf")
    (root / "hard.3mf").unlink()
    os.symlink(root / "test.3mf", root / "link.3mf")
    c.call("project_save", True, **revision(redo), path="link.3mf", overwrite=True)
    c.call("project_open", True, **revision(redo), path="link.3mf")
    p = c.call("project_open", **revision(redo), path="test.3mf")
    assert p["document_id"] != saved["document_id"]
    inspect = c.call("project_inspect")
    assert inspect["models"][0]["bounds"]["size_mm"] == [60, 18, 4]
    target = inspect["models"][0]["id"]
    model = c.call("model_inspect", target=target, facets=True, limit=1)
    assert model["mesh"]["open_edges"] == 0 and len(model["facets"]) == 1
    c.call("render_view", target=target)
    if os.getenv("SLICER_SCREENSHOTS"):
        (Path(os.environ["SLICER_SCREENSHOTS"]) / "mcp-model.png").write_bytes(c.client.image)
    job = c.call("slice_start", **revision(p))
    c.call("job_cancel", job_id=job["job_id"])
    assert collect(c, job)["state"] == "cancelled"
    sliced = collect(c, c.call("slice_start", **revision(p)))
    assert sliced["state"] == "complete", sliced
    sid = sliced["slices"][0]["slice_id"]
    report = c.call("slice_inspect", slice_id=sid)
    assert report["layers"] == 20 and abs(report["items"][-1]["z_mm"] - 4) < .001
    for detail in ("layers", "events"):
        assert "moves" in c.call("slice_inspect", True, slice_id=sid, detail=detail, slot=2)["error"]
    assert not c.call("slice_inspect", slice_id=sid, detail="moves", slot=2)["items"]
    check_hole(c, sid)
    assert c.call("slice_inspect", slice_id=sid, detail="events")["items"]
    c.resource(f"slices/{sid}/layers/20")
    c.call("render_view", slice_id=sid, layer=20)
    if os.getenv("SLICER_SCREENSHOTS"):
        (Path(os.environ["SLICER_SCREENSHOTS"]) / "mcp-layer.png").write_bytes(c.client.image)
    for fmt, path in [("gcode", "tag.gcode"), ("stl", "tag.stl"), ("package", "job.3mf"),
                      ("generic", "generic.3mf"), ("vendor", "vendor.3mf"), ("setup", "settings.json"), ("paths", "paths.obj")]:
        c.call("export_file", **revision(p), format=fmt, path=path, slice_id=sid)
        assert (root / path).stat().st_size
    with zipfile.ZipFile(root / "job.3mf") as job_file:
        assert any(job_file.read(name) == (root / "tag.gcode").read_bytes()
                   for name in job_file.namelist() if name.endswith(".gcode"))
    external = c.call("viewer_open", path="tag.gcode")
    assert external["layers"] == 20
    for item in [sid, external["slice_id"]]:
        c.call("print_request_review", True, slice_id=item, printer_id="mock", **revision(p))
        c.call("print_start_unattended", True, slice_id=item, printer_id="mock", **revision(p))
    assert c.call("capabilities")["printing"] == {"granted": False}
    for action in ("discover", "last", "camera", "light", "status", "pause"):
        c.call("printer_request", True, action=action)
    return p, target, sid


def edit_coverage(c, p, original, sid):
    """Exercise every edit schema against the same immutable starting revision."""
    checked = set()

    def preview(*operations, fail=False):
        result = c.call("edit_preview", fail, **revision(p), operations=operations)
        if not fail:
            checked.update(op["op"] for op in operations)
        return result

    def commit(result, operation_id, **kwargs):
        return c.call("edit_commit", **revision(p), draft_id=result["draft_id"],
                      operation_id=operation_id, **kwargs)

    def shape(kind="box", alias="base", **extra):
        return {"op": "shape", "kind": kind, "as": alias, **extra}

    def edit(op, target="base", **extra):
        return {"op": op, "target": target, **extra}

    def plate(**extra):
        return dict(op="add_plate", **extra)

    fields = c.call("capabilities", op="shape")["properties"]
    defaults = c.call("capabilities", topic="geometry")["defaults_mm"]
    assert set(defaults) == set(fields["kind"]["enum"])
    for kind, dims in defaults.items():
        plain = preview(plate(), shape(kind), {"op": "arrange", "rotate": True, "distribute": True})
        explicit = preview(plate(), shape(kind, **dims), {"op": "arrange", "rotate": True, "distribute": True})
        assert plain["models"][0]["bounds"] == explicit["models"][0]["bounds"]
    assert fields["as"]["maxLength"] == 35
    preview(plate(), shape(alias="a" * 35))
    preview(plate(), shape(alias="a" * 36), fail=True)
    for invalid in [shape("cylinder", radius_mm=3), shape("sphere", height_mm=5), shape("box", wall_mm=2),
                    shape("tube", length_mm=3), shape("tray", hole_mm=3)]:
        assert "width_mm" in preview(plate(), invalid, fail=True)["error"]
    for op in ("hole", "join", "pocket"):
        assert "radius_mm" in preview(plate(), shape(), edit(op, kind="cylinder", radius_mm=3), fail=True)["error"]
    scripts = c.call("capabilities", op="commands")["properties"]["values"]
    assert scripts["additionalProperties"] is False and len(scripts["properties"]) == 6
    preview({"op": "commands", "values": dict.fromkeys(scripts["properties"], "; test")})
    assert "start_gcode" in preview({"op": "commands", "values": {"start_gcode": "; test"}}, fail=True)["error"]
    for op in ["union", "subtract", "intersect"]:
        preview(plate(), shape(), shape("cylinder", "tool", position_mm=[138, 130, 0]), edit(op, others=["tool"]))
    preview(plate(), shape(), shape("cylinder", "other", position_mm=[160, 130, 0]),
            edit("group", others=["other"]), edit("split"))
    preview(plate(), shape(), shape("cylinder", "other", width_mm=5, position_mm=[139, 130, 0]),
            edit("assemble", others=["other"]), edit("volume", index=1, role="modifier", delta_mm=[1, 0, 0],
                                                      settings={"sparse_infill_density": "40"}))
    preview(plate(), shape(), shape("cylinder", "other", width_mm=5, height_mm=3),
            edit("stack", "other", base="base"), edit("assemble", others=["other"]), edit("separate"))
    for op in ["hole", "pocket", "join"]:
        preview(plate(), shape(), edit(op, kind="cylinder", width_mm=5, height_mm=2))
    preview(plate(), shape(), edit("engrave", text="K", height_mm=5), edit("orient"), edit("clean"),
            edit("simplify", tolerance_mm=.01), edit("resize", factors=[-1, 1, 1]))
    preview(plate(), shape(), edit("emboss", text="K", height_mm=5))
    preview(plate(), shape(), edit("cut", count=3))
    preview(plate(), shape(), edit("cut", offset_mm=10, axis="z", pin_mm=3))
    preview(plate(), shape(), edit("ear", xy_mm=[140, 140]))
    preview(plate(), {"op": "text", "text": "OK", "style": "mono"})
    preview(plate(), shape(), edit("adaptive", fine_mm=.12, coarse_mm=.24, smoothing=1),
            edit("curve", points=[[0, .2], [1, .16]]),
            edit("ranges", ranges=[dict(low_mm=1, high_mm=10, settings={"wall_loops": "4"})]))
    preview(plate(), shape(), edit("transform", rotation_deg=[0, 0, 90], slot=2),
            {"op": "material", "slot": 2, "color": "#2080FF"},
            {"op": "order", "first": [2, 1], "later": [dict(slots=[1, 2], **{"from": 2, "to": 5})]},
            {"op": "purge", "tower_mm": [20, 200], "matrix": [{"from": 1, "to": 2, "mm3": 120}]})
    preview(plate(), shape(), edit("refine", levels=2), edit("paint", facet=0, mark=8, mode="coplanar"))
    loss = preview(plate(), shape(), edit("paint", facet=0, mark=1), edit("cut", count=2))
    assert loss["warnings"]
    commit(loss, "warnings", fail=True)
    preview(plate(), shape(), {"op": "plate", "locked": True}, edit("delete"), fail=True)
    preview(plate(), shape(), {"op": "plate", "name": "First"}, {"op": "duplicate_plate", "as": "second"},
            {"op": "remove_plate"}, plate(**{"as": "new"}), {"op": "select_plate", "plate_id": "new"})
    preview(plate(), shape(), edit("duplicate", count=2, **{"as": "copy"}),
            edit("reorder", "copy", index=0), edit("delete", "copy"))
    preview(plate(), {"op": "import", "path": "tag.stl", "as": "model"},
            edit("replace", "model", path="tag.stl"), {"op": "setup", "path": "settings.json"})
    preview({"op": "profile", "machine": "Anycubic Kobra 4 0.4 nozzle"},
            {"op": "settings", "scope": "plate", "values": {"wall_loops": "3"}})
    single = "Anycubic Kobra 2 Max 0.4 nozzle"
    multi = "Anycubic Kobra S1 0.4 nozzle"
    profiles = c.call("profiles_list", machine=single)
    machines = {m["machine"]: m for m in profiles["machines"]}
    assert not profiles["compatible_slots"] and not machines[single]["lan_printing"]
    assert machines[multi]["lan_printing"] and machines[multi]["automatic_filament_changes"]
    assert c.call("profiles_list", machine=multi)["compatible_slots"]
    switched = preview({"op": "profile", "machine": single},
                       {"op": "settings", "scope": "plate", "values": {"nozzle_temperature": "210"}})
    assert len(switched["materials"]) == 1
    switched = preview({"op": "profile", "machine": multi}, plate(), shape(), edit("transform", slot=2))
    assert len(switched["materials"]) == 8
    preview({"op": "calibration", "key": "filament_flow_ratio", "middle": .95, "step": .01})
    preview({"op": "settings", "scope": "global", "values": {"wall_loops": "-2"}}, fail=True)
    preview({"op": "settings", "scope": "global", "values": {"commands_approved": "1"}}, fail=True)
    assert c.call("project_inspect")["models"][0]["id"] == original
    assert c.call("slice_inspect", slice_id=sid)["layers"] == 20
    added = preview(plate(), shape("cylinder", height_mm=2))
    assert added["invalidated"] == []
    p = commit(added, "second")
    assert c.call("slice_inspect", slice_id=sid)["layers"] == 20
    result = collect(c, c.call("slice_start", **revision(p), all=True))
    assert result["state"] == "complete" and len(result["slices"]) == 2, result
    first, second = [s["slice_id"] for s in result["slices"]]
    c.call("slice_inspect", True, slice_id=sid)
    pending = preview({"op": "layer_action", "z_mm": .4, "code": "; review test"},
                      {"op": "commands", "values": {"template_custom_gcode": "; review test"}})
    assert pending["commands_require_review"] and pending["invalidated"] == [first, second]
    p = commit(pending, "commands")
    assert collect(c, c.call("slice_start", **revision(p)))["state"] == "failed"
    p = c.call("history_move", **revision(p), direction="undo")
    p = commit(preview({"op": "layer_action", "z_mm": .4, "code": "; review test"}), "layer-only")
    assert collect(c, c.call("slice_start", **revision(p), all=True))["state"] == "failed"
    assert all("slice_id" not in plate for plate in c.call("project_inspect")["plates"])
    c.call("project_new", True, **revision(p))
    empty = c.call("project_new", **revision(p), discard=True)
    assert not c.call("project_inspect")["models"]
    copied = c.call("project_open", **revision(empty), path="generic.3mf")
    imported = c.call("project_inspect")
    assert copied["foreign_copy"] and copied["generation"] == empty["generation"] + 1
    assert imported["dirty"] and not imported["can_undo"] and not imported["can_redo"]
    c.call("history_move", True, **revision(imported), direction="undo")
    c.call("project_new", True, **revision(imported))
    assert checked == set(c.call("capabilities")["operations"]), checked ^ set(c.call("capabilities")["operations"])


def installed_engine():
    engine = os.getenv("ANYCUBIC_ENGINE")
    profiles = os.getenv("ANYCUBIC_PROFILES")
    if sys.platform == "darwin":
        def bundled(app, saved=False):
            info = app / "Contents/Info.plist"
            if not info.is_file():
                return None
            metadata = plistlib.loads(info.read_bytes())
            if saved and metadata.get("CFBundleIdentifier") != "com.anycubic.anycubicslicer":
                return None
            binary = app / "Contents/MacOS" / metadata["CFBundleExecutable"]
            return binary if binary.is_file() and Path(profiles or app / "Contents/Resources/profiles/Anycubic").is_dir() else None

        path = Path(engine) if engine else None
        if path and path.suffix == ".app":
            path = bundled(path)
        elif not path:
            # Like the app, prefer the one chosen at first launch while it works.
            preference = Path(os.getenv("XDG_CONFIG_HOME") or Path.home() / ".config") / "slicer-klein/anycubic-app"
            if preference.is_file():
                path = bundled(Path(preference.read_text(encoding="utf-8").rstrip("\n")), saved=True)
            for name in ("AnycubicSlicerNext.app", "Anycubic Slicer Next.app"):
                path = path or bundled(Path("/Applications") / name)
        if not path:
            return None
        profiles = profiles or path.parent.parent / "Resources/profiles/Anycubic"
    else:
        path = Path(engine or "/usr/bin/AnycubicSlicerNext")
        profiles = profiles or "/usr/share/AnycubicSlicerNext/resources/profiles/Anycubic"
    return path.absolute() if path.is_file() and Path(profiles).is_dir() else None


if __name__ == "__main__":
    # Keep socket paths short. Test file grants in the build tree so they
    # also exercise publication across volumes when TMPDIR is a separate mount.
    parent = "/tmp" if "--ipc" in sys.argv else Path.cwd() if "--files" in sys.argv else None
    with tempfile.TemporaryDirectory(dir=parent) as folder:
        root = Path(folder) / "exchange"
        root.mkdir(mode=0o700)
        client = Client(sys.argv[1], root)
        try:
            protocol(client)
            if "--ipc" in sys.argv:
                ipc(client, root)
            elif "--files" in sys.argv:
                pinned_directory(client, root)
                named_export(client, root)
            elif "--protocol" not in sys.argv:
                engine = installed_engine()
                if not engine:
                    sys.exit(77)
                isolation(client, root)
                named_export(client, root)
                compatibility(client, root, engine)
                workspace = Workspace(client)
                edit_coverage(workspace, *project(workspace, root))
        finally:
            client.close()
