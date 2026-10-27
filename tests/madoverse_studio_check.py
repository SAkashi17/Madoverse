#!/usr/bin/env python3
"""Studio checks (SPEC 5.0, 2.3, 7.2; phase-1 parts of T38, T39, T40, T46, T48, T49, T51, T52).

Photos (M9): the image checks decide (a low-resolution photo asks, a tilted one is levelled),
cylindrical and 360x180 panoramas ask for their projection and field of view, and photos become
manifest v3 packs with procedural motion (the mock gives the scene elements).

Synthetic sources only (build/madoverse-make-import-media), private directories (library, state,
import folder, XDG_RUNTIME_DIR), the mock reconstruction provider unless the depth model is
present for the one local run, software GL for the previews. Every Studio this script starts is
stopped when it ends; nothing opens a camera, a window or a browser.
"""

from __future__ import annotations

import atexit
import datetime as dt
import hashlib
import json
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import unittest
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
TMP = Path(tempfile.mkdtemp(prefix="madoverse-studio-check-"))
MEDIA = TMP / "media"
MODEL = ROOT / "local" / "models" / "midas_v21_small.onnx"
PROCS: list[subprocess.Popen] = []
sys.path.insert(0, str(ROOT / "studio"))


def _cleanup():
    for p in PROCS:
        if p.poll() is None:
            p.kill()
            p.wait()
    shutil.rmtree(TMP, ignore_errors=True)


atexit.register(_cleanup)


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def media():
    if not (MEDIA / "landscape.mkv").exists():
        subprocess.run([str(BUILD / "madoverse-make-import-media"), str(MEDIA)], check=True)
    return MEDIA


class Studio:
    """A Studio process with its own directories."""

    count = 0

    def __init__(self, name: str, **overrides):
        Studio.count += 1
        self.dir = TMP / name
        self.port = 18766 + Studio.count
        self.run_dir = self.dir / "run"
        for d in ("import", "run"):
            (self.dir / d).mkdir(parents=True, exist_ok=True)
        self.run_dir.chmod(0o700)
        self.config = {
            "library_dir": str(self.dir / "library"), "state_dir": str(self.dir / "state"), "work_dir": str(self.dir / "state" / "work"), "import_dir": str(self.dir / "import"),
            "screens_path": str(ROOT / "config/sample/madoverse/screens-l2.json"), "port": self.port, "window_url": "http://127.0.0.1:9",
            "depth_adapter": "mock", "preset": "veryfast", "retry_backoff_s": 0.2, "nice": 0,
            "sound_library_dir": str(TMP / "sounds"),  # synthesized once by the first Studio that needs it
            "preview_env": {"MESA_SHADER_CACHE_DISABLE": "true"} if sys.platform == "darwin" else
                           {"LIBGL_ALWAYS_SOFTWARE": "1", "MESA_SHADER_CACHE_DISABLE": "true"},
        }
        self.config.update(overrides)
        self.config_path = self.dir / "studio.json"
        self.config_path.write_text(json.dumps(self.config))
        self.proc: subprocess.Popen | None = None

    @property
    def env(self) -> dict:
        return {**os.environ, "PYTHONPATH": str(ROOT / "studio"), "XDG_RUNTIME_DIR": str(self.run_dir),
                "XDG_CONFIG_HOME": str(self.dir / "config"), "XDG_STATE_HOME": str(self.dir / "xdg-state")}

    def start(self):
        self.proc = subprocess.Popen([sys.executable, "-m", "madoverse_studio", "--config", str(self.config_path), "serve"],
                                     env=self.env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        PROCS.append(self.proc)
        line = self.proc.stdout.readline()
        if "listening" not in line:
            raise RuntimeError(f"studio did not start: {line} {self.proc.stderr.read()[-2000:]}")
        return self

    def kill(self):
        self.proc.send_signal(signal.SIGKILL)
        self.proc.wait()

    def stop(self):
        if self.proc and self.proc.poll() is None:
            self.proc.terminate()
            self.proc.wait(timeout=30)

    @property
    def secret(self) -> str:
        return (self.run_dir / "madoverse" / "studio.secret").read_text().strip()

    def call(self, method: str, route: str, body: dict | None = None, *, secret: str | None = None, host: str | None = None,
             via_window: bool = False, raw: bool = False):
        headers = {"Content-Type": "application/json", "Host": host or f"127.0.0.1:{self.port}"}
        token = self.secret if secret is None else secret
        if token:
            headers["X-Madoverse-Relay-Secret"] = token
        if via_window:
            headers["X-Madoverse-Via"] = "window"
        data = json.dumps(body or {}).encode() if method == "POST" else None
        req = urllib.request.Request(f"http://127.0.0.1:{self.port}/studio/api/v1{route}", data=data, method=method, headers=headers)
        try:
            with urllib.request.urlopen(req, timeout=30) as r:
                payload = r.read()
                return r.status, (payload if raw else json.loads(payload))
        except urllib.error.HTTPError as e:
            return e.code, json.loads(e.read() or b"{}")

    def submit(self, file: Path, **params) -> str:
        # The photos here test the depth path; a photo as it is (the default since 2026-10-26) has its own test.
        params.setdefault("photo_depth", "estimated")
        target = self.dir / "import" / file.name
        if not target.exists():
            shutil.copy(file, target)
            old = time.time() - 60
            os.utime(target, (old, old))
        status, job = self.call("POST", "/imports", {"candidate": file.name, "params": params,
                                                     "rights": {"confirmed": True, "author": "test", "license": "own recording"}},
                                via_window=True)
        assert status == 201, job
        return job["id"]

    def job(self, job_id: str) -> dict:
        return self.call("GET", f"/jobs/{job_id}")[1]

    def wait(self, job_id: str, states: tuple[str, ...], timeout: float = 600, stage: str | None = None) -> dict:
        end = time.time() + timeout
        while time.time() < end:
            job = self.job(job_id)
            if job["state"] in states and (stage is None or job["stage"] == stage):
                return job
            if job["state"] in ("failed", "cancelled", "discarded", "rejected") and job["state"] not in states:
                raise AssertionError(f"job ended {job['state']}: {job['reason']}")
            time.sleep(0.2)
        raise AssertionError(f"job {job_id} not in {states} after {timeout} s: {self.job(job_id)['state']}/{self.job(job_id)['stage']}")


class Checks(unittest.TestCase):
    maxDiff = None

    def test_settings_follow_spec_16_3(self):
        from madoverse_studio.config import load_config
        path = TMP / "spec-studio.json"
        path.write_text(json.dumps({"schema_version": 1, "compute_host": "local", "listen": {"host": "127.0.0.1", "port": 8799},
                                    "default_depth_level": "D2", "max_concurrent_jobs": 1, "max_auto_retries": 2, "confirm_expiry_h": 24,
                                    "confirm_keyframe": False, "library_quota_gb": 8, "import_dir": "~/Madoverse/import",
                                    "work_dir": "~/.cache/madoverse/work", "min_free_disk_gb": 3, "trash_retention_days": 30,
                                    "keep_voice_audio": False}))
        cfg = load_config(str(path))
        self.assertEqual((cfg.port, cfg.max_attempts, cfg.quota_bytes, cfg.min_free_bytes, cfg.trash_days),
                         (8799, 3, 8 * 2**30, 3 * 2**30, 30))
        self.assertEqual(cfg.import_dir, Path.home() / "Madoverse" / "import")
        self.assertEqual(cfg.depth_adapter, "midas_small_opencv")
        for bad in ({"listen": {"host": "0.0.0.0", "port": 1}}, {"max_concurrent_jobs": 2}, {"compute_host": "remote:mac"}, {"nonsense": 1},
                    {"depth_adapter": "video_depth_anything"}):
            path.write_text(json.dumps(bad))
            with self.assertRaises(ValueError, msg=bad):
                load_config(str(path))

    def test_tools_die_with_the_studio(self):
        """Killed right around a tool's start (between fork and prctl), the Studio still leaves no tool behind."""
        import random
        parent = TMP / "tool_parent.py"
        marker = f"{30 + random.random():.6f}"
        parent.write_text("import sys\nsys.path.insert(0, sys.argv[1])\nfrom madoverse_studio.tools import Runner\n"
                          "r = Runner(0)\nprint('go', flush=True)\nr.run('job', ['sleep', sys.argv[2]], timeout=60)\n")
        for _ in range(60):
            p = subprocess.Popen([sys.executable, str(parent), str(ROOT / "studio"), marker], stdout=subprocess.PIPE, text=True)
            p.stdout.readline()
            time.sleep(random.random() * 0.003)
            p.kill()
            p.wait()
        time.sleep(1.0)
        rows = subprocess.run(["ps", "-eo", "pid,args"], capture_output=True, text=True).stdout.splitlines()
        left = [r.split(None, 1) for r in rows if r.split(None, 1)[1:] and r.split(None, 1)[1].startswith(("sleep " + marker, "nice -n 0 sleep " + marker))]
        for pid, _ in left:
            os.kill(int(pid), signal.SIGKILL)
        self.assertEqual(left, [], "tools outlived the Studio")

    def test_t51_requests_only_through_the_relay(self):
        s = Studio("t51").start()
        try:
            self.assertEqual(s.call("GET", "/health")[0], 200)
            self.assertEqual(s.call("GET", "/health", secret="")[0], 403, "no shared secret")
            self.assertEqual(s.call("GET", "/health", secret="0" * 32)[0], 403, "wrong shared secret")
            self.assertEqual(s.call("GET", "/health", host="evil.example:80")[0], 403, "foreign Host (DNS rebinding)")
            self.assertEqual(s.call("POST", "/imports", {"path": "/etc/passwd", "rights": {}}, secret="")[0], 403)
            status, body = s.call("POST", "/imports", {"path": str(media() / "landscape.mkv"), "rights": {"confirmed": True, "author": "x", "license": "own"}},
                                  via_window=True)
            self.assertEqual(status, 400, "a page may only import from the import folder")
            status, body = s.call("POST", "/imports", {"candidate": "../x.mkv", "rights": {}}, via_window=True)
            self.assertEqual(status, 400)
            secret_file = s.run_dir / "madoverse" / "studio.secret"
            self.assertEqual(secret_file.stat().st_mode & 0o777, 0o600, "the secret is private")
            self.assertEqual(s.call("GET", "/jobs")[1]["jobs"], [], "nothing was started")
        finally:
            s.stop()
        self.assertFalse(secret_file.exists(), "the secret is removed at a clean stop")

    def test_rights_are_required(self):
        s = Studio("rights").start()
        try:
            shutil.copy(media() / "photo.jpg", s.dir / "import" / "photo.jpg")
            os.utime(s.dir / "import" / "photo.jpg", (time.time() - 60,) * 2)
            for rights in ({}, {"confirmed": True, "license": "own"}, {"confirmed": True, "author": "a"}, {"confirmed": False, "author": "a", "license": "own"}):
                status, body = s.call("POST", "/imports", {"candidate": "photo.jpg", "rights": rights}, via_window=True)
                self.assertEqual(status, 400, rights)
            status, body = s.call("GET", "/candidates")
            self.assertEqual([c["name"] for c in body["candidates"]], ["photo.jpg"])
        finally:
            s.stop()

    def test_t46_video_and_photo_to_installed_packs(self):
        s = Studio("t46").start()
        try:
            src = media() / "landscape.mkv"
            before = sha256(src)
            job_id = s.submit(src, loop_length_s=10, title="Synthetic shore", auto_accept=True)
            job = s.wait(job_id, ("preview_ready",))
            r = job["result"]
            self.assertEqual(r["kind"], "video")
            self.assertEqual(r["depth_level"], "D2")
            self.assertAlmostEqual(r["loop_s"], 10, delta=0.05)
            self.assertGreaterEqual(r["seam_ssim"], 0.95)
            self.assertEqual(r["hfov_source"], "estimated")
            seg = job["stage_results"]["I2"]
            self.assertGreaterEqual(seg["start_ns"], 2_000_000_000, "the 2 s pan is not used")
            self.assertEqual(r["validation"]["holes_px"], 0)
            for key in ("coverage_ratio", "inpainted_ratio", "outpainted_ratio"):
                self.assertIn(key, r["quality"])
            self.assertEqual(len(r["previews"]["p7"]), 7)
            self.assertEqual(len(r["previews"]["sweep"]), 9)
            status, png = s.call("GET", f"/jobs/{job_id}/preview/p7/center/A.png", raw=True)
            self.assertEqual((status, png[:8]), (200, b"\x89PNG\r\n\x1a\n"))
            self.assertTrue(set(job["timings"]) >= {"I1", "I2", "I3", "I4", "I5", "I7"})
            status, job = s.call("POST", f"/jobs/{job_id}/approve")
            self.assertEqual((status, job["state"]), (200, "installed"))
            pack_dir = s.dir / "library" / r["pack_id"] / "1"
            self.assertTrue((pack_dir / "manifest.json").is_file())
            self.assertFalse(os.access(pack_dir / "manifest.json", os.W_OK), "installed versions are read-only")
            self.assertFalse((s.dir / "library" / ".staging" / job_id).exists(), "staging cleared")
            check = subprocess.run([str(BUILD / "madoverse-window"), "--validate-pack", str(pack_dir)], capture_output=True, text=True)
            self.assertEqual(check.returncode, 0, check.stdout[-2000:])
            prov = json.loads((pack_dir / "provenance.json").read_text())
            source = prov["sources"][0]
            self.assertEqual((source["sha256"], source["rights_confirmed"], source["file_name"]), (before, True, "landscape.mkv"))
            self.assertIn("generated_pixels", prov)
            self.assertNotIn(str(s.dir), json.dumps(prov), "no local paths in the provenance")
            self.assertEqual(sha256(src), before, "the source is never changed")
            # T45: the preview (F50) equals the live picture before JPEG at the same eye and time.
            screens = ROOT / "config/sample/madoverse/screens-l2.json"
            eye, live, preview = "0.08,-0.05,0.95", s.dir / "live", s.dir / "f50"
            env = {**os.environ, **s.config["preview_env"], "XDG_STATE_HOME": str(s.dir / "window-state")}
            subprocess.run([str(BUILD / "madoverse-window"), "--run", "--screens", str(screens), "--library", str(s.dir / "library"),
                            "--scene", r["pack_id"], "--mode", "fixed", "--eye", eye, "--paused", "--audio-backend", "none", "--frames", "8",
                            "--output", str(live), "--output-png"], check=True, env=env, capture_output=True, timeout=300)
            done = subprocess.run([str(BUILD / "madoverse-window"), "--render-preview", "--screens", str(screens), "--library", str(s.dir / "library"),
                                   "--scene", r["pack_id"], "--eye", eye, "--time-ms", "0", "--output", str(preview)],
                                  env=env, capture_output=True, text=True, timeout=300)
            self.assertEqual(done.returncode, 0, done.stderr[-1000:])
            from madoverse_scene_app_check import read_png
            for surface in ("A", "B"):
                w1, h1, c1, a = read_png(live / f"{surface}.png")
                w2, h2, c2, b = read_png(preview / "eye0" / f"{surface}.png")
                self.assertEqual((w1, h1), (w2, h2))
                cell = max(8, round(h1 / 40))
                worst = 0
                for y in range(0, h1, 3):
                    for x in range(0, w1, 3):
                        if y < 4 + cell + 2 and x > w1 - 4 - 17 * cell - 2:
                            continue  # the live set code overlay
                        for k in range(3):
                            worst = max(worst, abs(a[y][x * c1 + k] - b[y][x * c2 + k]))
                self.assertLessEqual(worst, 1, f"T45 on the imported pack, surface {surface}: largest difference {worst}")
            self.assertEqual(sha256(s.dir / "import" / "landscape.mkv"), before)
            # A photo becomes an image-based D2 pack (manifest v3) that moves: sky, water, plants.
            photo = s.submit(media() / "photo.jpg", title="Synthetic photo")
            job = s.wait(photo, ("preview_ready",))
            r = job["result"]
            self.assertEqual(r["kind"], "photo")
            self.assertEqual(job["stage_results"]["I2"], {"skipped": "photo"})
            self.assertEqual((r["projection"], r["image_checks"]["pass"], r["image_checks"]["accepted_failures"]), ("perspective", True, []))
            self.assertEqual({c["name"]: c["state"] for c in r["image_checks"]["checks"]},
                             {"resolution": "pass", "horizon_tilt": "pass", "sharpness_far": "pass", "sharpness_near": "pass",
                              "exposure_clipping": "pass", "panorama_seam": "not_run", "near_people": "not_run", "text": "not_run"})
            self.assertEqual([e.rstrip("0123456789") for e in r["motion_effects"]][:1], ["clouds"])
            self.assertTrue({"sea", "trees", "birds"} <= {e.rstrip("0123456789") for e in r["motion_effects"]}, r["motion_effects"])
            self.assertIn("procedural_motion", r["approximations"])
            self.assertIn("procedural_sound", r["approximations"])
            self.assertEqual(r["validation"]["holes_px"], 0)
            # The confirmation list (SPEC 5.9): switching the birds off before approval switches off their
            # flight and their calls in the staged pack; unknown items and non-booleans are refused.
            self.assertEqual({i["id"]: i["enabled"] for i in r["scene_items"]}, {"sky": True, "sea": True, "trees": True, "birds": True})
            status, job = s.call("POST", f"/jobs/{photo}/items", {"birds": False})
            self.assertEqual(status, 200, job)
            self.assertFalse(next(i for i in job["result"]["scene_items"] if i["id"] == "birds")["enabled"])
            self.assertEqual(s.call("POST", f"/jobs/{photo}/items", {"whales": True})[0], 400)
            self.assertEqual(s.call("POST", f"/jobs/{photo}/items", {"sea": "yes"})[0], 400)
            self.assertEqual(s.call("POST", f"/jobs/{photo}/approve")[0], 200)
            self.assertEqual(s.call("POST", f"/jobs/{photo}/items", {"birds": True})[0], 409, "installed packs are not changed")
            photo_pack = s.dir / "library" / r["pack_id"] / "1"
            motion = json.loads((photo_pack / "motion.json").read_text())
            sound = json.loads((photo_pack / "sound.json").read_text())
            self.assertFalse(next(e for e in motion["effects"] if e["id"] == "birds")["enabled"])
            self.assertFalse(next(p for p in sound["point_sources"] if p["id"] == "bird_calls")["enabled"])
            self.assertTrue(next(e for e in motion["effects"] if e["id"].startswith("sea"))["enabled"])
            manifest = json.loads((photo_pack / "manifest.json").read_text())
            self.assertEqual((manifest["schema_version"], manifest["representation"], manifest["motion_file"]), (3, "layered_scene_image", "motion.json"))
            prov = json.loads((photo_pack / "provenance.json").read_text())
            self.assertEqual(prov["import"]["image_checks"]["pass"], True)
            self.assertEqual(prov["import"]["scene_elements"]["license"], "n/a", "the mock's elements are recorded as such")
            self.assertEqual(prov["import"]["motion_effects"], r["motion_effects"])
            # M10: sound from the library, every sound's licence recorded, the confirmation list.
            self.assertEqual(manifest["sound_file"], "sound.json")
            self.assertEqual(set(prov["import"]["sound_sources"]), {"sea_bed", "leaves_bed", "bird_calls", "waves"})
            self.assertTrue(prov["import"]["sounds"] and all(s["license"] == "CC0-1.0" for s in prov["import"]["sounds"]))
            self.assertEqual({i["id"]: i["enabled"] for i in prov["import"]["scene_items"]}, {"sky": True, "sea": True, "trees": True, "birds": False})
            # After installation the pack stays as made; switching an element stores it in library.json,
            # which the Window applies when it shows the pack (SPEC 5.9, 14.1).
            status, body = s.call("GET", f"/library/{r['pack_id']}/1/items")
            self.assertEqual((status, {i["id"]: i["enabled"] for i in body["items"]}), (200, {"sky": True, "sea": True, "trees": True, "birds": False}))
            status, body = s.call("POST", f"/library/{r['pack_id']}/1/items", {"birds": True, "sea": False})
            self.assertEqual((status, {i["id"]: i["enabled"] for i in body["items"]}), (200, {"sky": True, "sea": False, "trees": True, "birds": True}))
            meta = json.loads((s.dir / "library" / r["pack_id"] / "library.json").read_text())
            self.assertEqual({k: v for k, v in meta["switches"].items() if k in ("birds", "bird_calls", "sea_bed", "waves")},
                             {"birds": True, "bird_calls": True, "sea_bed": False, "waves": False})
            self.assertEqual(s.call("POST", f"/library/{r['pack_id']}/1/items", {"whales": True})[0], 400)
            self.assertTrue(next(e for e in json.loads((photo_pack / "motion.json").read_text())["effects"] if e["id"] == "birds") is not None)
            packs = {p["pack_id"]: p for p in s.call("GET", "/library")[1]["packs"]}
            self.assertEqual(len(packs), 2)
        finally:
            s.stop()

    def test_t52_360_needs_the_front_and_keeps_directions(self):
        # A 40 degree front view turned to +120: the panorama's 180 degree wrap is then in view on
        # the side surface (from the eye at 0.2, 0, 0.6 surface B spans 10..90 degrees, the wrap
        # shows at 60).
        s = Studio("t52", crop_hfov_360_deg=40).start()
        try:
            job_id = s.submit(media() / "panorama360.mkv", loop_length_s=10, auto_accept=False)
            job = s.wait(job_id, ("needs_decision",))
            self.assertEqual(job["decision"]["question"], "front")
            self.assertEqual(s.call("POST", f"/jobs/{job_id}/decision", {"front_azimuth_deg": 150})[0], 200)
            job = s.wait(job_id, ("failed",))
            self.assertIn("120", job["reason"], "a front beyond +-120 degrees is refused")
            job_id = s.submit(media() / "panorama360.mkv", loop_length_s=10, auto_accept=False)
            s.wait(job_id, ("needs_decision",))
            self.assertEqual(s.call("POST", f"/jobs/{job_id}/decision", {"front_azimuth_deg": 120})[0], 200)
            job = s.wait(job_id, ("preview_ready",))
            self.assertEqual(job["result"]["kind"], "360")
            self.assertEqual(job["result"]["quality"]["coverage_ratio"], 1)
            self.assertIn("direction_background_without_parallax", job["result"]["approximations"])
            pack = s.dir / "library" / ".staging" / job_id / "pack"
            manifest = json.loads((pack / "manifest.json").read_text())
            background = next(n for n in manifest["nodes"] if n["geometry"] == "infinite_direction_background")
            clip = next(a for a in manifest["assets"] if a["id"] == background["asset_id"])
            self.assertEqual((clip["kind"], clip["projection"]), ("video", "equirectangular_360x180"))
            # S azimuth +120 (the chosen front) is straight ahead (-Z) in W, +210 is to the right (+X), up stays up.
            import math
            m = manifest["T_W_S"]
            def w(az, el=0.0):
                a, e = math.radians(az), math.radians(el)
                d = (math.cos(e) * math.sin(a), math.sin(e), -math.cos(e) * math.cos(a))
                return [sum(m[r][c] * d[c] for c in range(3)) for r in range(3)]
            self.assertAlmostEqual(w(120)[2], -1, places=9)
            self.assertAlmostEqual(w(210)[0], 1, places=9)
            self.assertAlmostEqual(w(0, 90)[1], 1, places=9)
            # No seam where the panorama wraps: the sky rows of surface B change smoothly.
            out = s.dir / "seam"
            done = subprocess.run([str(BUILD / "madoverse-window"), "--render-preview", "--screens", str(ROOT / "config/sample/madoverse/screens-l2.json"),
                                   "--pack", str(pack), "--eye", "0.2,0,0.6", "--time-ms", "500", "--output", str(out)],
                                  capture_output=True, text=True, env={**os.environ, **s.config["preview_env"]})
            self.assertEqual(done.returncode, 0, done.stderr[-1000:])
            from madoverse_scene_app_check import read_png
            image = next(out.rglob("B.png"))
            width, height, channels, rows = read_png(image)
            worst = 0
            for y in range(int(height * 0.05), int(height * 0.35)):
                row = rows[y]
                for x in range(width - 1):
                    a, b = row[x * channels:x * channels + 3], row[(x + 1) * channels:(x + 1) * channels + 3]
                    worst = max(worst, sum(abs(p - q) for p, q in zip(a, b)))
            self.assertLess(worst, 24, f"a step of {worst} between neighbouring sky pixels (seam?)")
        finally:
            s.stop()

    def test_t40_photo_checks_levelling_and_panoramas(self):
        s = Studio("t40").start()
        try:
            # Too few pixels per degree: the user decides, the accepted failure stays in the result.
            small = s.submit(media() / "photo_small.jpg")
            job = s.wait(small, ("needs_decision",))
            self.assertEqual((job["decision"]["question"], [c["name"] for c in job["decision"]["checks"]]), ("image", ["resolution"]))
            self.assertAlmostEqual(job["decision"]["checks"][0]["value"], 960 / 65, places=3)
            self.assertEqual(s.call("POST", f"/jobs/{small}/decision", {})[0], 200)
            job = s.wait(small, ("preview_ready",))
            self.assertEqual(job["result"]["image_checks"]["accepted_failures"], ["resolution"])
            # A horizon rising 1.5 degrees is levelled and checked again, without asking.
            tilted = s.submit(media() / "photo_tilted.jpg")
            job = s.wait(tilted, ("preview_ready",))
            i4 = job["stage_results"]["I4"]
            self.assertAlmostEqual(i4["roll_deg"], 1.5, delta=0.15)
            self.assertEqual(i4["image_checks"]["levelled_from"]["state"], "fail")
            self.assertEqual(next(c for c in i4["image_checks"]["checks"] if c["name"] == "horizon_tilt")["state"], "pass")
            self.assertIn("levelled_horizon", job["result"]["approximations"])
            self.assertAlmostEqual(job["result"]["quality"]["roll_corrected_deg"], i4["roll_deg"], places=6)
            # A cylindrical panorama: its field of view is asked, then its low resolution.
            cyl = s.submit(media() / "panorama_cyl.jpg", projection="cylindrical")
            job = s.wait(cyl, ("needs_decision",))
            self.assertEqual((job["decision"]["question"], job["decision"]["fields"]), ("panorama_fov", ["hfov_deg", "vfov_deg"]))
            self.assertEqual(s.call("POST", f"/jobs/{cyl}/decision", {"hfov_deg": 180, "vfov_deg": 60})[0], 200)
            job = s.wait(cyl, ("needs_decision",))
            self.assertEqual([c["name"] for c in job["decision"]["checks"]], ["resolution"])
            self.assertEqual(s.call("POST", f"/jobs/{cyl}/decision", {})[0], 200)
            job = s.wait(cyl, ("preview_ready",))
            r = job["result"]
            self.assertEqual((r["projection"], r["hfov_deg"]), ("cylindrical", 180))
            self.assertAlmostEqual(r["quality"]["panorama_captured_ratio"], 1 / 6, delta=0.01)
            self.assertIn("extrapolated_directions", r["approximations"])
            self.assertEqual(r["validation"]["holes_px"], 0)
            # A 2:1 picture: is it a 360x180 panorama? Then the front, and its 360 edges are checked.
            pano = s.submit(media() / "photo360.jpg")
            job = s.wait(pano, ("needs_decision",))
            self.assertEqual((job["decision"]["question"], job["decision"]["defaults"]["projection"]), ("projection", "equirectangular"))
            self.assertEqual(s.call("POST", f"/jobs/{pano}/decision", {"projection": "equirectangular", "front_azimuth_deg": 30})[0], 200)
            job = s.wait(pano, ("needs_decision",))
            self.assertEqual([c["name"] for c in job["decision"]["checks"]], ["resolution"], "the 360 edges pass")
            self.assertEqual(s.call("POST", f"/jobs/{pano}/decision", {})[0], 200)
            job = s.wait(pano, ("preview_ready",))
            r = job["result"]
            self.assertEqual((r["projection"], job["stage_results"]["I4"]["front_azimuth_deg"]), ("equirectangular", 30))
            self.assertIn("direction_background_without_parallax", r["approximations"])
            self.assertEqual(next(c for c in r["image_checks"]["checks"] if c["name"] == "panorama_seam")["state"], "pass")
            self.assertIn("clouds", r["motion_effects"])
            # Without motion when asked.
            still = s.submit(media() / "photo.jpg", title="Still", motion=False)
            job = s.wait(still, ("preview_ready",))
            self.assertEqual(job["result"]["motion_effects"], [])
            manifest = json.loads((s.dir / "library" / ".staging" / still / "pack" / "manifest.json").read_text())
            self.assertNotIn("motion_file", manifest)
            status, body = s.call("POST", "/imports", {"candidate": "photo.jpg", "params": {"projection": "fisheye"},
                                                       "rights": {"confirmed": True, "author": "test", "license": "own"}}, via_window=True)
            self.assertEqual(status, 400, body)
        finally:
            s.stop()

    def test_14_5_empty_trash_keeps_the_scene_on_display(self):
        import http.server
        import threading

        class FakeWindow(http.server.BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def do_GET(self):  # noqa: N802
                body = json.dumps({"scene": {"pack_id": "keep_me"}}).encode()
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

        window = http.server.ThreadingHTTPServer(("127.0.0.1", 0), FakeWindow)
        threading.Thread(target=window.serve_forever, daemon=True).start()
        down = Studio("trash_down").start()
        s = Studio("trash", window_url=f"http://127.0.0.1:{window.server_address[1]}").start()
        try:
            for studio in (s, down):
                for pack in ("old_one", "keep_me"):
                    d = studio.dir / "library" / pack / "1"
                    d.mkdir(parents=True)
                    (d / "manifest.json").write_text(json.dumps({"id": pack, "version": 1, "title": pack}))
                    (d / "media.bin").write_bytes(b"x" * 100000)
                    self.assertEqual(studio.call("POST", f"/library/{pack}/trash")[0], 200)
            self.assertGreater(s.call("GET", "/status")[1]["library"]["trash_bytes"], 199999)
            self.assertEqual(down.call("POST", "/library/trash/empty")[0], 409, "without the Window, nothing is deleted")
            status, body = s.call("POST", "/library/trash/empty")
            self.assertEqual((status, body["removed"]), (200, ["old_one"]))
            self.assertGreaterEqual(body["freed_bytes"], 100000)
            self.assertTrue((s.dir / "library" / "keep_me" / "1").exists(), "the pack on display is kept")
        finally:
            s.stop()
            down.stop()
            window.shutdown()

    def test_photo_as_it_is(self):
        """A photo as it is (the user, 2026-10-26: no depth estimated, the default of photo_depth): one plane far
        away (planar_image, D0, the window mode) and a direction background; no provider, no elements; levelled
        as the checks found it; a panorama still goes the depth way."""
        s = Studio("flat").start()
        try:
            status, job = s.call("POST", "/imports", {"candidate": "x.jpg", "params": {"photo_depth": "deep"},
                                                       "rights": {"confirmed": True, "author": "test", "license": "own recording"}}, via_window=True)
            self.assertEqual(status, 400, job)
            photo = s.submit(media() / "photo.jpg", title="As it is", photo_depth="flat")
            job = s.wait(photo, ("preview_ready",))
            r = job["result"]
            self.assertEqual((r["kind"], r["depth_level"], r["projection"]), ("photo", "D0", "perspective"))
            self.assertIn("flat_photo_no_depth", r["approximations"])
            self.assertEqual((r["scene_items"], r["motion_effects"], r["layer_depths_m"]), ([], [], [1500]))
            self.assertEqual(r["validation"]["holes_px"], 0)
            self.assertEqual(job["stage_results"]["I5"]["provider"], {"provider": "none", "model": "photo as it is (D0)"})
            self.assertEqual(s.call("POST", f"/jobs/{photo}/approve")[0], 200)
            pack = s.dir / "library" / r["pack_id"] / "1"
            manifest = json.loads((pack / "manifest.json").read_text())
            self.assertEqual((manifest["schema_version"], manifest["representation"], manifest["experience"], manifest["eye_z_mode"]),
                             (4, "planar_image", {"mode": "window"}, "fixed"))
            self.assertEqual([n["geometry"] for n in manifest["nodes"]], ["infinite_direction_background", "plane"])
            plane = manifest["nodes"][1]["corners_m"]
            self.assertLess(plane["bottom_left"][2], -1000, "the photo is far away")
            self.assertFalse((pack / "motion.json").exists() or (pack / "sound.json").exists())
            provenance = json.loads((pack / "provenance.json").read_text())
            self.assertEqual(provenance["import"]["depth"], {"provider": "none", "model": "photo as it is (D0)"})
            self.assertTrue(provenance["sources"][0]["rights_confirmed"])
            # A tilted photo is levelled before it is placed; the view narrows by the zoom.
            tilted = s.submit(media() / "photo_tilted.jpg", photo_depth="flat", auto_accept=True)
            r = s.wait(tilted, ("preview_ready",))["result"]
            self.assertIn("levelled_horizon", r["approximations"])
            self.assertNotEqual(r["quality"].get("roll_corrected_deg", 0), 0)
            # A 360 panorama is not a flat picture: it goes the depth way even when flat is asked for.
            pano = s.submit(media() / "photo360.jpg", photo_depth="flat", auto_accept=True, front_azimuth_deg=0)
            r = s.wait(pano, ("preview_ready",))["result"]
            self.assertNotEqual(r["depth_level"], "D0")
        finally:
            s.stop()

    @unittest.skipUnless(sys.platform == "darwin", "HEIC photos are read on macOS only (madoverse-import through ImageIO)")
    def test_heic_photo(self):
        """An iPhone's HEIC photo (2026-10-27): listed and accepted as a photo, surveyed upright, made a photo as it is."""
        heic = TMP / "beach.heic"
        if not heic.exists():
            subprocess.run(["sips", "-s", "format", "heic", str(media() / "photo.jpg"), "--out", str(heic)], check=True, capture_output=True)
        s = Studio("heic").start()
        try:
            photo = s.submit(heic, title="HEIC", photo_depth="flat")
            job = s.wait(photo, ("preview_ready",))
            r = job["result"]
            self.assertEqual((r["kind"], r["depth_level"]), ("photo", "D0"))
            self.assertEqual(job["stage_results"]["I1"]["survey"]["kind"], "image")
            self.assertEqual(s.call("POST", f"/jobs/{photo}/approve")[0], 200)
            pack = s.dir / "library" / r["pack_id"] / "1"
            self.assertEqual(json.loads((pack / "manifest.json").read_text())["representation"], "planar_image")
            provenance = json.loads((pack / "provenance.json").read_text())
            self.assertEqual(provenance["sources"][0]["file_name"], "beach.heic")
            self.assertEqual(provenance["sources"][0]["sha256"], sha256(heic))
            check = subprocess.run([str(BUILD / "madoverse-window"), "--validate-pack", str(pack)], capture_output=True, text=True)
            self.assertEqual(check.returncode, 0, check.stdout[-2000:])
        finally:
            s.stop()

    def test_unusable_clip_kept_as_flat_video(self):
        """SPEC 14.5: a clip with no still segment asks: keep it as a flat video (D0), another start, or cancel."""
        s = Studio("d0").start()
        try:
            job_id = s.submit(media() / "pan.mkv", loop_length_s=10)
            job = s.wait(job_id, ("needs_decision",))
            self.assertEqual((job["decision"]["question"], job["decision"]["defaults"]["save_as"]), ("unusable", "d0"))
            self.assertIn("no still segment", job["decision"]["message"])
            self.assertEqual(s.call("POST", f"/jobs/{job_id}/decision", {"save_as": "d0"})[0], 200)
            job = s.wait(job_id, ("preview_ready",))
            r = job["result"]
            self.assertEqual(r["depth_level"], "D0")
            self.assertIn("planar_video_no_depth", r["approximations"])
            self.assertEqual(r["validation"]["holes_px"], 0, "the direction background fills what the plane does not cover")
            self.assertEqual(s.call("POST", f"/jobs/{job_id}/approve")[0], 200)
            pack = s.dir / "library" / r["pack_id"] / "1"
            check = subprocess.run([str(BUILD / "madoverse-window"), "--validate-pack", str(pack)], capture_output=True, text=True)
            self.assertEqual(check.returncode, 0, check.stdout[-2000:])
            # An automatic run does not decide for the user: it fails with the reason.
            auto = s.submit(media() / "pan.mkv", loop_length_s=10, auto_accept=True, title="auto")
            self.assertIn("no still segment", s.wait(auto, ("failed",))["reason"])
        finally:
            s.stop()

    def test_segment_decision_and_cancel(self):
        s = Studio("decide").start()
        try:
            # 12 s of still camera, 30 s asked: the user decides (SPEC 2.1 step 2).
            job_id = s.submit(media() / "landscape.mkv")
            job = s.wait(job_id, ("needs_decision",))
            self.assertEqual(job["decision"]["question"], "segment")
            self.assertLessEqual(job["decision"]["defaults"]["loop_length_s"], 12)
            self.assertEqual(s.call("POST", f"/jobs/{job_id}/decision", {"hfov_deg": 50})[0], 400, "only the asked fields")
            self.assertEqual(s.call("POST", f"/jobs/{job_id}/decision", {"loop_length_s": 10.5})[0], 200)
            job = s.wait(job_id, ("preview_ready",))
            self.assertAlmostEqual(job["result"]["loop_s"], 10.5, delta=0.05)
            self.assertEqual(s.call("POST", f"/jobs/{job_id}/discard")[1]["state"], "discarded")
            self.assertFalse((s.dir / "library" / ".staging" / job_id).exists())
            self.assertEqual(s.call("POST", f"/jobs/{job_id}/approve")[0], 409, "a discarded job cannot be installed")
            # Cancelling a running job stops its tool and leaves nothing behind.
            job_id = s.submit(media() / "landscape.mkv", loop_length_s=10, auto_accept=True)
            s.wait(job_id, ("running",), stage="I3")
            self.assertEqual(s.call("POST", f"/jobs/{job_id}/cancel")[1]["state"], "cancelled")
            time.sleep(1.0)
            self.assertFalse((s.dir / "state" / "work" / job_id).exists())
            self.assertFalse(tool_processes(job_id), "no tool left running")
            self.assertEqual(s.job(job_id)["state"], "cancelled")
        finally:
            s.stop()

    def test_t38_restart_in_every_stage_and_state(self):
        s = Studio("t38").start()
        try:
            job_id = s.submit(media() / "landscape.mkv", loop_length_s=10, auto_accept=True)
            interrupted = []
            for stage in ("I1", "I2", "I3", "I5", "I7"):
                end = time.time() + 300
                while time.time() < end:
                    job = s.job(job_id)
                    if job["state"] == "running" and job["stage"] >= stage and job["stage"] not in job["stage_results"]:
                        break
                    if job["state"] == "preview_ready":
                        break
                    time.sleep(0.05)
                if job["state"] != "running":
                    break
                s.kill()  # SIGKILL: no chance to clean up
                interrupted.append(job["stage"])
                time.sleep(0.5)
                self.assertFalse(tool_processes(job_id), f"tools died with the Studio ({job['stage']})")
                s.start()
                after = s.job(job_id)
                self.assertIn(after["state"], ("suspended", "running"))
                self.assertTrue(any(e["to_state"] == "suspended" and e["message"].startswith("resume at") for e in s.call("GET", f"/jobs/{job_id}")[1]["events"]))
            job = s.wait(job_id, ("preview_ready",))
            self.assertGreaterEqual(len(set(interrupted)), 4, f"interrupted in {interrupted}")
            done = [e["message"] for e in job["events"] if e["message"].endswith(" done")]
            self.assertEqual(sorted(done), sorted(set(done)), "no finished stage ran twice")
            # Queued, needs_decision and preview_ready survive a kill as they are.
            waiting = s.submit(media() / "panorama360.mkv", loop_length_s=10)
            queued = s.submit(media() / "photo.jpg")
            s.wait(waiting, ("needs_decision",))
            s.kill()
            s.start()
            self.assertEqual(s.job(job_id)["state"], "preview_ready")
            self.assertEqual(s.job(waiting)["state"], "needs_decision")
            self.assertIn(s.job(queued)["state"], ("queued", "running", "preview_ready"))
            s.wait(queued, ("preview_ready",))
            self.assertEqual(s.call("POST", f"/jobs/{job_id}/approve")[1]["state"], "installed")
            # A second Studio on the same state directory refuses to start.
            twin = subprocess.run([sys.executable, "-m", "madoverse_studio", "--config", str(s.config_path), "serve"], env=s.env,
                                  capture_output=True, text=True, timeout=30)
            self.assertNotEqual(twin.returncode, 0)
        finally:
            s.stop()

    def test_t39_provider_failures_are_told_apart(self):
        s = Studio("t39", mock_script=["timeout", "429", "5xx", "garbage", "ok", "safety"], max_attempts=3).start()
        try:
            a = s.submit(media() / "photo.jpg", title="a")
            job = s.wait(a, ("failed",))
            self.assertIn("server_error after 3 attempt", job["reason"])
            kinds = [e["message"] for e in job["events"] if "retry" in e["message"]]
            self.assertTrue(any("timeout" in k for k in kinds) and any("rate_limited" in k for k in kinds), kinds)
            self.assertEqual(job["attempt"], 3)
            b = s.submit(media() / "photo.jpg", title="b")
            job = s.wait(b, ("preview_ready",))
            self.assertEqual(job["attempt"], 2, "a malformed answer is retried")
            c = s.submit(media() / "photo.jpg", title="c")
            job = s.wait(c, ("failed",))
            self.assertIn("safety_refusal", job["reason"])
            self.assertEqual(job["attempt"], 1, "a safety refusal is not retried")
            self.assertFalse((s.dir / "library" / ".staging" / c).exists(), "no partial pack")
        finally:
            s.stop()

    def test_t48_library_versions_trash_quota(self):
        s = Studio("t48").start()
        try:
            first = s.submit(media() / "photo.jpg", title="Same")
            s.wait(first, ("preview_ready",))
            pack_id = s.call("POST", f"/jobs/{first}/approve")[1]["result"]["pack_id"]
            v1 = s.dir / "library" / pack_id / "1"
            before = {p.relative_to(v1): sha256(p) for p in v1.rglob("*") if p.is_file()}
            second = s.submit(media() / "photo.jpg", title="Same", layers=2)
            s.wait(second, ("preview_ready",))
            self.assertEqual(s.call("POST", f"/jobs/{second}/approve")[1]["result"]["version"], 2)
            self.assertEqual({p.relative_to(v1): sha256(p) for p in v1.rglob("*") if p.is_file()}, before, "version 1 unchanged")
            with self.assertRaises(PermissionError):
                (v1 / "manifest.json").write_text("{}")
            self.assertEqual(s.call("POST", f"/library/{pack_id}/meta", {"favorite": True, "tags": ["sea"]})[0], 200)
            # The place on the library's globe (ui-design-brief.md 6 C): kept to 0.01 degree, checked, removable.
            status, meta = s.call("POST", f"/library/{pack_id}/meta", {"place": {"lat": 35.40987, "lon": 138.72612}})
            self.assertEqual((status, meta["place"]), (200, {"lat": 35.41, "lon": 138.73, "source": "manual"}))
            for bad in ({"lat": 91, "lon": 0}, {"lat": 0, "lon": 181}, {"lat": True, "lon": 0}, {"lat": "35", "lon": 0}, {"lat": 0},
                        {"lat": 0, "lon": 0, "source": "exif"}, {"lat": 0, "lon": 0, "x": 1}, [35, 138]):
                self.assertEqual(s.call("POST", f"/library/{pack_id}/meta", {"place": bad})[0], 400, bad)
            listed = {p["pack_id"]: p for p in s.call("GET", "/library")[1]["packs"]}
            self.assertEqual(listed[pack_id]["place"], {"lat": 35.41, "lon": 138.73, "source": "manual"}, "listed with its place")
            status, meta = s.call("POST", f"/library/{pack_id}/meta", {"place": None})
            self.assertEqual((status, meta["place"]), (200, None))
            self.assertIn("place", json.loads((s.dir / "library" / pack_id / "library.json").read_text()), "removed: null, not absent")
            self.assertEqual(s.call("POST", f"/library/{pack_id}/trash")[0], 200)
            meta = json.loads((s.dir / "library" / pack_id / "library.json").read_text())
            self.assertTrue(meta["trashed_at"] and meta["favorite"] and meta["tags"] == ["sea"])
            self.assertEqual(s.call("POST", f"/library/{pack_id}/restore")[0], 200)
            self.assertIsNone(json.loads((s.dir / "library" / pack_id / "library.json").read_text())["trashed_at"])
            status, prov = s.call("GET", f"/library/{pack_id}/2/provenance")
            self.assertEqual((status, prov["sources"][0]["file_name"]), (200, "photo.jpg"))
            # Expired trash goes, except what is on display.
            from madoverse_studio.library import Library
            lib = Library(s.dir / "library", 30)
            lib.trash(pack_id)
            later = dt.datetime.now(dt.timezone.utc) + dt.timedelta(days=31)
            self.assertEqual(lib.purge({pack_id}, later), [], "never the pack on display")
            self.assertEqual(lib.purge(set(), dt.datetime.now(dt.timezone.utc) + dt.timedelta(days=29)), [], "not before 30 days")
            self.assertEqual(lib.purge(set(), later), [pack_id])
            self.assertFalse((s.dir / "library" / pack_id).exists())
            # An authored pack's provenance gives its default place until library.json says otherwise.
            authored = Library(s.dir / "authored", 30)
            (s.dir / "authored" / "door" / "1").mkdir(parents=True)
            (s.dir / "authored" / "door" / "1" / "manifest.json").write_text(json.dumps({"title": "Door", "provenance_file": "provenance.json"}))
            (s.dir / "authored" / "door" / "1" / "provenance.json").write_text(json.dumps(
                {"schema_version": 1, "origin": "authored", "sources": [], "place": {"lat": 35.51, "lon": 138.76, "source": "authored"}}))
            self.assertEqual(authored.place("door"), {"lat": 35.51, "lon": 138.76, "source": "authored"})
            authored.set_meta("door", place=None)
            self.assertIsNone(authored.place("door"), "removed by the user")
            authored.set_meta("door", place={"lat": -33.87, "lon": 151.21})
            self.assertEqual(authored.place("door")["source"], "manual")
        finally:
            s.stop()
        q = Studio("quota", quota_bytes=1).start()
        try:
            job = q.wait(q.submit(media() / "photo.jpg"), ("failed",))
            self.assertIn("quota", job["reason"])
        finally:
            q.stop()

    def test_t49_secret_stays_out_of_files(self):
        s = Studio("t49").start()
        try:
            secret = s.secret
            s.wait(s.submit(media() / "photo.jpg"), ("preview_ready",))
        finally:
            s.stop()
        out, err = s.proc.stdout.read(), s.proc.stderr.read()
        self.assertNotIn(secret, out + err)
        leaks = [p for p in s.dir.rglob("*") if p.is_file() and secret.encode() in p.read_bytes()]
        self.assertEqual(leaks, [], "the shared secret is only in its own file (removed at stop)")

    @unittest.skipUnless(MODEL.exists(), "depth model not fetched (scripts/fetch-depth-model.sh): not_run")
    def test_t46_local_depth_model(self):
        s = Studio("local", depth_adapter="midas_small_opencv").start()
        try:
            job_id = s.submit(media() / "landscape.mkv", loop_length_s=10, auto_accept=True)
            job = s.wait(job_id, ("preview_ready",), timeout=1200)
            q = job["result"]["quality"]
            print(f"\n  local MiDaS: I5 {job['timings']['I5'] / 1000:.1f} s, depth_temporal_cv_median {q.get('depth_temporal_cv_median')}, "
                  f"layers {job['result']['layer_depths_m']}", file=sys.stderr)
            self.assertIn("relative_depth", job["result"]["approximations"])
            self.assertEqual(job["stage_results"]["I5"]["provider"]["provider"], "midas_small_opencv")
            # A photo through the local models: MiDaS, and the segmentation when it is installed.
            photo = s.wait(s.submit(media() / "photo.jpg", auto_accept=True), ("preview_ready",), timeout=1200)
            r = photo["result"]
            segmentation = ROOT / "local" / "models" / "ade20k_mobilenetv2dilated_c1.onnx"
            if segmentation.exists():
                self.assertIn("segmented_elements", r["approximations"])
                self.assertIn("near_people", {c["name"] for c in r["image_checks"]["checks"] if c["state"] != "not_run"})
                self.assertIn("ADE20K", photo["stage_results"]["I5"]["elements"]["model"])
                print(f"  local segmentation: I5 {photo['timings']['I5'] / 1000:.1f} s, elements {r['elements']}, motion {r['motion_effects']}",
                      file=sys.stderr)
            else:
                print("  local segmentation: not_run (model absent)", file=sys.stderr)
            self.assertEqual(r["validation"]["holes_px"], 0)
        finally:
            s.stop()


def tool_processes(job_id: str) -> list[str]:
    out = subprocess.run(["ps", "-eo", "args"], capture_output=True, text=True).stdout.splitlines()
    return [line for line in out if job_id in line and ("madoverse-import" in line or "madoverse-window" in line)]


if __name__ == "__main__":
    for tool in ("madoverse-import", "madoverse-window", "madoverse-make-import-media"):
        if not (BUILD / tool).exists():
            sys.exit(f"build/{tool} missing (make)")
    unittest.main(verbosity=2)
