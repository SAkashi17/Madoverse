#!/usr/bin/env python3
"""SPEC 18.3 pre-measurement on this host (M11): continuous operation and the publishing rates.

An explicit hardware measurement, not part of `make verify`: the Window renders on this host's GPU
(sample L layout, two surfaces of 960x640), the null audio device (nothing audible), private
directories and loopback ports. Two simulated surface pages fetch every frame set the way the
view page does, and drop off and reconnect now and then. For --minutes (default 30) the run goes
through loop, pause/resume, seek, scene changes between window_lab (video and sound), motion_lab,
sound_lab and an imported photo, and one photo import (the local depth and segmentation models)
that is approved and shown. No camera, no person: the tracking, latency and appearance items of
18.3 are not measured here.

Reported (and saved to local/measurements/soak-<time>.json, git-ignored):
- frame sets published per second and their interval p95 (10 s windows, after the warm-up),
- the video's new pictures per second against its nominal rate,
- what the simulated pages received, the Window's resident memory over time, publisher backlog,
- crashes, failed requests, scene changes and the import's stages.

    python3 tests/madoverse_soak_measure.py [--minutes 30]
"""

from __future__ import annotations

import argparse
import datetime as dt
import json
import os
import shutil
import statistics
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
SCREENS = ROOT / "config/sample/madoverse/screens-l2.json"


def get(url, timeout=5):
    with urllib.request.urlopen(url, timeout=timeout) as r:
        return r.status, dict(r.headers), r.read()


def post(url, token, body=None, headers=None, timeout=10):
    data = json.dumps(body or {}).encode()
    req = urllib.request.Request(url, data=data, method="POST",
                                 headers={"Content-Type": "application/json", "X-Madoverse-Token": token, **(headers or {})})
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return r.status, r.read()
    except urllib.error.HTTPError as e:
        return e.code, e.read()


class Page(threading.Thread):
    """A surface page: waits for the next frame set and fetches its image, like web/madoverse/view.js."""

    def __init__(self, base, surface):
        super().__init__(daemon=True)
        self.base, self.surface = base, surface
        self.stop = threading.Event()
        self.paused = threading.Event()
        self.images, self.errors, self.reconnects = 0, 0, 0
        self.ages_ms = []

    def run(self):
        after, epoch = "0", ""
        while not self.stop.is_set():
            if self.paused.is_set():
                time.sleep(0.1)
                after, epoch = "0", ""  # a page that comes back starts afresh
                continue
            try:
                status, _, body = get(f"{self.base}/api/v1/frame-sets/latest?after={after}&epoch={epoch}&wait_ms=300")
                if status != 200:
                    continue
                m = json.loads(body)
                after, epoch = m["frame_set_id"], m["server_epoch"]
                entry = next((s for s in m["surfaces"] if s["id"] == self.surface), None)
                if not entry:
                    continue
                status, headers, image = get(self.base + entry["url"])
                if status == 200 and image[:2] == b"\xff\xd8":
                    self.images += 1
                    self.ages_ms.append((time.monotonic_ns() - int(m["published_ns"])) / 1e6)
            except urllib.error.HTTPError as e:
                if e.code != 410:
                    self.errors += 1
            except Exception:  # noqa: BLE001 - counted; the page reconnects
                self.errors += 1
                time.sleep(0.2)


def memory_growth_kib(memory):
    by = {}
    for m in memory:
        by.setdefault(m["scene"], {}).setdefault(m["visit"], []).append(m["rss_kib"])
    growth = 0
    for visits in by.values():
        if len(visits) < 2:
            continue
        first, last = visits[min(visits)][2:] or visits[min(visits)], visits[max(visits)][2:] or visits[max(visits)]
        growth = max(growth, statistics.median(last) - statistics.median(first))
    return growth


def rss_kib(pid):
    status = Path(f"/proc/{pid}/status")
    if not status.exists():  # macOS: no /proc
        out = subprocess.run(["ps", "-o", "rss=", "-p", str(pid)], capture_output=True, text=True).stdout
        return int(out.strip() or 0)
    for line in status.read_text().splitlines():
        if line.startswith("VmRSS:"):
            return int(line.split()[1])
    return 0


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--minutes", type=float, default=30)
    ap.add_argument("--op-interval", type=float, default=30, help="seconds between operations (a scene change every 6)")
    a = ap.parse_args()
    for model in ("midas_v21_small.onnx", "ade20k_mobilenetv2dilated_c1.onnx"):
        if not (ROOT / "local/models" / model).exists():
            sys.exit(f"model missing: local/models/{model}")
    tmp = Path(tempfile.mkdtemp(prefix="madoverse-soak-"))
    procs = []
    result = {"started": dt.datetime.now().isoformat(timespec="seconds"), "minutes": a.minutes, "host_gpu": None, "events": []}
    try:
        library = tmp / "library"
        subprocess.run([str(BUILD / "madoverse-make-window-lab"), str(library), "all"], check=True, capture_output=True)
        media = tmp / "media"
        subprocess.run([str(BUILD / "madoverse-make-import-media"), str(media)], check=True, capture_output=True)
        (tmp / "import").mkdir()
        shutil.copy(media / "photo.jpg", tmp / "import" / "photo.jpg")
        old = time.time() - 60
        os.utime(tmp / "import" / "photo.jpg", (old, old))
        run = tmp / "run"
        run.mkdir(mode=0o700)
        port, studio_port = 18961, 18962
        runtime = tmp / "runtime.json"
        runtime.write_text(json.dumps({"schema_version": 1, "listen": {"port": port}, "audio": {"backend": "null"}, "studio_port": studio_port}))
        studio_cfg = {"library_dir": str(library), "state_dir": str(tmp / "state"), "work_dir": str(tmp / "work"), "import_dir": str(tmp / "import"),
                      "screens_path": str(SCREENS), "port": studio_port, "window_url": f"http://127.0.0.1:{port}",
                      "sound_library_dir": str(tmp / "sounds")}
        (tmp / "studio.json").write_text(json.dumps(studio_cfg))
        env = dict(os.environ, XDG_RUNTIME_DIR=str(run), XDG_STATE_HOME=str(tmp / "xdg-state"))
        env.pop("LIBGL_ALWAYS_SOFTWARE", None)
        window = subprocess.Popen([str(BUILD / "madoverse-window"), "--run", "--screens", str(SCREENS), "--serve", "--library", str(library),
                                   "--scene", "window_lab", "--runtime", str(runtime)], env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        procs.append(window)
        studio = subprocess.Popen([str(ROOT / "bin" / "madoverse-studio"), "--config", str(tmp / "studio.json"), "serve"], env=env,
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        procs.append(studio)
        base = f"http://127.0.0.1:{port}"
        for _ in range(100):
            try:
                if get(base + "/api/v1/status")[0] == 200:
                    break
            except Exception:  # noqa: BLE001
                time.sleep(0.2)
        status = json.loads(get(base + "/api/v1/status")[2])
        result["host_gpu"] = status["renderer"]
        if status["renderer"]["software_renderer"]:
            sys.exit("the Window runs on a software renderer: this measurement needs the GPU")
        page = get(base + "/control")[2].decode()
        token = page.split('name="madoverse-token" content="')[1].split('"')[0]
        pages = [Page(base, "A"), Page(base, "B")]
        for p in pages:
            p.start()

        samples, memory = [], []
        start = time.monotonic()
        warmup = 20
        end = start + a.minutes * 60
        scenes = ["window_lab", "motion_lab", "sound_lab"]
        next_op = start + 30
        op = 0
        imported = None
        job_id = None

        op_starts = []
        current = {"scene": "window_lab", "visit": 0}
        visits = {}

        def event(what):
            result["events"].append({"t_s": round(time.monotonic() - start, 1), "event": what})
            print(f"[{time.monotonic() - start:7.1f} s] {what}", flush=True)

        while time.monotonic() < end:
            now = time.monotonic()
            if window.poll() is not None:
                event(f"the Window ended with {window.returncode}")
                break
            try:
                m = json.loads(get(base + "/api/v1/metrics")[2])
                if now - start > warmup:
                    samples.append({"t": now - start, **m["render"], "media": m.get("media"), "publisher": m.get("publisher")})
            except Exception as e:  # noqa: BLE001
                event(f"metrics failed: {e}")
            if int(now - start) % 10 == 0:
                memory.append({"t": round(now - start), "rss_kib": rss_kib(window.pid), "scene": current["scene"], "visit": current["visit"]})
            # The schedule: one operation every 30 s, an import at a third of the run.
            if job_id is None and now - start > a.minutes * 20:
                code, body = post(base + "/studio/api/v1/imports", token, {"candidate": "photo.jpg", "params": {"auto_accept": True, "title": "Soak photo"},
                                                                           "rights": {"confirmed": True, "author": "test", "license": "own"}})
                job_id = json.loads(body).get("id") if code == 201 else "failed"
                event(f"import started ({code})")
            if job_id and job_id != "failed" and imported is None:
                try:
                    job = json.loads(get(base + f"/studio/api/v1/jobs/{job_id}")[2])
                    if job["state"] == "preview_ready":
                        code, body = post(base + f"/studio/api/v1/jobs/{job_id}/approve", token)
                        imported = json.loads(body)["result"]["pack_id"] if code == 200 else "failed"
                        scenes.append(imported)
                        result["import"] = {"timings_ms": job["timings"], "pack_id": imported}
                        event(f"import approved: {imported}")
                    elif job["state"] in ("failed", "cancelled"):
                        imported = "failed"
                        event(f"import {job['state']}: {job['reason']}")
                except Exception as e:  # noqa: BLE001
                    event(f"job query failed: {e}")
            if now >= next_op:
                op_starts.append(now - start)
                kind = op % 6
                if kind == 0:
                    target = scenes[(op // 6) % len(scenes)]
                    code, _ = post(base + "/api/v1/scenes/activate", token, {"pack_id": target, "version": 1})
                    visits[target] = visits.get(target, -1) + 1
                    current.update(scene=target, visit=visits[target])
                    event(f"scene → {target} ({code})")
                elif kind == 1:
                    post(base + "/api/v1/playback?action=pause", token)
                    time.sleep(5)
                    post(base + "/api/v1/playback?action=play", token)
                    event("pause 5 s, play")
                elif kind == 2:
                    code, _ = post(base + "/api/v1/playback?seek_ms=1500", token)
                    event(f"seek ({code})")
                elif kind == 3:
                    post(base + "/api/v1/playback?loop=0", token)
                    time.sleep(3)
                    post(base + "/api/v1/playback?loop=1", token)
                    event("loop off 3 s, on")
                elif kind == 4:
                    pages[op % 2].paused.set()
                    time.sleep(10)
                    pages[op % 2].paused.clear()
                    pages[op % 2].reconnects += 1
                    event(f"page {pages[op % 2].surface} away 10 s, back")
                else:
                    post(base + "/api/v1/playback?volume_db=-12", token)
                    post(base + "/api/v1/playback?volume_db=-6", token)
                    event("volume")
                op += 1
                next_op = time.monotonic() + a.op_interval
            time.sleep(max(0.0, 1.0 - (time.monotonic() - now)))

        for p in pages:
            p.stop.set()
        rates = [s["published_hz_10s"] for s in samples]
        # The publisher's own interval between published sets (the render loop's figure adds its collection jitter).
        p95s = [s["publisher"]["publish_interval_ms_10s"]["p95"] for s in samples if s.get("publisher")]
        render_p95s = [s["published_interval_p95_ms_10s"] for s in samples]
        # The video's new pictures in steady playback: 10 s windows with no operation in them (a
        # pause, seek, loop change or scene change stops or restarts the picture by design).
        def steady(t):
            return not any(t - 22 <= o <= t for o in op_starts)  # an operation lasts up to 10 s, the rate window 10 s
        video = [s["media"]["video_new_frames_hz_10s"] / s["media"]["nominal_fps"] for s in samples
                 if s.get("media") and s["media"].get("nominal_fps") and steady(s["t"])]
        rss = [x["rss_kib"] for x in memory if x["rss_kib"]]
        result.update({
            "crashed": window.poll() is not None,
            "published_hz_10s": {"mean": statistics.mean(rates), "min": min(rates), "p05": sorted(rates)[len(rates) // 20]},
            "published_interval_p95_ms_10s": {"median": statistics.median(p95s), "max": max(p95s)},
            "render_loop_published_interval_p95_ms_10s": {"median": statistics.median(render_p95s), "max": max(render_p95s)},
            "video_new_frame_ratio": {"mean": statistics.mean(video) if video else None, "min": min(video) if video else None},
            "rss_kib": {"first": rss[0], "last": rss[-1], "max": max(rss), "after_warmup_min": min(rss[3:] or rss),
                        "growth_same_scene": memory_growth_kib(memory)},
            "pages": [{"surface": p.surface, "images": p.images, "errors": p.errors, "reconnects": p.reconnects,
                       "age_ms_p50": statistics.median(p.ages_ms) if p.ages_ms else None,
                       "age_ms_p95": sorted(p.ages_ms)[int(len(p.ages_ms) * 0.95)] if p.ages_ms else None} for p in pages],
            "publisher_last": samples[-1]["publisher"] if samples else None,
            "samples": len(samples),
        })
        judge = {
            "publish_rate_29_5": result["published_hz_10s"]["mean"] >= 29.5,
            "publish_interval_p95_36_7": result["published_interval_p95_ms_10s"]["median"] <= 36.7,
            "video_95_percent": (result["video_new_frame_ratio"]["mean"] or 0) >= 0.95,
            "no_crash": not result["crashed"],
            # No growth: each scene's memory on its last visit against its first (the first seconds
            # of a visit, while the old scene is let go, are left out).
            "memory_steady_32_mib": memory_growth_kib(memory) < 32 * 1024,
        }
        result["judged"] = judge
        out = ROOT / "local" / "measurements"
        out.mkdir(parents=True, exist_ok=True)
        path = out / f"soak-{dt.datetime.now().strftime('%Y%m%d-%H%M%S')}.json"
        path.write_text(json.dumps({**result, "memory": memory, "operations_s": op_starts,
                                    "rates": [{"t": round(s["t"], 1), "published_hz_10s": s["published_hz_10s"],
                                               "video_ratio": (s["media"]["video_new_frames_hz_10s"] / s["media"]["nominal_fps"])
                                               if s.get("media") and s["media"].get("nominal_fps") else None} for s in samples]}, indent=1))
        print(json.dumps({k: v for k, v in result.items() if k != "events"}, indent=1))
        print(f"saved {path}")
        return 0 if all(judge.values()) else 1
    finally:
        for p in procs:
            if p.poll() is None:
                p.terminate()
                try:
                    p.wait(timeout=20)
                except subprocess.TimeoutExpired:
                    p.kill()
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
