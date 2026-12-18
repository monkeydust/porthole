"""Folder streamer for the Radar 360 photo viewer.

Sends photos from a folder on this computer to the device, one at a time, each
fitted to the round 360x360 screen. Nothing is stored on the device.

Which folder, the zoom, the order and start/stop are chosen on the device's
own page (http://radar.local). This program follows those settings, with one
restriction that can only be changed here: it will only read folders inside
the parent folder set on its local page.

  python photo_server.py            # local page: http://localhost:8360

This program only makes outgoing connections to the device. Its local page
listens on this computer alone (127.0.0.1).
"""
import io
import json
import math
import os
import random
import threading
import time
import unicodedata
import urllib.error
import urllib.parse
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from PIL import Image, ImageEnhance, ImageFilter, ImageOps

PORT = 8360
SIZE = 360
EXTENSIONS = {".jpg", ".jpeg", ".png", ".webp", ".bmp", ".gif", ".tif", ".tiff"}
HERE = Path(__file__).resolve().parent
CONFIG_PATH = HERE / "config.json"
PAGE_PATH = HERE / "setup.html"
MAX_FOLDERS = 80        # how many folders are offered on the device's page
FOLDER_DEPTH = 3        # how deep below the parent folder they are listed
REPORT_BYTES = 3800     # the device accepts reports up to 4 KB

DEFAULTS = {"root": str(Path.home() / "Pictures"), "device": "radar.local"}

config = dict(DEFAULTS)
state = {"status": "Starting…", "device": "unknown", "settings": None, "last": "", "count": 0, "folder_ok": False}
last_sent = None  # (path, jpeg bytes)
wake = threading.Event()


def load_config():
    if CONFIG_PATH.exists():
        try:
            config.update({k: v for k, v in json.loads(CONFIG_PATH.read_text("utf-8")).items() if k in DEFAULTS})
        except (OSError, ValueError):
            pass


def save_config():
    CONFIG_PATH.write_text(json.dumps(config, indent=2), "utf-8")


def root_path():
    root = Path(config["root"]) if config["root"] else None
    return root.resolve() if root and root.is_dir() else None


def resolve_folder(relative):
    """The folder the device asked for, or None if it is missing or outside the parent folder."""
    root = root_path()
    if root is None:
        return None
    try:
        folder = (root / relative).resolve()
    except (OSError, ValueError):
        return None
    if folder != root and root not in folder.parents:
        return None  # "..", an absolute path or a link leading out of the parent folder
    return folder if folder.is_dir() else None


def list_folders():
    """Folders below the parent folder, as forward-slash paths; "" is the parent itself."""
    root = root_path()
    if root is None:
        return []
    found = [""]
    for current, dirs, _files in os.walk(root):
        dirs[:] = sorted(d for d in dirs if not d.startswith((".", "$")))
        depth = len(Path(current).relative_to(root).parts)
        if depth >= FOLDER_DEPTH:
            dirs[:] = []
        for d in dirs:
            found.append((Path(current) / d).relative_to(root).as_posix())
            if len(found) >= MAX_FOLDERS:
                return found
    return found


def list_photos(folder, subfolders):
    walker = folder.rglob("*") if subfolders else folder.glob("*")
    return sorted(p for p in walker if p.is_file() and p.suffix.lower() in EXTENSIONS)


def render(path, zoom, blur):
    """Returns the photo as a baseline 360x360 JPEG (the device cannot decode progressive ones).

    Zoom 100 scales the photo to cover the round screen; zoom 0 shrinks it until
    the whole photo fits inside the circle. Values in between interpolate.
    """
    with Image.open(path) as im:
        im.draft("RGB", (SIZE * 4, SIZE * 4))  # faster decoding of large JPEGs
        im = ImageOps.exif_transpose(im).convert("RGB")
        w, h = im.size
        fill, whole = SIZE / min(w, h), SIZE / math.hypot(w, h)
        scale = whole + (fill - whole) * (zoom / 100)
        nw, nh = max(1, round(w * scale)), max(1, round(h * scale))

        if blur and zoom < 100:
            # A blurred, darkened copy of the photo fills the space around it.
            canvas = ImageOps.fit(im, (SIZE, SIZE), Image.BILINEAR).filter(ImageFilter.GaussianBlur(16))
            canvas = ImageEnhance.Brightness(canvas).enhance(0.45)
        else:
            canvas = Image.new("RGB", (SIZE, SIZE), (0, 0, 0))
        canvas.paste(im.resize((nw, nh), Image.LANCZOS), ((SIZE - nw) // 2, (SIZE - nh) // 2))

        out = io.BytesIO()
        canvas.save(out, "JPEG", quality=88, progressive=False, optimize=False)
        return out.getvalue()


def device_request(path, body=None, ctype="application/json"):
    url = "http://%s%s" % (config["device"], path)
    req = urllib.request.Request(url, data=body, method="GET" if body is None else "POST",
                                 headers={} if body is None else {"Content-Type": ctype})
    with urllib.request.urlopen(req, timeout=10) as r:
        return r.read()


def screen_title(path):
    """The photo's name as the device's name card can draw it: plain ASCII, no extension."""
    text = unicodedata.normalize("NFKD", path.stem)
    text = "".join(c if " " <= c <= "~" else " " for c in text if not unicodedata.combining(c))
    text = " ".join(text.replace("_", " ").split()).strip(" -,.")
    if len(text) > 110:  # longer names scroll on the device; this only bounds the request
        text = text[:110].rsplit(" ", 1)[0].rstrip(" -,.") + "..."
    return text or "Untitled"


def build_report(folders):
    """The status sent to the device, trimmed so it fits the device's 4 KB limit."""
    root = root_path()
    report = {"root": root.name if root else "(not set)", "folders": folders, "count": state["count"],
              "folder_ok": state["folder_ok"], "status": state["status"], "last": state["last"]}
    while len(json.dumps(report).encode()) > REPORT_BYTES and report["folders"]:
        report["folders"] = report["folders"][:-5]
    return json.dumps(report).encode()


def stream_loop():
    """Follows the settings held on the device and sends it photos."""
    global last_sent
    seen = None          # (boot, rev) of the settings last acted on
    seen_next = None     # the device's "next photo now" counter
    queue = []           # photos still to be shown in this pass
    current = None       # rendered photo waiting to be sent (kept if a send fails)
    send_at = 0.0        # when the next photo is due
    report_at = 0.0
    folders, folders_at = [], 0.0

    while True:
        wake.wait(1.0)
        wake.clear()
        now = time.monotonic()
        try:
            s = json.loads(device_request("/api/stream"))
        except urllib.error.HTTPError:
            state.update(device="radar", status="The device is showing the radar, not the photo viewer.", settings=None)
            seen = None
            time.sleep(4)
            continue
        except (OSError, ValueError) as e:
            state.update(device="unreachable", settings=None,
                         status="Cannot reach the device at %s (%s)." % (config["device"], getattr(e, "reason", e)))
            seen = None
            time.sleep(4)
            continue
        state.update(device="viewer", settings=s)

        key = (s["boot"], s["rev"])
        if key != seen:  # a setting changed, or the device restarted
            seen, queue, current, send_at = key, [], None, 0.0
            report_at = 0.0
        if s["next"] != seen_next:
            if seen_next is not None:
                current, send_at = None, 0.0
            seen_next = s["next"]

        # The name card is up on the device (its button was pressed): let that photo stay a while.
        if s.get("busy_s"):
            send_at = max(send_at, now + int(s["busy_s"]))

        folder = resolve_folder(s["folder"])
        state["folder_ok"] = folder is not None
        if now - folders_at > 30:
            folders, folders_at = list_folders(), now

        if folder is None:
            state["count"] = 0
            if root_path() is None:
                state["status"] = "The parent folder set on the PC does not exist."
            else:
                state["status"] = "That folder is not inside the parent folder set on the PC."
        elif not s["on"]:
            if report_at == 0.0:
                state["count"] = len(list_photos(folder, s["subfolders"]))
            state["status"] = "Not streaming."
        elif now >= send_at:
            if current is None:
                if not queue:
                    queue = list_photos(folder, s["subfolders"])
                    state["count"] = len(queue)
                    if s["order"] == "shuffle":
                        random.shuffle(queue)
                while queue and current is None:
                    path = queue.pop(0)
                    try:
                        current = (path, render(path, s["zoom"], s["background"] == "blur"))
                    except (OSError, ValueError):
                        continue  # unreadable file: skip it
            if current is None:
                state["status"] = "No photos found in that folder."
                send_at = now + 10
            else:
                # The device keeps a streamed photo for `hold` seconds, then returns to
                # its own photos; three intervals covers a slow or missed send.
                hold = max(30, int(s["interval"]) * 3)
                try:
                    device_request("/stream?hold=%d&title=%s" % (hold, urllib.parse.quote(screen_title(current[0]), safe="")),
                                   current[1], "image/jpeg")
                    last_sent = current
                    state["last"] = current[0].name
                    state["status"] = "Streaming. Last sent %s at %s." % (current[0].name, time.strftime("%H:%M:%S"))
                    current, send_at = None, now + int(s["interval"])
                except (OSError, urllib.error.URLError) as e:
                    state["status"] = "Could not send a photo (%s)." % getattr(e, "reason", e)
                    send_at = now + 5
                report_at = 0.0

        if now - report_at > 5:
            try:
                device_request("/api/stream-status", build_report(folders))
                report_at = now
            except (OSError, urllib.error.URLError):
                pass


class Handler(BaseHTTPRequestHandler):
    server_version = "RadarPhotos/3"

    def log_message(self, fmt, *args):
        pass

    def send(self, code, body, ctype="application/json"):
        if isinstance(body, (dict, list)):
            body = json.dumps(body).encode()
        elif isinstance(body, str):
            body = body.encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def page_state(self):
        return {"root": config["root"], "root_ok": root_path() is not None, "device": config["device"],
                "device_state": state["device"], "status": state["status"], "settings": state["settings"],
                "count": state["count"], "last": str(last_sent[0]) if last_sent else ""}

    def do_GET(self):
        path = self.path.split("?")[0]
        if path == "/":
            return self.send(200, PAGE_PATH.read_bytes(), "text/html; charset=utf-8")
        if path == "/api/state":
            return self.send(200, self.page_state())
        if path == "/preview.jpg":
            if not last_sent:
                return self.send(404, {"error": "nothing sent yet"})
            return self.send(200, last_sent[1], "image/jpeg")
        self.send(404, {"error": "not found"})

    def do_POST(self):
        if self.path.split("?")[0] != "/api/config":
            return self.send(404, {"error": "not found"})
        length = int(self.headers.get("Content-Length") or 0)
        try:
            body = json.loads(self.rfile.read(length) or b"{}") if length else {}
        except ValueError:
            return self.send(400, {"error": "bad JSON"})
        if "root" in body:
            config["root"] = str(body["root"]).strip().strip('"')
        if "device" in body:
            config["device"] = str(body["device"]).strip() or DEFAULTS["device"]
        save_config()
        wake.set()
        self.send(200, self.page_state())


def main():
    load_config()
    threading.Thread(target=stream_loop, daemon=True).start()
    server = ThreadingHTTPServer(("127.0.0.1", PORT), Handler)
    print("Radar folder streamer running. Local page: http://localhost:%d" % PORT, flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
