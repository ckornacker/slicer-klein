"""Private GTK helper for Anycubic LAN mode. One request per invocation.

The first line on stdin is JSON. Only a confirmed start includes a body, the
exact preview bytes. stdout carries bounded, redacted reports or camera frames.
See anycubic-lan docs/PROTOCOL.md sections 7.2–7.3 for the printer messages.
"""
import asyncio
from contextlib import asynccontextmanager, suppress
from enum import StrEnum
import hashlib
import ipaddress
import json
from pathlib import PurePosixPath
import secrets
import signal
import socket
import sys
import tempfile

NETWORKS = tuple(map(ipaddress.ip_network, ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16")))
MAX_JOB = 512 * 1024 * 1024
CHUNK = 128 * 1024
SPOOL = "external"
KOBRA_4 = 20028


class Problem(Exception):
    """Only these short, local codes may cross the subprocess boundary."""


def addresses(raw):
    items = list(dict.fromkeys(raw.replace(",", " ").split()))
    if not 1 <= len(items) <= 16:
        raise ValueError
    for item in items:
        addr = ipaddress.IPv4Address(item)
        if not any(addr in network for network in NETWORKS):
            raise ValueError
    return items


def label(value):
    return " ".join(str(value or "").split())[:100].replace("\0", "")


def fingerprint(*values):
    return hashlib.sha256(json.dumps(values).encode()).hexdigest()


def is_kobra4(model):
    name = "".join(model.lower().split()).removeprefix("anycubic")
    return name in ("kobra4", "kobra4combo")


def color_text(rgb):
    if rgb and len(rgb) == 3 and all(type(c) is int and 0 <= c < 256 for c in rgb):
        return "#%02X%02X%02X" % tuple(rgb)
    return ""


def snapshot(address, model, state):
    job = state.job
    metrics = {}
    for key, value in (
        ("bed", state.temperatures.bed),
        ("nozzle", state.temperatures.nozzle),
        ("progress", job.progress if job else None),
        ("minutes", job.remain_time if job else None),
        ("layer", job.current_layer if job else None),
        ("total", job.total_layers if job else None),
        ("error", state.last_error_code),
    ):
        if isinstance(value, (int, float)) and abs(value) < 1e9:
            metrics[key] = value
    slots = []
    for box in state.ace_boxes[:2]:
        for slot in box.slots[:4]:
            if slot.edit_status == 2 or slot.index not in range(4) or box.id not in range(4):
                continue
            slots.append(dict(box=box.id, index=slot.index, material=label(slot.material).upper(),
                              color=color_text(slot.color)))
    previous = state.last_job
    return dict(address=address, model=label(model), name=label(state.printer_name),
                firmware=label(state.firmware_version), status=state.status.value,
                job=label(job.filename) if job else "", metrics=metrics, slots=slots,
                previous=label(previous.filename) if previous else "",
                previous_state=label(previous.state) if previous else "",
                camera=bool(state.camera_url and state.has_camera is not False))


def report_for(client):
    info, state = client.connection, client.state
    model = info.discovery.model_name or state.model or info.model_name
    result = snapshot(info.host, model, state)
    job = state.job
    result["device"] = fingerprint(info.model_id, info.serial or info.mac or info.device_id)
    result["kobra"] = info.model_id == KOBRA_4 and all(
        is_kobra4(name) for name in (info.discovery.model_name, state.model) if name)
    result["task"] = (fingerprint(job.task_id, job.filename, job.local_task or "")
                      if job and job.filename and job.task_id is not None and not job.is_finished else "")
    return result


class PrinterSession:
    """Constrain discovery and control requests to the selected printer."""

    def __init__(self, session, address):
        self.session = session
        self.address = address

    def request(self, method, url, **kwargs):
        path = {"GET": "/info", "POST": "/ctrl"}[method]
        if (url.scheme != "http" or url.host != self.address or url.port != 18910
                or url.path != path or url.user is not None):
            raise ValueError
        return self.session.request(method, url, allow_redirects=False, **kwargs)


@asynccontextmanager
async def connect(address, session):
    from anycubic_lan import AnycubicLanClient, LanModeDisabledError, handshake

    addresses(address)
    async with asyncio.timeout(15):
        try:
            info = await handshake(PrinterSession(session, address), address, request_timeout=5)
        except LanModeDisabledError:
            raise Problem("cloud") from None
        if info.credentials.host != address or info.credentials.port != 9883:
            raise ValueError
        client = AnycubicLanClient(info, connect_timeout=6)
    try:
        async with asyncio.timeout(10):
            await client.connect()
            # Allow the initial info, peripheral and ACE reports to arrive.
            await asyncio.sleep(2.5)
            if not client.is_connected or client.state.printer_state is None:
                raise ConnectionError
        yield client
    finally:
        # A disconnect failure cannot undo an already-confirmed command.
        with suppress(Exception):
            await client.disconnect()


async def query(address, session):
    async with connect(address, session) as client:
        return report_for(client)


async def collect(address, session):
    try:
        return await asyncio.wait_for(query(address, session), 20)
    except Problem as problem:
        return dict(address=address, status="unavailable", reason=problem.args[0])
    except Exception:
        return dict(address=address, status="unavailable")


def candidate(packet, peer):
    if peer[1] != 1900 or (packet and b"ac:3dprinter" not in packet.lower() and b":18910/" not in packet):
        return False
    try:
        return addresses(peer[0]) == [peer[0]]
    except ValueError:
        return False


async def discover():
    # One local SSDP request. Never follow a LOCATION or probe a subnet.
    loop = asyncio.get_running_loop()
    request = (b"M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\n"
               b'MAN: "ssdp:discover"\r\nMX: 1\r\nST: ac:3dprinter:\r\n\r\n')
    found = set()
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.setblocking(False)
        sock.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 1)
        await loop.sock_sendto(sock, request, ("239.255.255.250", 1900))
        try:
            async with asyncio.timeout(2):
                for _ in range(64):
                    packet, peer = await loop.sock_recvfrom(sock, 2048)
                    if candidate(packet, peer):
                        found.add(peer[0])
                    if len(found) == 16:
                        break
        except TimeoutError:
            pass
    return sorted(found)


def validate_device(client, request):
    report = report_for(client)
    if not client.is_connected or not report["kobra"] or report["device"] != request["device"]:
        raise Problem("changed")
    return report


def mapping(client, request, paints):
    report = validate_device(client, request)
    if report["status"] != "idle" or "error" in report["metrics"]:
        raise Problem("busy")
    targets = request["targets"]
    if not paints or len(paints) != len(targets):
        raise Problem("filament")
    if targets == [SPOOL]:
        holder = client.state.external_filament_box or {}
        if holder.get("loaded") == 0 or (holder.get("type") and
                label(holder["type"]).upper() != paints[0]["material_type"].upper()):
            raise Problem("filament")
        return {"use_ams": False, "ams_box_mapping": []}

    # Only the first ACE's slot numbering is established on Kobra 4.
    slots = [slot for slot in report["slots"] if slot["box"] == 0]
    entries = []
    used = set()
    for paint, target in zip(paints, targets):
        if (target not in slots or target["index"] in used or not target["color"] or target["material"] == "TPU"
                or target["material"] != paint["material_type"].upper()):
            raise Problem("filament")
        used.add(target["index"])
        entries.append(dict(paint, ams_index=target["index"], ams_color=list(bytes.fromhex(target["color"][1:]))))
    return {"use_ams": True, "ams_box_mapping": entries}


def spool(source, output, request):
    """Read exactly one slice, keeping large jobs off the Python heap."""
    size = request["size"]
    if type(size) is not int or not 0 < size <= MAX_JOB:
        raise Problem("slice")
    digest = hashlib.md5(usedforsecurity=False)  # Firmware transfer checksum
    left = size
    while left:
        data = source.read(min(left, CHUNK))
        if not data:
            raise Problem("slice")
        digest.update(data)
        output.write(data)
        left -= len(data)
    if source.read(1):
        raise Problem("slice")
    output.seek(0)
    header = output.read(CHUNK).partition(b"; HEADER_BLOCK_END")[0]
    output.seek(max(0, size - 2 * CHUNK))
    footer = output.read().splitlines()
    machine = request["machine"]
    if (machine not in [f"Anycubic Kobra 4 {d} nozzle" for d in ("0.25", "0.4", "0.6", "0.8")]
            or b"; printer_model = Anycubic Kobra 4" not in footer
            or b"; printer_settings_id = " + machine.encode() not in footer
            or b"; nozzle_diameter = " + machine.split()[3].encode() not in footer):
        raise Problem("slice")
    prefix = b"; paint_info = "
    paints = json.loads(next((line[len(prefix):] for line in header.splitlines() if line.startswith(prefix)), b"null"))
    if not isinstance(paints, list) or not 1 <= len(paints) <= 4 or paints != request["paints"]:
        raise Problem("slice")
    indices = set()
    for item in paints:
        index = item["paint_index"]
        if (type(index) is not int or index not in range(8) or index in indices
                or not color_text(item["paint_color"]) or not item["material_type"]
                or set(item) != {"paint_index", "paint_color", "material_type"}):
            raise Problem("slice")
        indices.add(index)
    return digest.hexdigest(), paints


def local_address(address):
    # Consult the routing table without sending a datagram.
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.connect((address, 18910))
        return addresses(sock.getsockname()[0])[0]


@asynccontextmanager
async def offer(address, filename, file, size, progress):
    """Ephemeral, single-use HTTP endpoint for the printer's download."""
    from aiohttp import web

    local = local_address(address)
    path = "/" + secrets.token_hex(16) + "/" + filename
    complete = asyncio.Event()
    claimed = False

    async def download(request):
        nonlocal claimed
        if request.remote != address or claimed:
            raise web.HTTPForbidden()
        claimed = True
        response = web.StreamResponse(headers={"Content-Type": "application/octet-stream", "Connection": "close"})
        response.content_length = size
        await response.prepare(request)
        file.seek(0)
        percent = 0
        while data := file.read(CHUNK):
            await response.write(data)
            current = file.tell() * 100 // size
            if current > percent:
                percent = current
                progress(percent)
        await response.write_eof()
        complete.set()
        return response

    app = web.Application()
    app.router.add_get(path, download, allow_head=False)
    runner = web.AppRunner(app, access_log=None, shutdown_timeout=1)
    await runner.setup()
    try:
        await web.TCPSite(runner, local, 0).start()
        yield f"http://{local}:{runner.addresses[0][1]}{path}", complete
    finally:
        await runner.cleanup()


async def wait_for_job(client, filename, complete, seconds):
    from anycubic_lan import ReportKind, PrintStatus

    deadline = asyncio.get_running_loop().time() + seconds
    while asyncio.get_running_loop().time() < deadline:
        state = client.state
        if not client.is_connected:
            break
        if state.last_error_code:
            raise Problem("refused", state.last_error_code)
        job = state.job
        if complete.is_set() and job and PurePosixPath(job.filename or "").name == filename:
            if job.is_finished:
                break
            if (job.state in ("preheating", "auto_leveling", "printing") or
                    job.print_status in (PrintStatus.PREHEATING, PrintStatus.LEVELLING, PrintStatus.PRINTING)):
                return report_for(client)
        await asyncio.sleep(1)
        await client.query(ReportKind.INFO)
    raise Problem("uncertain")


async def start(client, request, file, digest, paints, progress):
    from anycubic_lan import ReportKind

    filename = "Plate" + secrets.token_hex(5) + ".gcode"
    async with offer(request["address"], filename, file, request["size"], progress) as (url, complete):
        data = dict(taskid="-1", url=url, md5=digest, filesize=request["size"], filename=filename,
                    filepath="/", filetype=0, project_type=1, file_key="", file_name="",
                    task_settings={"ai_detect": 0, "camera_timelapse": 0},
                    ams_settings=mapping(client, request, paints))
        try:
            # One start, never retried. A publish receipt alone proves nothing.
            await client.send_command(ReportKind.PRINT, "start", data)
            return await wait_for_job(client, filename, complete, 120)
        except Problem:
            raise
        except Exception:
            raise Problem("uncertain") from None


async def control(client, request):
    action = request["op"]
    expected, desired = {"pause": (("printing",), "paused"), "resume": (("paused",), "printing"),
                         "stop": (("printing", "paused"), "idle")}[action]
    report = validate_device(client, request)
    if (not report["task"] or report["task"] != request["task"] or
            report["status"] not in expected):
        raise Problem("changed")
    try:
        await getattr(client, action)()
        return await wait_for_control(client, request, desired)
    except Problem:
        raise
    except Exception:
        raise Problem("uncertain") from None


async def wait_for_control(client, request, desired):
    from anycubic_lan import ReportKind

    for _ in range(10):
        await asyncio.sleep(1)
        await client.query(ReportKind.INFO)
        report = report_for(client)
        if report["status"] == desired and (request["op"] == "stop" or report["task"] == request["task"]):
            return report
        if "error" in report["metrics"] and report["metrics"]["error"] != 10601:
            raise Problem("refused", report["metrics"]["error"])
    raise Problem("uncertain")


def emit(data):
    print(json.dumps(data, allow_nan=False, separators=(",", ":")), flush=True)


async def watch(client, request):
    from anycubic_lan import ReportKind
    while True:
        report = validate_device(client, request)
        emit(report)
        await asyncio.sleep(5)
        # A silent device must not keep showing its last known readings.
        old = client.state
        await client.query(ReportKind.INFO)
        await client.query(ReportKind.TEMPERATURE)
        await client.query(ReportKind.MULTI_COLOR_BOX)
        for _ in range(10):
            await asyncio.sleep(0.3)
            if client.state is not old:
                break
        else:
            raise ConnectionError


class Video(StrEnum):
    # The pinned library accepts a kind with a string value. Its query enum
    # excludes video because capture is a command, never part of polling.
    CAPTURE = "video"


async def camera(client, request, session):
    import base64
    import aiohttp
    from yarl import URL

    if not validate_device(client, request)["camera"]:
        raise Problem("camera")
    url = URL(client.state.camera_url)
    if url.scheme != "http" or url.host != request["address"] or url.port != 18088 or url.user is not None:
        raise Problem("camera")
    # Keep the camera URL private and restrict the decoder to FLV from stdin.
    decoder = await asyncio.create_subprocess_exec(
        "ffmpeg", "-nostdin", "-loglevel", "error", "-protocol_whitelist", "pipe",
        "-f", "flv", "-i", "pipe:0", "-an", "-vf",
        "fps=4,scale=640:360:force_original_aspect_ratio=decrease,pad=640:360:(ow-iw)/2:(oh-ih)/2",
        "-pix_fmt", "rgb24", "-f", "rawvideo", "pipe:1",
        stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.DEVNULL)
    try:
        await client.send_command(Video.CAPTURE, "startCapture", {})
        await asyncio.sleep(0.6)
        timeout = aiohttp.ClientTimeout(total=None, sock_read=10, sock_connect=5)
        async with session.get(url, allow_redirects=False, timeout=timeout) as response:
            # Kobra 4 firmware can serve the live stream as Partial Content.
            if response.status not in (200, 206):
                raise Problem("camera")

            async def decode():
                try:
                    async for chunk in response.content.iter_chunked(65536):
                        decoder.stdin.write(chunk)
                        await decoder.stdin.drain()
                finally:
                    decoder.stdin.close()

            async with asyncio.TaskGroup() as group:
                group.create_task(decode())
                while client.is_connected:
                    async with asyncio.timeout(15):
                        frame = await decoder.stdout.readexactly(640 * 360 * 3)
                    emit({"frame": base64.b64encode(frame).decode("ascii")})
    finally:
        if decoder.returncode is None:
            decoder.kill()
        await decoder.communicate()


async def monitor(client, request, session, source):
    """Keep the live view and telemetry on the same printer connection."""
    reader = asyncio.StreamReader(limit=32)
    transport, _ = await asyncio.get_running_loop().connect_read_pipe(
        lambda: asyncio.StreamReaderProtocol(reader), source)

    async def stream_video():
        try:
            await camera(client, request, session)
        except Exception:
            emit({"camera_error": True})

    try:
        async with asyncio.TaskGroup() as group:
            status = group.create_task(watch(client, request))
            video = None
            while line := await reader.readline():
                if video:
                    video.cancel()
                    with suppress(asyncio.CancelledError):
                        await video
                    video = None
                if line == b"camera\n":
                    video = group.create_task(stream_video())
            if video:
                video.cancel()
            status.cancel()
    finally:
        transport.close()


async def run(request, session, source):
    op = request["op"]
    if op in ("check", "find"):
        hosts = await discover() if op == "find" else addresses(request["addresses"])
        reports = await asyncio.gather(*(collect(host, session) for host in hosts))
        if op == "find":
            reports = [r for r in reports if r["status"] != "unavailable" or r.get("reason") == "cloud"]
        return {"reports": reports}
    if op not in ("start", "pause", "resume", "stop", "watch"):
        raise ValueError
    address = request["address"]
    if addresses(address) != [address]:
        raise ValueError
    if op == "start":
        with tempfile.TemporaryFile() as output:
            digest, paints = spool(source, output, request)
            async with connect(address, session) as client:
                return await start(client, request, output, digest, paints,
                                   lambda value: emit({"transfer": value}))
    async with connect(address, session) as client:
        if op == "watch":
            return await monitor(client, request, session, source)
        return await control(client, request)


async def main():
    import aiohttp
    import anycubic_lan

    if anycubic_lan.__version__ != "0.1.3":
        raise ImportError
    # Do not let a buffered read consume subsequent camera controls.
    line = sys.stdin.buffer.raw.readline(16384)
    if not line.endswith(b"\n"):
        raise ValueError
    request = json.loads(line)
    op = request["op"]
    signal.alarm(165 if op == "start" else 0 if op == "watch" else 40)
    async with aiohttp.ClientSession(timeout=aiohttp.ClientTimeout(total=8), trust_env=False) as session:
        try:
            return await run(request, session, sys.stdin.buffer)
        except Problem as problem:
            return {"error": problem.args[0], "code": problem.args[1] if len(problem.args) > 1 else 0}
        except Exception:
            # URLs, credentials, raw reports and exception text stay in this process.
            return {"error": "unavailable"}


if __name__ == "__main__":
    signal.alarm(25)
    try:
        emit(asyncio.run(main()))
    except ImportError:
        sys.exit(3)
    except Exception:
        sys.exit(1)
