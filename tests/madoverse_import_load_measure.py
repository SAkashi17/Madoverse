#!/usr/bin/env python3
"""T47 (render-cycle part) on this host's GPU: the Window's cycle while a real import runs.

An explicit hardware measurement, not part of `make test`: the Window renders window_lab through
the sample L (full size, trajectory eye, null audio, the host's GPU), first with no Studio, then
while the Studio imports a 1920x1080, 40 s synthetic clip with the local depth model (MiDaS small),
and through the approval and the scene switch. It samples /api/v1/metrics every second and reports
the worst 10 s cycle-interval maximum per phase and how many samples exceeded two render periods.
No camera (the tracking part of T47 needs the camera and a person: not measured here).

    python3 tests/madoverse_import_load_measure.py [--baseline-s 60]
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
sys.path.insert(0, str(Path(__file__).resolve().parent))


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--baseline-s", type=float, default=60)
    a = ap.parse_args()
    if not (ROOT / "local/models/midas_v21_small.onnx").exists():
        sys.exit("depth model missing: scripts/fetch-depth-model.sh")
    tmp = Path(tempfile.mkdtemp(prefix="madoverse-load-"))
    procs = []
    try:
        media = tmp / "media"
        subprocess.run([str(BUILD / "madoverse-make-import-media"), str(media), "--hd"], check=True)
        library = tmp / "library"
        subprocess.run([str(BUILD / "madoverse-make-window-lab"), str(library)], check=True, capture_output=True)
        run = tmp / "run"
        run.mkdir(mode=0o700)
        (tmp / "import").mkdir()
        shutil.copy(media / "landscape1080.mkv", tmp / "import" / "landscape1080.mkv")
        old = time.time() - 60
        os.utime(tmp / "import" / "landscape1080.mkv", (old, old))
        studio_port = 18890
        config = {"library_dir": str(library), "state_dir": str(tmp / "state"), "work_dir": str(tmp / "work"), "import_dir": str(tmp / "import"),
                  "screens_path": str(ROOT / "config/sample/madoverse/screens-l2.json"), "port": studio_port,
                  "window_url": "http://127.0.0.1:1", "depth_adapter": "midas_small_opencv"}
        (tmp / "studio.json").write_text(json.dumps(config))
        runtime = tmp / "runtime.json"
        runtime.write_text(json.dumps({"schema_version": 1, "audio": {"backend": "null"}, "studio_port": studio_port}))
        env = dict(os.environ, XDG_RUNTIME_DIR=str(run), XDG_STATE_HOME=str(tmp / "xdg-state"))
        window = subprocess.Popen([str(BUILD / "madoverse-window"), "--run", "--screens", str(ROOT / "config/sample/madoverse/screens-l2.json"),
                                   "--serve", "--port", "0", "--library", str(library), "--scene", "window_lab", "--runtime", str(runtime)],
                                  env=env, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
        procs.append(window)
        line = window.stdout.readline()
        port = int(line.split("127.0.0.1:")[1].split("/")[0])
        base = f"http://127.0.0.1:{port}"
        page = urllib.request.urlopen(base + "/control", timeout=5).read().decode()
        token = page.split('name="madoverse-token" content="')[1].split('"')[0]

        def get(path):
            with urllib.request.urlopen(base + path, timeout=10) as r:
                return json.loads(r.read())

        def post(path, body):
            req = urllib.request.Request(base + path, data=json.dumps(body).encode(), method="POST",
                                         headers={"X-Madoverse-Token": token, "Content-Type": "application/json"})
            with urllib.request.urlopen(req, timeout=60) as r:
                return r.status, json.loads(r.read() or b"{}")

        status = get("/api/v1/status")
        period_ms = 1000 / 30
        phases: dict[str, list[float]] = {}

        def sample(phase, seconds=None, until=None):
            values = phases.setdefault(phase, [])
            end = time.time() + seconds if seconds else None
            while (end and time.time() < end) or (until and not until()):
                values.append(get("/api/v1/metrics")["render"]["cycle_interval_max_ms_10s"])
                time.sleep(1)

        time.sleep(10)  # the first 10 s window holds the start-up
        sample("baseline (no Studio)", a.baseline_s)
        studio = subprocess.Popen([sys.executable, "-m", "madoverse_studio", "--config", str(tmp / "studio.json"), "serve"],
                                  env={**env, "PYTHONPATH": str(ROOT / "studio")}, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
        procs.append(studio)
        studio.stdout.readline()
        time.sleep(6)  # the Window's probe sees the Studio
        code, job = post("/studio/api/v1/imports", {"candidate": "landscape1080.mkv", "params": {"auto_accept": True},
                                                    "rights": {"confirmed": True, "author": "synthetic", "license": "own"}})
        assert code == 201, job
        job_id = job["id"]
        started = time.time()
        stage_seen = {}

        def done():
            j = get(f"/studio/api/v1/jobs/{job_id}")
            stage_seen.setdefault(j["stage"], time.time() - started)
            if j["state"] in ("failed", "cancelled"):
                raise SystemExit(f"import ended {j['state']}: {j['reason']}")
            return j["state"] == "preview_ready"

        sample("during import (local MiDaS)", until=done)
        import_s = time.time() - started
        job = get(f"/studio/api/v1/jobs/{job_id}")
        code, approved = post(f"/studio/api/v1/jobs/{job_id}/approve", {})
        result = approved["result"]
        post("/api/v1/scenes/activate", {"pack_id": result["pack_id"], "version": result["version"]})
        sample("approval and switch", 20)
        sample("imported pack shown", 30)
        events = [(e["at"], e["to_state"], e["stage"], e["message"]) for e in job["events"]]
        summary = {
            "events": events,
            "renderer": status["renderer"]["renderer"], "software": status["renderer"]["software_renderer"],
            "power": (Path("/sys/class/power_supply/AC/online").read_text().strip() if Path("/sys/class/power_supply/AC/online").exists() else "?"),
            "render_period_ms": round(period_ms, 2),
            "import_s": round(import_s, 1), "stage_timings_ms": job["timings"],
            "depth_temporal_cv_median": job["result"]["quality"].get("depth_temporal_cv_median"),
            "phases": {name: {"samples": len(v), "worst_max_ms": round(max(v), 1), "samples_over_2_periods": sum(x > 2 * period_ms for x in v)}
                       for name, v in phases.items()},
        }
        print(json.dumps(summary, indent=1))
        return 0
    finally:
        for p in procs:
            if p.poll() is None:
                p.terminate()
                try:
                    p.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    p.kill()
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
