"""The Studio API (SPEC 7.2): loopback only, reached through the Window's /studio/api/v1 relay.

Every request must name this listener in Host and carry the shared secret the Studio writes at
start (0600 file in $XDG_RUNTIME_DIR/madoverse); the Window adds it when relaying, the local CLI
reads it. Requests the Window relays for a page (X-Madoverse-Via: window) may only import files
from the import folder.
"""

from __future__ import annotations

import fcntl
import hmac
import json
import os
import re
import secrets
import shutil
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, unquote, urlsplit

from . import VERSION
from .config import StudioConfig
from .importer import IMAGE_EXT, VIDEO_EXT, Importer
from .jobs import JobStore, TransitionError
from .library import Library
from . import window

PREFIX = "/studio/api/v1"
MAX_BODY = 1 << 20


def write_secret(path: Path) -> str:
    path.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    value = secrets.token_hex(16)  # 128 bits
    tmp = path.with_suffix(".tmp")
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "w") as f:
        f.write(value + "\n")
    os.replace(tmp, path)
    return value


def public_job(job: dict) -> dict:
    """A job as pages see it: no local paths."""
    source = {k: v for k, v in job["source"].items() if k != "path"}
    results = {}
    for stage, r in job["stage_results"].items():
        if isinstance(r, dict):
            results[stage] = {k: v for k, v in r.items() if k not in ("clip", "audio", "survey")}
            if "survey" in r:
                results[stage]["survey"] = {k: v for k, v in r["survey"].items() if k != "path"}
    return {**job, "source": source, "stage_results": results}


class Studio:
    def __init__(self, cfg: StudioConfig, store: JobStore, library: Library, importer: Importer):
        self.cfg, self.store, self.library, self.importer = cfg, store, library, importer
        self.secret = ""
        self.started = time.time()

    def candidates(self) -> list[dict]:
        out = []
        d = self.cfg.import_dir
        if not d.is_dir():
            return out
        jobs = {}
        for job in self.store.list(500):
            jobs.setdefault(job["source"].get("path"), []).append({"id": job["id"], "state": job["state"]})
        for p in sorted(d.iterdir()):
            if p.name.startswith(".") or not p.is_file() or p.suffix.lower() not in VIDEO_EXT | IMAGE_EXT:
                continue
            st = p.stat()
            if time.time() - st.st_mtime < 2:
                continue  # still being copied
            out.append({"name": p.name, "size_bytes": st.st_size, "modified": int(st.st_mtime),
                        "kind": "photo" if p.suffix.lower() in IMAGE_EXT else "video", "jobs": jobs.get(str(p.resolve()), [])})
        return out

    def status(self) -> dict:
        disk = shutil.disk_usage(self.cfg.library_dir)
        jobs = self.store.list(200)
        counts: dict[str, int] = {}
        for j in jobs:
            counts[j["state"]] = counts.get(j["state"], 0) + 1
        return {"ok": True, "version": VERSION, "uptime_s": round(time.time() - self.started), "active_job": self.importer.active,
                "job_states": counts, "import_dir": str(self.cfg.import_dir), "provider": self.importer.provider.describe(),
                "library": {"used_bytes": self.library.usage_bytes(), "quota_bytes": self.cfg.quota_bytes, "free_bytes": disk.free,
                            "trash_bytes": self.library.trash_bytes(), "min_free_bytes": self.cfg.min_free_bytes}}


class Handler(BaseHTTPRequestHandler):
    server_version = "madoverse-studio"
    studio: Studio

    def log_message(self, fmt, *args):  # no request log: paths and headers stay out of logs
        pass

    def _send(self, status: int, body, content_type: str = "application/json"):
        data = body if isinstance(body, bytes) else (json.dumps(body, ensure_ascii=False) + "\n").encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(data)

    def _error(self, status: int, message: str):
        self._send(status, {"error": message})

    def _checks(self) -> bool:
        port = self.server.server_address[1]
        host = self.headers.get("Host", "")
        if host not in (f"127.0.0.1:{port}", f"localhost:{port}"):
            self._error(403, "host not allowed")
            return False
        given = self.headers.get("X-Madoverse-Relay-Secret", "")
        if not given or not hmac.compare_digest(given.encode(), self.studio.secret.encode()):
            self._error(403, "only the Window's relay and the local CLI may call the Studio")
            return False
        return True

    def _body(self) -> dict:
        length = int(self.headers.get("Content-Length") or 0)
        if length > MAX_BODY:
            raise ValueError("request too large")
        raw = self.rfile.read(length) if length else b"{}"
        data = json.loads(raw.decode("utf-8") or "{}")
        if not isinstance(data, dict):
            raise ValueError("expected a JSON object")
        return data

    def do_GET(self):
        self._dispatch("GET")

    def do_POST(self):
        self._dispatch("POST")

    def do_PUT(self):
        self._error(405, "method not allowed")

    do_DELETE = do_PUT

    def _dispatch(self, method: str):
        if not self._checks():
            return
        url = urlsplit(self.path)
        path = unquote(url.path)
        if not path.startswith(PREFIX + "/"):
            return self._error(404, "not found")
        route = path[len(PREFIX):]
        query = parse_qs(url.query)
        s = self.studio
        try:
            if method == "GET":
                if route == "/health":
                    # The Window shows a short notice when an import finishes or needs a decision (SPEC 14.1).
                    attention = {state: [j["id"] for j in s.store.in_states((state,))] for state in ("preview_ready", "needs_decision")}
                    return self._send(200, {"ok": True, "version": VERSION, "attention": attention})
                if route == "/status":
                    return self._send(200, s.status())
                if route == "/candidates":
                    return self._send(200, {"import_dir": str(s.cfg.import_dir), "candidates": s.candidates()})
                if route == "/jobs":
                    limit = min(200, int(query.get("limit", ["50"])[0]))
                    return self._send(200, {"jobs": [public_job(j) for j in s.store.list(limit)]})
                m = re.fullmatch(r"/jobs/([0-9a-z-]{1,40})", route)
                if m:
                    job = s.store.get(m.group(1))
                    if not job:
                        return self._error(404, "no such job")
                    return self._send(200, {**public_job(job), "events": s.store.events(job["id"])})
                m = re.fullmatch(r"/jobs/([0-9a-z-]{1,40})/preview/(p7|sweep)/([a-z_0-9]{1,32})/([A-Za-z0-9_-]{1,64})\.png", route)
                if m:
                    file = s.cfg.work_dir / m.group(1) / "I7" / m.group(2) / m.group(3) / (m.group(4) + ".png")
                    if not file.is_file():
                        return self._error(404, "no such preview")
                    return self._send(200, file.read_bytes(), "image/png")
                if route == "/library":
                    return self._send(200, {"packs": s.library.list()})
                m = re.fullmatch(r"/library/([a-z0-9][a-z0-9_-]{0,63})/([1-9][0-9]{0,8})/provenance", route)
                if m:
                    return self._send(200, s.library.provenance(m.group(1), int(m.group(2))))
                m = re.fullmatch(r"/library/([a-z0-9][a-z0-9_-]{0,63})/([1-9][0-9]{0,8})/items", route)
                if m:
                    return self._send(200, {"items": s.library.items(m.group(1), int(m.group(2)))})
                return self._error(404, "not found")
            body = self._body()
            if route == "/imports":
                via_window = self.headers.get("X-Madoverse-Via") == "window"
                if "candidate" in body:
                    name = str(body["candidate"])
                    if "/" in name or name.startswith("."):
                        return self._error(400, "candidate is a file name in the import folder")
                    path = s.cfg.import_dir / name
                elif "path" in body and not via_window:
                    path = Path(str(body["path"]))
                else:
                    return self._error(400, "candidate (a file in the import folder) required")
                job = s.importer.submit(path, body.get("rights") or {}, body.get("params") or {})
                return self._send(201, public_job(job))
            m = re.fullmatch(r"/jobs/([0-9a-z-]{1,40})/items", route)
            if m:
                return self._send(200, public_job(s.importer.set_items(m.group(1), body)))
            m = re.fullmatch(r"/jobs/([0-9a-z-]{1,40})/(decision|approve|discard|cancel)", route)
            if m:
                job_id, action = m.groups()
                if action == "decision":
                    job = s.importer.decide(job_id, body)
                elif action == "approve":
                    job = s.importer.approve(job_id)
                elif action == "discard":
                    job = s.importer.discard(job_id)
                else:
                    job = s.importer.cancel(job_id)
                return self._send(200, public_job(job))
            m = re.fullmatch(r"/library/([a-z0-9][a-z0-9_-]{0,63})/([1-9][0-9]{0,8})/items", route)
            if m:
                return self._send(200, {"items": s.library.set_items(m.group(1), int(m.group(2)), body)})
            if route == "/library/trash/empty":
                shown = window.displayed_packs(s.cfg.window_url)
                if shown is None:
                    return self._error(409, "the Window does not answer: what is on display is unknown, nothing deleted")
                return self._send(200, s.library.empty_trash(shown))
            m = re.fullmatch(r"/library/([a-z0-9][a-z0-9_-]{0,63})/(trash|restore|meta)", route)
            if m:
                pack_id, action = m.groups()
                if action == "trash":
                    meta = s.library.trash(pack_id)
                elif action == "restore":
                    meta = s.library.restore(pack_id)
                else:
                    changes = {k: body[k] for k in ("favorite", "tags", "order", "place") if k in body}
                    if set(body) - set(changes):
                        return self._error(400, "only favorite, tags, order and place")
                    meta = s.library.set_meta(pack_id, **changes)
                return self._send(200, {"pack_id": pack_id, **meta})
            return self._error(404, "not found")
        except KeyError as e:
            return self._error(404, f"not found: {e}")
        except TransitionError as e:
            return self._error(409, str(e))
        except (ValueError, FileExistsError) as e:
            return self._error(400, str(e))


def serve(cfg: StudioConfig, ready: threading.Event | None = None, stop: threading.Event | None = None):
    for d in (cfg.state_dir, cfg.work_dir, cfg.library_dir, cfg.staging_dir, cfg.import_dir):
        d.mkdir(parents=True, exist_ok=True)
    # One Studio per state directory: two would run the same jobs.
    lock = open(cfg.state_dir / "studio.lock", "w")
    try:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        raise SystemExit(f"madoverse-studio: another Studio uses {cfg.state_dir}")
    store = JobStore(cfg.jobs_db)
    library = Library(cfg.library_dir, cfg.trash_days)
    from .tools import Runner
    importer = Importer(cfg, store, library, Runner(cfg.nice))
    studio = Studio(cfg, store, library, importer)
    studio.secret = write_secret(cfg.secret_path)
    handler = type("BoundHandler", (Handler,), {"studio": studio})
    httpd = ThreadingHTTPServer(("127.0.0.1", cfg.port), handler)
    httpd.daemon_threads = True
    importer.start()
    stop = stop or threading.Event()

    def housekeeping():
        while not stop.wait(3600 if not os.environ.get("MADOVERSE_STUDIO_PURGE_NOW") else 0.5):
            shown = window.displayed_packs(cfg.window_url)
            if shown is not None:  # never delete while unsure what is on display
                library.purge(shown)

    threading.Thread(target=housekeeping, name="housekeeping", daemon=True).start()
    server_thread = threading.Thread(target=httpd.serve_forever, name="api", daemon=True)
    server_thread.start()
    print(json.dumps({"studio": "listening", "port": httpd.server_address[1], "version": VERSION}), flush=True)
    if ready:
        ready.set()
    try:
        while not stop.wait(0.5):
            pass
    finally:
        httpd.shutdown()
        importer.stop()
        store.close()
        try:
            cfg.secret_path.unlink()
        except OSError:
            pass
