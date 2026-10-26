#!/usr/bin/env python3
"""Integration checks of scene packs in `madoverse-window` (SPEC 6, 7.2, 11.4, 14, 18.1, M5).

Runs the real binary with software EGL on window_lab (written by build/madoverse-make-window-lab)
and small packs written here, in a temporary library: T18 scene change (fade, one content epoch
per change, the old scene kept on failure), T31 control page operations with Studio absent,
T51 request-origin checks (Host, Origin, session token) on the Window side, startup scene,
F50 preview identical to the live images before JPEG (T45 Window side), the pack validator CLI
(T20, T30). No camera, display, browser or sound card.
"""
import json
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import unittest
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from madoverse_window_app_check import BINARY, ENV, ROOT, Server, small_screens  # noqa: E402

MAKE_LAB = ROOT / "build" / "madoverse-make-window-lab"
SAMPLES = ROOT / "config" / "sample" / "madoverse"


def read_png(path):
    """8-bit RGB/RGBA, non-interlaced PNG -> (width, height, channels, rows of bytes)."""
    data = Path(path).read_bytes()
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    pos, idat, width = 8, b"", 0
    while pos < len(data):
        length, kind = struct.unpack(">I4s", data[pos:pos + 8])
        chunk = data[pos + 8:pos + 8 + length]
        if kind == b"IHDR":
            width, height, depth, colour, _, _, interlace = struct.unpack(">IIBBBBB", chunk)
            assert depth == 8 and colour in (2, 6) and interlace == 0, (depth, colour, interlace)
            channels = 3 if colour == 2 else 4
        elif kind == b"IDAT":
            idat += chunk
        pos += 12 + length
    raw = zlib.decompress(idat)
    stride = width * channels
    rows, previous = [], bytearray(stride)
    for y in range(height):
        kind = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for x in range(stride):
            a = line[x - channels] if x >= channels else 0
            b = previous[x]
            c = previous[x - channels] if x >= channels else 0
            if kind == 1:
                line[x] = (line[x] + a) & 255
            elif kind == 2:
                line[x] = (line[x] + b) & 255
            elif kind == 3:
                line[x] = (line[x] + (a + b) // 2) & 255
            elif kind == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append(bytes(line))
        previous = line
    return width, height, channels, rows


def still_pack(library, pack_id="still_lab", broken=False, in_front=False):
    """A D2 pack of two image planes and a sky, written with minimal PNGs (no media)."""
    directory = Path(library) / pack_id / "1"
    directory.mkdir(parents=True, exist_ok=True)

    def png(path, width, height, rgb):
        raw = b"".join(b"\x00" + bytes(rgb) * width for _ in range(height))
        def chunk(kind, body):
            return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)
        Path(path).write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)) +
                               chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))

    png(directory / "sky.png", 64, 32, (120, 160, 220))
    png(directory / "wall.png", 8, 8, (200, 120, 40))
    if not broken:
        png(directory / "post.png", 8, 8, (40, 160, 80))
    z_post = 0.1 if in_front else -0.5
    manifest = {
        "schema_version": 2, "id": pack_id, "version": 1, "title": pack_id, "representation": "layered_scene_video", "depth_level": "D2",
        "origin": "authored", "world_units": "meters", "supported_eye_volume": {"min_m": [-0.2, -0.15, 0.6], "max_m": [0.2, 0.15, 1.2]},
        "assets": [{"id": "sky", "kind": "image", "path": "sky.png", "projection": "equirectangular_360x180"},
                   {"id": "wall", "kind": "image", "path": "wall.png"}, {"id": "post", "kind": "image", "path": "post.png"}],
        "nodes": [{"id": "sky", "geometry": "infinite_direction_background", "asset_id": "sky"},
                  {"id": "wall", "geometry": "plane", "asset_id": "wall",
                   "corners_m": {"bottom_left": [-0.8, -0.6, -3], "bottom_right": [0.8, -0.6, -3], "top_left": [-0.8, 0.4, -3]}},
                  {"id": "post", "geometry": "plane", "asset_id": "post",
                   "corners_m": {"bottom_left": [-0.05, -0.1, z_post], "bottom_right": [0.05, -0.1, z_post], "top_left": [-0.05, 0.1, z_post]}}],
    }
    (directory / "manifest.json").write_text(json.dumps(manifest))
    return directory


class SceneWindow(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.library = Path(tempfile.mkdtemp(prefix="madoverse-library-"))
        subprocess.run([str(MAKE_LAB), str(cls.library)], check=True, capture_output=True)
        still_pack(cls.library)
        still_pack(cls.library, "broken_lab", broken=True)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.library, ignore_errors=True)

    def setUp(self):
        self.directory = tempfile.mkdtemp(prefix="madoverse-scene-run-")
        self.env = dict(ENV, XDG_STATE_HOME=str(Path(self.directory) / "state"))

    def tearDown(self):
        shutil.rmtree(self.directory, ignore_errors=True)

    def runtime(self, **settings):
        path = Path(self.directory) / "runtime.json"
        path.write_text(json.dumps({"schema_version": 1, "audio": {"backend": "null"}, **settings}))
        return path

    def server(self, layout="screens-l2.json", *extra, runtime=None):
        return Server(small_screens(layout, self.directory), "--library", str(self.library), "--runtime", str(runtime or self.runtime()), *extra,
                      env=self.env)

    def manifests(self, server, seconds, until=None):
        """The frame sets published for `seconds`, or until `until(sets)` holds."""
        out, after, epoch = [], "0", ""
        end = time.time() + seconds
        while time.time() < end and not (until and until(out)):
            code, _, manifest = server.latest(after, epoch, wait=200)
            if code == 200:
                out.append(manifest)
                after, epoch = manifest["frame_set_id"], manifest["server_epoch"]
        return out

    def activate(self, server, pack_id, version=None, **kwargs):
        body = {"pack_id": pack_id}
        if version:
            body["version"] = version
        return server.request("/api/v1/scenes/activate", "POST", body=body, **kwargs)

    def wait_scene(self, server, pack_id, timeout=20):
        return server.wait_for(lambda: (lambda s: s if s["scene"]["pack_id"] == pack_id and s["scene"]["transition"]["phase"] == "idle" else None)(
            server.json("/api/v1/status")), timeout)

    def change_gaps_ms(self, server, pack_id, timeout=20):
        """Activates pack_id; the gaps between the render-cycle starts of the sets published until it is
        shown and settled (an upper bound on the cycle intervals: a set missed between two polls widens
        a gap)."""
        self.assertEqual(self.activate(server, pack_id)[0], 202)
        starts, after, epoch, checked, settled = [], "0", "", 0.0, None
        end = time.time() + timeout
        while time.time() < end and (settled is None or time.time() < settled):
            code, _, manifest = server.latest(after, epoch, wait=200)
            if code == 200:
                starts.append(int(manifest["started_ns"]))
                after, epoch = manifest["frame_set_id"], manifest["server_epoch"]
            if settled is None and time.time() - checked > 0.25:
                checked = time.time()
                scene = server.json("/api/v1/status")["scene"]
                if scene["pack_id"] == pack_id and scene["transition"]["phase"] == "idle":
                    settled = time.time() + 0.5
        self.assertIsNotNone(settled, f"the change to {pack_id} settles within {timeout} s")
        return [(b - a) / 1e6 for a, b in zip(starts, starts[1:])]

    def test_t18_scene_change(self):
        server = self.server()
        try:
            scenes = server.json("/api/v1/scenes")
            ids = [s["pack_id"] for s in scenes["scenes"]]
            self.assertEqual(ids[0], "foundation_lab")
            self.assertTrue({"window_lab", "still_lab", "broken_lab"} <= set(ids))
            self.assertEqual(server.json("/api/v1/status")["scene"]["pack_id"], "foundation_lab", "startup without a remembered scene")
            code, _, body = self.activate(server, "window_lab")
            self.assertEqual(code, 202, body)
            # Until 10 sets of window_lab: under software rendering its first draw waits for the
            # shader compile (below), 3 to 6 s on this host.
            sets = self.manifests(server, 30.0, until=lambda s: sum(m["content"]["pack_id"] == "window_lab" for m in s) >= 10)
            packs = [m["content"]["pack_id"] for m in sets]
            switch = packs.index("window_lab")
            self.assertTrue(all(p == "foundation_lab" for p in packs[:switch]) and all(p == "window_lab" for p in packs[switch:]),
                            "T18 one switch, no set of a mixed or earlier scene after it")
            before, after = sets[switch - 1]["content"], sets[switch]["content"]
            self.assertGreater(int(after["content_epoch"]), int(before["content_epoch"]), "T18 the change commits a new content epoch")
            pts = [m["content"]["asset_pts"] for m in sets[switch:]]
            self.assertTrue(all(set(p) == {"timecode", "timecode_matte"} for p in pts), "the PTS vector holds every video of the pack")
            self.assertTrue(all(p["timecode"]["frame_index"] == p["timecode_matte"]["frame_index"] for p in pts), "T19 RGB and matte show one frame")
            status = self.wait_scene(server, "window_lab")
            vp = status["viewpoint"]
            distance = vp["scene_window_distance_m"]
            expected = "tracked" if distance < 0.5 else "smoothed" if distance < 1.5 else "fixed"
            self.assertEqual((vp["scene_z_mode_source"], vp["scene_z_mode"]), ("geometry", expected),
                             f"T53 the pack's depth-axis mode follows its geometry ({distance} m behind the window)")
            self.assertEqual(status["eye"]["z_mode"], expected, "T53 the mode is switched at the change (during the fade)")
            self.assertEqual(status["scene"]["depth_level"], "D2")
            self.assertTrue(status["scene"]["depth_window"])
            self.assertEqual(status["scene"]["transition"]["commits"], 1)
            self.assertIn("playback", status)
            metrics = server.json("/api/v1/metrics")
            # On a GPU a change keeps every cycle start within two periods (measured 36.5 ms on the
            # display host). llvmpipe, with the shader cache off, compiles the scene shaders' variants
            # at the first draw after this commit: one cycle of 2.9 s of render-thread CPU on this
            # host's P-cores and 4.5 s on its low-power cores (M12; under 1.5 s only on an idle host),
            # so under software rendering the loop is timed on a later change to window_lab (below).
            software = server.json("/api/v1/status")["renderer"]["software_renderer"]
            if not software:
                self.assertLess(metrics["render"]["cycle_interval_max_ms_10s"], 2 * 33.4, "the change does not stop the render loop")
            # A pack that fails its checks: the current scene stays, with the reason.
            code, _, _ = self.activate(server, "broken_lab")
            self.assertEqual(code, 202)
            status = server.wait_for(lambda: (lambda s: s if s["scene"]["transition"]["last_error"] else None)(server.json("/api/v1/status")), 20)
            self.assertIn("missing file post.png", status["scene"]["transition"]["last_error"])
            self.assertEqual(status["scene"]["pack_id"], "window_lab", "T18 the old scene is kept when the new one fails")
            self.assertTrue(all(m["content"]["pack_id"] == "window_lab" for m in self.manifests(server, 0.5)))
            # A pack without media: no playback, playback commands refused.
            self.assertEqual(self.activate(server, "still_lab")[0], 202)
            status = self.wait_scene(server, "still_lab")
            self.assertNotIn("playback", status)
            self.assertEqual(server.request("/api/v1/playback?action=pause", "POST")[0], 409)
            self.assertEqual(self.activate(server, "foundation_lab")[0], 202)
            status = self.wait_scene(server, "foundation_lab")
            self.assertEqual((status["viewpoint"]["scene_z_mode"], status["viewpoint"]["scene_z_mode_source"]), ("tracked", "builtin"))
            if software:
                # window_lab again, its shader variants compiled: preparation stays off the render
                # thread and the upload is sliced, so the cycles keep coming through the whole change
                # (at most 65 ms apart on this host at load 11-13; preparing window_lab on the render
                # thread would stop the loop for 0.5 s or more).
                gaps = self.change_gaps_ms(server, "window_lab")
                self.assertTrue(gaps)
                self.assertLess(max(gaps), 500, "the change does not stop the render loop")
            self.assertEqual(self.activate(server, "nothing")[0], 404)
            self.assertEqual(server.request("/api/v1/scenes/activate", "POST", body="{\"pack_id\":1}")[0], 400)
            self.assertEqual(server.request("/api/v1/scenes/activate", "POST", body={"pack_id": "still_lab", "extra": 1})[0], 400)
        finally:
            self.assertEqual(server.stop()[0], 0)

    def test_t18_change_when_cycles_overrun(self):
        """A change finishes when no render cycle leaves idle time in its period (M12: it waited forever).
        At 240 Hz the period is 4.2 ms, which window_lab's cycles exceed under software rendering."""
        server = self.server("screens-l2.json", "--scene", "window_lab", runtime=self.runtime(render_target_hz=240))
        try:
            # (Cycles, not frame sets: at this rate a set's deadline is a few 4.2 ms periods, so none is published.)
            self.assertTrue(server.wait_for(lambda: server.json("/api/v1/metrics")["render"]["cycles"] >= 2, 30))
            first = (time.time(), server.json("/api/v1/metrics")["render"]["cycles"])
            time.sleep(1.0)
            rate = (server.json("/api/v1/metrics")["render"]["cycles"] - first[1]) / (time.time() - first[0])
            if rate > 0.8 * 240:
                self.skipTest(f"the cycles fit a 4.2 ms period here ({rate:.0f} per second): none overruns")
            # Both ways: still_lab is a few small images, window_lab's upload (video textures with
            # their mip storage) takes several slices.
            for pack_id, commits in (("still_lab", 2), ("window_lab", 3)):
                self.assertEqual(self.activate(server, pack_id)[0], 202)
                status = self.wait_scene(server, pack_id, 30)
                self.assertTrue(status, f"T18 the change to {pack_id} finishes: {server.json('/api/v1/status')['scene']['transition']}")
                self.assertEqual(status["scene"]["transition"]["commits"], commits)
        finally:
            self.assertEqual(server.stop()[0], 0)

    def test_t31_control_operations(self):
        server = self.server("screens-one.json", "--scene", "window_lab")
        try:
            code, headers, page = server.request("/control")
            self.assertEqual(code, 200)
            self.assertIn(b'name="madoverse-token"', page)
            self.assertNotIn(b"{{MADOVERSE_TOKEN}}", page)
            self.assertEqual(server.request("/madoverse/control.js")[0], 200)
            status = server.json("/api/v1/status")
            self.assertEqual(status["scene"]["pack_id"], "window_lab")
            self.assertFalse(status["studio"]["available"], "T31 works with Studio absent")
            # The first frame set (software GL compiles the shaders first; about 2 s since M9's motion shader).
            server.wait_for(lambda: server.latest(wait=200)[2], 20)
            # Tracking off: every surface uses the reference eye; on again: the trajectory.
            self.assertEqual(server.request("/api/v1/tracking", "POST", body={"enabled": False})[0], 204)
            time.sleep(0.2)
            eyes = [m["eye"] for m in self.manifests(server, 0.6)[-5:]]
            self.assertTrue(eyes and all(e["source"] == "reference" and e["render_eye_world_m"] == [0, 0, 0.8] for e in eyes), eyes[:1])
            self.assertEqual(server.request("/api/v1/tracking", "POST", body={"enabled": True})[0], 204)
            time.sleep(0.3)
            self.assertEqual(self.manifests(server, 0.4)[-1]["eye"]["source"], "trajectory")
            self.assertEqual(server.request("/api/v1/tracking", "POST", body={"enabled": "no"})[0], 400)
            # Playback and sound of the pack.
            self.assertEqual(server.request("/api/v1/playback?action=pause", "POST")[0], 204)
            time.sleep(0.3)
            held = {m["content"]["content_time_ns"] for m in self.manifests(server, 0.5)}
            self.assertEqual(len(held), 1, "T31 pause holds the pack's time")
            self.assertEqual(server.request("/api/v1/playback?action=play&volume_db=-20&mute=1", "POST")[0], 204)
            audio = server.wait_for(lambda: (lambda a: a if a["muted"] else None)(server.json("/api/v1/status")["playback"]["audio"]), 3)
            self.assertEqual((audio["volume_db"], audio["state"]), (-20, "running"))
        finally:
            self.assertEqual(server.stop()[0], 0)

    def test_t17_loop_on_again_after_the_end(self):
        """Loop off until the clip ends, then on: playback goes on into the next loop. window_lab's timeline is
        up to 1 ms longer than its video (SPEC 2.4); the held end once fell in that gap and waited for ever (M11)."""
        server = self.server("screens-one.json", "--scene", "window_lab")
        try:
            server.wait_for(lambda: (lambda s: s if s["scene"]["pack_id"] == "window_lab" and s.get("playback") else None)(server.json("/api/v1/status")), 20)
            self.assertEqual(server.request("/api/v1/playback?loop=0", "POST")[0], 204)
            ended = server.wait_for(lambda: (lambda p: p if p["ended"] else None)(server.json("/api/v1/status")["playback"]), 10)
            self.assertTrue(ended, "the clip ends with the loop off")
            self.assertEqual(server.request("/api/v1/playback?loop=1", "POST")[0], 204)
            going = server.wait_for(lambda: (lambda p: p if int(p["loop_index"]) >= 1 and not p["buffering"] else None)(
                server.json("/api/v1/status")["playback"]), 8)
            self.assertTrue(going, "T17 with the loop on again, playback goes on into the next loop")
        finally:
            self.assertEqual(server.stop()[0], 0)

    def test_t51_request_origin_checks(self):
        server = self.server("screens-one.json")
        try:
            before = server.json("/api/v1/metrics")["http"]
            self.assertEqual(self.activate(server, "still_lab", token=False)[0], 403, "T51 no token")
            self.assertEqual(self.activate(server, "still_lab", headers={"X-Madoverse-Token": "0" * 32})[0], 403, "T51 wrong token")
            self.assertEqual(self.activate(server, "still_lab", headers={"Origin": "http://example.com"})[0], 403, "T51 another origin")
            self.assertEqual(server.request("/api/v1/tracking", "POST", body={"enabled": False}, token=False)[0], 403)
            self.assertEqual(server.request("/api/v1/status", headers={"Host": "evil.example:80"})[0], 403, "T51 DNS rebinding (Host)")
            self.assertEqual(server.request("/control", headers={"Host": "attacker.test"})[0], 403, "the token page is not served to other hosts")
            time.sleep(0.5)
            status = server.json("/api/v1/status")
            self.assertEqual(status["scene"]["pack_id"], "foundation_lab", "T51 nothing was switched by the refused requests")
            self.assertTrue(status["tracking"]["enabled"])
            after = server.json("/api/v1/metrics")["http"]
            self.assertGreaterEqual(after["token_rejected"] - before["token_rejected"], 3)
            self.assertGreaterEqual(after["origin_rejected"] - before["origin_rejected"], 1)
            self.assertGreaterEqual(after["host_rejected"] - before["host_rejected"], 2)
            self.assertEqual(self.activate(server, "still_lab", headers={"Origin": f"http://127.0.0.1:{server.port}"})[0], 202,
                             "the page's own origin with its token is accepted")
            self.wait_scene(server, "still_lab")
            code, headers, _ = server.request("/api/v1/scenes")
            self.assertFalse(any(k.lower().startswith("access-control") for k in headers), "no CORS headers")
        finally:
            self.assertEqual(server.stop()[0], 0)

    def test_app_controls_api(self):
        """The app's own controls (docs/madoverse/app-ui.md): library thumbnails rendered once and cached,
        the next/previous scene, and the start-up alignment (camera mode only)."""
        cache = Path(self.directory) / "cache"
        self.env["XDG_CACHE_HOME"] = str(cache)
        server = self.server("screens-one.json")
        try:
            self.assertEqual(server.request("/api/v1/scenes/thumbnail?pack_id=nothing_here")[0], 404)
            self.assertEqual(server.request("/api/v1/scenes/thumbnail")[0], 400)
            broken = server.wait_for(lambda: (lambda r: r if r[0] != 202 else None)(server.request("/api/v1/scenes/thumbnail?pack_id=broken_lab")), 60)
            self.assertEqual(broken[0], 422, "a pack that cannot be rendered has no thumbnail (and the Window goes on)")
            got = server.wait_for(lambda: (lambda r: r if r[0] != 202 else None)(server.request("/api/v1/scenes/thumbnail?pack_id=still_lab&version=1")), 60)
            self.assertEqual((got[0], got[1].get("Content-Type")), (200, "image/jpeg"), got[2][:200])
            self.assertEqual(got[2][:2], b"\xff\xd8")
            self.assertEqual(len(list((cache / "madoverse" / "thumbnails").glob("still_lab-1-*.jpg"))), 1, "kept in the cache directory")
            self.assertEqual(server.request("/api/v1/scenes/thumbnail?pack_id=still_lab")[0], 200, "the second time from the cache")
            # Scene steps: refused without the token, one step through the library's usable scenes.
            self.assertEqual(server.request("/api/v1/scenes/step", "POST", body={"step": 1}, token=False)[0], 403)
            self.assertEqual(server.request("/api/v1/scenes/step", "POST", body={"step": 2})[0], 400)
            usable = [s["pack_id"] for s in server.json("/api/v1/scenes")["scenes"] if not s["problem"] and not s["builtin"]]
            self.assertEqual(self.activate(server, "still_lab")[0], 202)
            self.assertTrue(self.wait_scene(server, "still_lab"))
            after = usable[(usable.index("still_lab") + 1) % len(usable)]
            self.assertNotEqual(after, "broken_lab", "the library's order puts a loadable pack after still_lab")
            self.assertEqual(server.request("/api/v1/scenes/step", "POST", body={"step": 1})[0], 202)
            self.assertTrue(self.wait_scene(server, after), f"the next usable library scene after still_lab ({after})")
            self.assertEqual(server.request("/api/v1/alignment", "POST", body={"action": "restart"})[0], 409, "no alignment without the camera")
            # The processing view (the user, 2026-10-26): off at start, switched through the API with the token;
            # it shows in the window mode, here without the camera's picture (no camera in tests).
            view = server.json("/api/v1/status")["debug_view"]
            self.assertEqual(view, {"enabled": False, "available": True, "camera": False, "mode": "window"})
            self.assertEqual(server.request("/api/v1/debug-view", "POST", body={"enabled": True}, token=False)[0], 403)
            self.assertEqual(server.request("/api/v1/debug-view", "POST", body={"enabled": "yes"})[0], 400)
            self.assertEqual(server.request("/api/v1/debug-view", "POST", body={"enabled": True})[0], 204)
            self.assertTrue(server.wait_for(lambda: server.json("/api/v1/status")["debug_view"]["enabled"], 3))
            self.assertEqual(server.request("/api/v1/debug-view", "POST", body={"enabled": False})[0], 204)
            self.assertTrue(server.wait_for(lambda: not server.json("/api/v1/status")["debug_view"]["enabled"], 3))
            self.assertEqual(server.json("/api/v1/status")["alignment"]["start"], "off")
        finally:
            self.assertEqual(server.stop()[0], 0)

    def test_alignment_on_request(self):
        """startup_alignment "on_request" (ui-design-brief.md 4.4, S8): used but not started at start; true starts at once as
        before; a wrong value stops the Window. The alignment itself needs the camera (not opened here): its start rule is
        tested in madoverse-pack-test (alignmentStartsNow)."""
        for value, start in (("on_request", "on_request"), (True, "startup"), (False, "off")):
            server = self.server("screens-one.json", runtime=self.runtime(startup_alignment=value))
            try:
                alignment = server.json("/api/v1/status")["alignment"]
                self.assertEqual((alignment["enabled"], alignment["start"], alignment["active"]), (value is not False, start, False), value)
            finally:
                self.assertEqual(server.stop()[0], 0)
        with self.assertRaises(RuntimeError) as refused:
            self.server("screens-one.json", runtime=self.runtime(startup_alignment="later"))
        self.assertIn("startup_alignment", str(refused.exception))

    def test_startup_scene(self):
        server = self.server("screens-one.json")
        try:
            self.activate(server, "still_lab")
            self.wait_scene(server, "still_lab")
        finally:
            server.stop()
        server = self.server("screens-one.json")
        try:
            self.assertEqual(server.json("/api/v1/status")["scene"]["pack_id"], "still_lab", "the last used scene comes back")
            # Stop after the first cycle: under software rendering it compiles still_lab's shader
            # variants, seconds on a busy host (M12), and a stop waits for the cycle.
            server.wait_for(lambda: server.json("/api/v1/metrics")["render"]["cycles"] >= 1, 30)
        finally:
            server.stop()
        server = self.server("screens-one.json", runtime=self.runtime(startup_scene="none"))
        try:
            self.assertEqual(server.json("/api/v1/status")["scene"]["pack_id"], "foundation_lab")
        finally:
            server.stop()
        result = subprocess.run([str(BINARY), "--run", "--screens", str(small_screens("screens-one.json", self.directory)), "--library",
                                 str(self.library), "--scene", "nothing", "--frames", "2"], env=self.env, capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 5)
        self.assertIn("scene nothing", result.stderr)

    def test_processing_view_drawn_at_the_top_left(self):
        """--debug-view (the user, 2026-10-26): the window mode draws the processing view (here without a camera:
        the maps and the numbers) over the top left of the anchor surface, and nothing else changes."""
        screens = small_screens("screens-one.json", self.directory)
        layout = json.loads(Path(screens).read_text())["surfaces"][0]
        pictures = {}
        for name, extra in (("plain", []), ("view", ["--debug-view"])):
            out = Path(self.directory) / name
            subprocess.run([str(BINARY), "--run", "--screens", str(screens), "--library", str(self.library), "--scene", "still_lab", "--mode", "fixed",
                            "--eye", "0,0,0.8", "--paused", "--audio-backend", "none", "--frames", "45", "--output", str(out), "--output-png", *extra],
                           check=True, env=self.env, capture_output=True, timeout=120)
            pictures[name] = read_png(out / "A.png")
            status = json.loads((out / "status.json").read_text())
            self.assertEqual(status["debug_view"]["enabled"], name == "view")
        (w, h, c, plain), (_, _, _, view) = pictures["plain"], pictures["view"]
        aspect = math.dist(layout["bottom_left_m"], layout["bottom_right_m"]) / math.dist(layout["bottom_left_m"], layout["top_left_m"])
        iw, ih = 0.40, min(0.85, 0.40 * aspect * 600 / 960)
        def changed(x0, x1, y0, y1):
            total = same = 0
            for y in range(int(y0 * h) + 2, int(y1 * h) - 2, 3):
                for x in range(int(x0 * w) + 2, int(x1 * w) - 2, 3):
                    total += 1
                    p, q = plain[y][x * c:x * c + 3], view[y][x * c:x * c + 3]
                    same += max(abs(p[k] - q[k]) for k in range(3)) <= 2
            return 1 - same / total
        self.assertGreater(changed(0.012, 0.012 + iw, 0.11, 0.11 + ih), 0.5, "the view covers the top left")
        self.assertLess(changed(0.6, 1.0, 0.6, 1.0), 0.01, "the rest of the surface is unchanged")

    def test_f50_preview_matches_live(self):
        screens = small_screens("screens-l2.json", self.directory)
        live, preview = Path(self.directory) / "live", Path(self.directory) / "preview"
        eye = "0.05,-0.03,0.9"
        subprocess.run([str(BINARY), "--run", "--screens", str(screens), "--library", str(self.library), "--scene", "window_lab", "--mode", "fixed",
                        "--eye", eye, "--paused", "--audio-backend", "none", "--frames", "8", "--output", str(live), "--output-png"],
                       check=True, env=self.env, capture_output=True, timeout=120)
        result = subprocess.run([str(BINARY), "--render-preview", "--screens", str(screens), "--library", str(self.library), "--scene", "window_lab",
                                 "--eye", eye, "--time-ms", "0", "--output", str(preview)], env=self.env, capture_output=True, text=True, timeout=120)
        self.assertEqual(result.returncode, 0, result.stderr)
        report = json.loads((preview / "preview.json").read_text())
        self.assertEqual(report["asset_pts"]["timecode"]["frame_index"], "0")
        for surface in ("A", "B"):
            w1, h1, c1, a = read_png(live / f"{surface}.png")
            w2, h2, c2, b = read_png(preview / "eye0" / f"{surface}.png")
            self.assertEqual((w1, h1), (w2, h2))
            cell = max(8, round(h1 / 40))
            worst, compared = 0, 0
            for y in range(0, h1, 3):
                for x in range(0, w1, 3):
                    if y < 4 + cell + 2 and x > w1 - 4 - 17 * cell - 2:
                        continue  # the live set code (top right) is a diagnostic overlay the preview leaves out
                    for k in range(3):
                        worst = max(worst, abs(a[y][x * c1 + k] - b[y][x * c2 + k]))
                    compared += 1
            self.assertGreater(compared, 10000)
            self.assertLessEqual(worst, 1, f"F50/T45 preview equals the live image before JPEG on {surface} (largest difference {worst})")

    def test_t13_pack_eye_volume(self):
        """The pack's supported eye volume narrows the screens' range: outside it every surface
        keeps the last admitted eye and the state says outside_eyebox (SPEC 6.3)."""
        narrow = still_pack(self.library, "narrow_lab")
        manifest = json.loads((narrow / "manifest.json").read_text())
        manifest["supported_eye_volume"] = {"min_m": [-0.05, -0.15, 0.6], "max_m": [0.05, 0.15, 1.2]}
        (narrow / "manifest.json").write_text(json.dumps(manifest))
        for eye, inside in (("0.02,0,0.9", True), ("0.15,0,0.9", False)):
            server = self.server("screens-one.json", "--scene", "narrow_lab", "--mode", "fixed", "--eye", eye)
            try:
                status = server.wait_for(lambda: (lambda s: s if s["eye"]["state"] != "unacquired" else None)(server.json("/api/v1/status")), 5)
                if inside:
                    self.assertNotEqual(status["eye"]["state"], "outside_eyebox")
                    self.assertEqual(status["eye"]["render_eye_world_m"], [0.02, 0, 0.9])
                else:
                    self.assertEqual(status["eye"]["state"], "outside_eyebox", "T13 the material's volume applies")
                    self.assertEqual(status["eye"]["render_eye_world_m"], [0, 0, 0.8], "the reference eye is held, not a per-surface eye")
                self.assertEqual(status["scene"]["supported_eye_volume"]["max_m"], [0.05, 0.15, 1.2])
            finally:
                server.stop()
        shutil.rmtree(narrow.parent)

    def test_t29_pack_record_and_replay(self):
        screens = small_screens("screens-l2.json", self.directory)
        first, second, record = (Path(self.directory) / name for name in ("first", "second", "record"))
        run = [str(BINARY), "--run", "--screens", str(screens), "--library", str(self.library), "--scene", "window_lab", "--audio-backend", "none"]
        subprocess.run(run + ["--frames", "60", "--output", str(first), "--record", str(record)], check=True, env=self.env, capture_output=True,
                       timeout=120)
        subprocess.run(run + ["--mode", "replay", "--replay", str(record / "render-eye.csv"), "--media-replay", str(record / "media.csv"), "--frames",
                              "60", "--output", str(second)], check=True, env=self.env, capture_output=True, timeout=120)

        def by_cycle(path):
            out = {}
            for line in (path / "manifests.jsonl").read_text().splitlines():
                m = json.loads(line)
                out.setdefault(m["eye"]["cycle"], m)
            return out

        a, b = by_cycle(first), by_cycle(second)
        common = set(a) & set(b)
        # Software rendering skips some cycles (GPU busy) in either run; the matched ones must agree.
        self.assertGreater(len(common), 10)
        mismatches = [c for c in common if a[c]["content"]["pack_id"] != b[c]["content"]["pack_id"] or
                      a[c]["content"]["pack_version"] != b[c]["content"]["pack_version"] or
                      a[c]["content"]["content_time_ns"] != b[c]["content"]["content_time_ns"] or
                      a[c]["content"]["asset_pts"] != b[c]["content"]["asset_pts"] or
                      a[c]["eye"]["render_eye_world_m"] != b[c]["eye"]["render_eye_world_m"]]
        self.assertEqual(mismatches, [], "T29 pack, version, material time and PTS vector reproduced")

    def test_schema_matches_window_lab(self):
        """The JSON Schema Studio will use describes what the Window reads: every key of
        window_lab is declared and every required key is present (a guard, not a schema validator)."""
        schema = json.loads((ROOT / "schemas" / "manifest-v2.schema.json").read_text())
        manifest = json.loads((self.library / "window_lab" / "1" / "manifest.json").read_text())
        self.assertTrue(set(manifest) <= set(schema["properties"]), set(manifest) - set(schema["properties"]))
        self.assertTrue(set(schema["required"]) <= set(manifest))
        for asset in manifest["assets"]:
            self.assertTrue(set(asset) <= set(schema["$defs"]["asset"]["properties"]), asset)
        for node in manifest["nodes"]:
            self.assertTrue(set(node) <= set(schema["$defs"]["node"]["properties"]), node)
        self.assertEqual(schema["properties"]["representation"]["enum"], ["planar_video", "panorama_video", "layered_scene_video", "world_scene"])

    def test_validate_pack_cli(self):
        screens = str(SAMPLES / "screens-l2.json")
        ok = subprocess.run([str(BINARY), "--validate-pack", str(self.library / "window_lab" / "1"), "--screens", screens], env=self.env,
                            capture_output=True, text=True, timeout=300)
        report = json.loads(ok.stdout)
        self.assertEqual(ok.returncode, 0, report)
        self.assertEqual(report["coverage_totals"], {"holes_px": 0, "layer_edge_px": 0, "back_face_px": 0}, "T20 window_lab from P15")
        self.assertEqual(len(report["coverage"]), 15 * 2)
        broken = subprocess.run([str(BINARY), "--validate-pack", str(self.library / "broken_lab" / "1"), "--screens", screens], env=self.env,
                                capture_output=True, text=True, timeout=120)
        self.assertEqual(broken.returncode, 2)
        self.assertIn("missing file post.png", broken.stdout)
        front = still_pack(Path(self.directory) / "lib2", "front_lab", in_front=True)
        result = subprocess.run([str(BINARY), "--validate-pack", str(front), "--screens", screens], env=self.env, capture_output=True, text=True,
                                timeout=120)
        self.assertEqual(result.returncode, 2)
        self.assertIn("in front of surface A", result.stdout)


if __name__ == "__main__":
    unittest.main(verbosity=2)
