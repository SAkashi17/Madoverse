"""madoverse-studio: run the Studio, or talk to the running one.

  serve [--config FILE]                          the API on 127.0.0.1 and the import worker
  import FILE --author NAME|--url URL --license TEXT [--licensed] [--title T] [--loop-length S]
         [--hfov DEG] [--front-azimuth DEG] [--no-audio] [--note TEXT] [--auto-accept]
         [--projection perspective|cylindrical|equirectangular] [--vfov DEG] [--no-motion] [--depth flat|estimated]   (photos)
                                                 start an import (you confirm the rights with it)
  jobs | job ID | decide ID [KEY=VALUE...] | approve ID | discard ID | cancel ID
                                                 (decide with no values: go on despite failed image checks)
  items ID ITEM=on|off...                        switch elements of a photo's confirmation list before approval
  library | trash PACK | restore PACK
"""

from __future__ import annotations

import argparse
import json
import signal
import sys
import threading
import urllib.error
import urllib.request

from .config import load_config


def _call(cfg, method: str, route: str, body: dict | None = None) -> dict:
    try:
        secret = cfg.secret_path.read_text().strip()
    except OSError:
        raise SystemExit("madoverse-studio: the Studio is not running (start it with: madoverse-studio serve)")
    data = json.dumps(body or {}).encode() if method == "POST" else None
    req = urllib.request.Request(f"http://127.0.0.1:{cfg.port}/studio/api/v1{route}", data=data, method=method,
                                 headers={"X-Madoverse-Relay-Secret": secret, "Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=30) as r:
            return json.loads(r.read().decode())
    except urllib.error.HTTPError as e:
        raise SystemExit(f"madoverse-studio: {e.code} {json.loads(e.read().decode() or '{}').get('error', '')}")
    except urllib.error.URLError as e:
        raise SystemExit(f"madoverse-studio: cannot reach the Studio ({e.reason})")


def _value(text: str):
    try:
        return json.loads(text)
    except json.JSONDecodeError:
        return text


def _stop_with_parent(stop: threading.Event) -> None:
    """Started by Madoverse.app (MADOVERSE_PARENT_PID, docs/madoverse/app-ui.md): stop when the app is gone,
    even if it could not stop us (a crash)."""
    import os
    try:
        parent = int(os.environ.get("MADOVERSE_PARENT_PID", "0"))
    except ValueError:
        return
    if parent <= 1:
        return

    def watch():
        while not stop.wait(1.0):
            if os.getppid() != parent:
                stop.set()

    threading.Thread(target=watch, name="parent", daemon=True).start()


def main(argv=None) -> int:
    p = argparse.ArgumentParser(prog="madoverse-studio", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--config")
    sub = p.add_subparsers(dest="command", required=True)
    sub.add_parser("serve")
    imp = sub.add_parser("import")
    imp.add_argument("file")
    imp.add_argument("--author")
    imp.add_argument("--url")
    imp.add_argument("--license", required=True)
    imp.add_argument("--licensed", action="store_true", help="material used under a licence (default: your own recording)")
    imp.add_argument("--note", default="")
    imp.add_argument("--title")
    imp.add_argument("--loop-length", type=float)
    imp.add_argument("--hfov", type=float)
    imp.add_argument("--front-azimuth", type=float)
    imp.add_argument("--no-audio", action="store_true")
    imp.add_argument("--auto-accept", action="store_true", help="take the proposals (segment, projection, failed image checks) without asking")
    imp.add_argument("--projection", choices=("perspective", "cylindrical", "equirectangular"))
    imp.add_argument("--vfov", type=float, help="vertical field of view of a cylindrical panorama")
    imp.add_argument("--no-motion", action="store_true", help="a photo without procedural motion")
    imp.add_argument("--depth", choices=("flat", "estimated"), default="flat",
                     help="a photo as it is, far away (flat, the default) or with its depth estimated (estimated)")
    sub.add_parser("jobs")
    for name in ("job", "approve", "discard", "cancel"):
        sub.add_parser(name).add_argument("id")
    dec = sub.add_parser("decide")
    dec.add_argument("id")
    dec.add_argument("values", nargs="*", help="KEY=VALUE")
    it = sub.add_parser("items")
    it.add_argument("id")
    it.add_argument("values", nargs="+", help="ITEM=on|off")
    sub.add_parser("library")
    for name in ("trash", "restore"):
        sub.add_parser(name).add_argument("pack")
    a = p.parse_args(argv)
    cfg = load_config(a.config)

    if a.command == "serve":
        from .server import serve
        stop = threading.Event()
        for sig in (signal.SIGINT, signal.SIGTERM):
            signal.signal(sig, lambda *_: stop.set())
        _stop_with_parent(stop)
        serve(cfg, stop=stop)
        return 0
    if a.command == "import":
        from pathlib import Path
        if not (a.author or a.url):
            raise SystemExit("madoverse-studio: give --author or --url for the material")
        params = {k: v for k, v in {"title": a.title, "loop_length_s": a.loop_length, "hfov_deg": a.hfov,
                                    "front_azimuth_deg": a.front_azimuth, "projection": a.projection, "vfov_deg": a.vfov}.items() if v is not None}
        if a.no_motion:
            params["motion"] = False
        params["photo_depth"] = a.depth
        if a.no_audio:
            params["audio"] = "none"
        if a.auto_accept:
            params["auto_accept"] = True
        rights = {"confirmed": True, "author": a.author or "", "url": a.url or "", "license": a.license, "note": a.note,
                  "origin": "licensed" if a.licensed else "own_recording"}
        out = _call(cfg, "POST", "/imports", {"path": str(Path(a.file).resolve()), "rights": rights, "params": params})
    elif a.command == "jobs":
        out = _call(cfg, "GET", "/jobs")
        for j in out["jobs"]:
            print(f"{j['id']}  {j['state']:<14} {j['stage']:<3} {j['source'].get('name', '')}  {j['reason']}")
        return 0
    elif a.command == "job":
        out = _call(cfg, "GET", f"/jobs/{a.id}")
    elif a.command == "decide":
        values = dict(v.split("=", 1) for v in a.values)
        out = _call(cfg, "POST", f"/jobs/{a.id}/decision", {k: _value(v) for k, v in values.items()})
    elif a.command == "items":
        values = {}
        for v in a.values:
            key, _, state = v.partition("=")
            if state not in ("on", "off"):
                raise SystemExit(f"madoverse-studio: {v}: use ITEM=on or ITEM=off")
            values[key] = state == "on"
        out = _call(cfg, "POST", f"/jobs/{a.id}/items", values)
    elif a.command in ("approve", "discard", "cancel"):
        out = _call(cfg, "POST", f"/jobs/{a.id}/{a.command}")
    elif a.command == "library":
        out = _call(cfg, "GET", "/library")
    else:
        out = _call(cfg, "POST", f"/library/{a.pack}/{a.command}")
    json.dump(out, sys.stdout, ensure_ascii=False, indent=1)
    print()
    return 0


if __name__ == "__main__":
    sys.exit(main())
