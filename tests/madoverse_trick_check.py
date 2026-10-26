#!/usr/bin/env python3
"""The trick-art game's pack check and clear effects through madoverse-window (M15, SPEC 6.5, 6.7, 6.8, 6.10; T63).

- --validate-pack checks the game of the stereo island from build/madoverse-make-island (manifest v4):
  every figure passes (a)-(e) with screens-stereo.json, and the pack fails (exit 2) with a piece that is
  not a node, a viewpoint the phone cannot reach, two figures whose ranges overlap, or an effect a clear
  cannot start (a glow without a cue, an unknown sound).
  The island's own game (2026-10-26: a glow and a chime for every figure, the island changes and a hidden
  fourth figure) passes as it is.
- A glow of motion.json with a cue on a figure's pieces (trick.json effect.motion_ids): --render-preview
  --cue ID@TIME_NS lights the pieces from the cue's motion time on, gives the same picture for the same
  time and cues, and the picture without the cue before the cue and after the glow.
- The schemas describe the new keys (motion.json glow, sound.json cues).

Packs and pictures go to private directories with a private XDG_STATE_HOME; no window, camera, browser or
network. The pictures are compared, not judged: how the glow looks is the user's (not_run)."""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from madoverse_island_check import validate  # noqa: E402
from madoverse_scene_app_check import read_png  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "build" / "madoverse-make-island"
WINDOW = ROOT / "build" / "madoverse-window"
SCREENS = ROOT / "config" / "sample" / "madoverse" / "screens-stereo.json"
GLOW = {"id": "drop_glow", "type": "glow", "colour": [1.0, 0.85, 0.45], "strength": 0.8, "cue": {"duration_s": 3, "fade_in_s": 0.2, "fade_out_s": 1}}


class Trick(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = Path(tempfile.mkdtemp(prefix="madoverse-trick-"))
        cls.env = dict(os.environ, XDG_STATE_HOME=str(cls.directory / "state"))
        cls.island = cls.directory / "island"
        run = subprocess.run([str(TOOL), "--screens", str(SCREENS), "--output", str(cls.island)], capture_output=True, text=True, env=cls.env, timeout=300)
        assert run.returncode == 0, run.stderr[-3000:]
        # Smaller pictures for the previews (the geometry is the sample's).
        screens = json.loads(SCREENS.read_text())
        for s in screens["surfaces"]:
            s["output_size_px"] = [240, 240]
        cls.small = cls.directory / "screens-small.json"
        cls.small.write_text(json.dumps(screens))

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.directory, ignore_errors=True)

    def variant(self, name, change):
        """A copy of the island with trick.json, motion.json and sound.json changed by change(trick, motion, manifest)."""
        pack = self.directory / name
        shutil.rmtree(pack, ignore_errors=True)
        shutil.copytree(self.island, pack)
        trick = json.loads((pack / "trick.json").read_text())
        motion = json.loads((pack / "motion.json").read_text())
        manifest = json.loads((pack / "manifest.json").read_text())
        change(trick, motion, manifest)
        (pack / "trick.json").write_text(json.dumps(trick, ensure_ascii=False))
        (pack / "motion.json").write_text(json.dumps(motion))
        (pack / "manifest.json").write_text(json.dumps(manifest, ensure_ascii=False))
        return pack

    def validate_pack(self, pack, expect):
        run = subprocess.run([str(WINDOW), "--validate-pack", str(pack), "--screens", str(SCREENS)], capture_output=True, text=True, env=self.env, timeout=600)
        self.assertEqual(run.returncode, expect, run.stdout[-3000:] + run.stderr[-2000:])
        return json.loads(run.stdout)

    def with_glow(self, trick, motion, manifest):
        # The test's own glow in place of the island's (a steady one), and the drop's effect that glow only.
        drop = trick["figures"][0]
        motion["effects"] = [e for e in motion["effects"] if e["id"] != "drop_glow"] + [dict(GLOW, nodes=drop["pieces"])]
        drop["effect"] = {"motion_ids": ["drop_glow"], "sound_ids": []}

    def test_validate_pack_checks_the_game(self):
        report = self.validate_pack(self.island, 0)
        game = report["game"]
        self.assertTrue(game["has_game"] and game["pass"] and game["geometry"] == "checked", game)
        self.assertEqual([f["id"] for f in game["figures"]], ["drop", "star", "key", "heart"])
        for f in game["figures"]:
            self.assertTrue(f["pass"] and f["off_overlap_max"] < 0.5, f)
        self.assertEqual(sorted(f["surface"] for f in game["figures"]), ["A", "A", "B", "C"], "the hidden heart through the next screen in turn")
        without = subprocess.run([str(WINDOW), "--validate-pack", str(self.island)], capture_output=True, text=True, env=self.env, timeout=600)
        self.assertEqual(without.returncode, 0, without.stdout[-2000:])
        self.assertEqual(json.loads(without.stdout)["game"]["geometry"], "not_run", "without --screens the geometry is not_run")

    def test_validate_pack_refuses_a_broken_game(self):
        def missing(trick, motion, manifest):
            trick["figures"][0]["pieces"].append("no_such_rock")

        def unreachable(trick, motion, manifest):
            # The viewpoint range pulled to the figure's centre: inside the box, out of the phone's reach.
            trick["figures"][1]["distance_m"] = [0.02, 0.04]

        def twin(trick, motion, manifest):
            # Without the key's island changes (one figure only may open or close a node).
            copy = dict(trick["figures"][2], id="key_twin", effect={"motion_ids": ["key_glow"], "sound_ids": ["chime"]})
            trick["figures"].append(copy)

        def uncued(trick, motion, manifest):
            self.with_glow(trick, motion, manifest)
            del motion["effects"][-1]["cue"]

        def no_sound(trick, motion, manifest):
            self.with_glow(trick, motion, manifest)
            trick["figures"][0]["effect"]["sound_ids"] = ["no_such_cue"]

        for name, change, text in [("missing", missing, "(a) piece no_such_rock"), ("unreachable", unreachable, "(c)"), ("twin", twin, "(e)"),
                                   ("uncued", uncued, "must be a glow with a cue"), ("no_sound", no_sound, "is not a cue of sound.json")]:
            with self.subTest(name):
                report = self.validate_pack(self.variant(name, change), 2)
                messages = [i["message"] for i in report["game"]["issues"] if i["severity"] == "error"]
                self.assertFalse(report["pass"] or report["game"]["pass"])
                self.assertTrue(any(text in m for m in messages), messages)

    def render(self, pack, eye, time_ns, cues, name):
        out = self.directory / "previews" / name
        args = [str(WINDOW), "--render-preview", "--screens", str(self.small), "--pack", str(pack), "--output", str(out), "--eye", ",".join(map(str, eye)),
                "--time-ns", str(time_ns)]
        for cue in cues:
            args += ["--cue", cue]
        run = subprocess.run(args, capture_output=True, text=True, env=self.env, timeout=300)
        self.assertEqual(run.returncode, 0, run.stdout[-2000:] + run.stderr[-2000:])
        return {p.stem: p.read_bytes() for p in sorted((out / "eye0").glob("*.png"))}

    def test_glow_starts_at_its_cue(self):
        pack = self.variant("glow", self.with_glow)
        self.validate_pack(pack, 0)
        drop = json.loads((pack / "trick.json").read_text())["figures"][0]
        middle = sum(drop["distance_m"]) / 2
        eye = [c + v * middle for c, v in zip(drop["center_m"], drop["view_direction"])]
        t = 10_000_000_000
        plain = self.render(pack, eye, t, [], "plain")
        lit = self.render(pack, eye, t, [f"drop_glow@{t - 1_000_000_000}"], "lit")
        again = self.render(pack, eye, t, [f"drop_glow@{t - 1_000_000_000}"], "again")
        later = self.render(pack, eye, t, [f"drop_glow@{t + 1_000_000_000}"], "later")
        over = self.render(pack, eye, t, [f"drop_glow@{t - 5_000_000_000}"], "over")
        other = self.render(pack, eye, t, [f"clouds@{t - 1_000_000_000}", f"nothing@{t - 1_000_000_000}"], "other")
        self.assertIn("A", plain)
        self.assertEqual(lit, again, "the same time and cues: the same pictures on every surface")
        self.assertEqual(later, plain, "a cue after the time has not started")
        self.assertEqual(over, plain, "after duration_s the glow is over")
        self.assertEqual(other, plain, "cues of effects without a cue, and unknown ids, change nothing")
        self.assertNotEqual(lit["A"], plain["A"], "the drop's pieces glow on surface A")
        # Only brighter, and in the glow's colour: more red than blue added.
        files = {}
        for name in ("plain", "lit"):
            files[name] = read_png(self.directory / "previews" / name / "eye0" / "A.png")
        w, h, c, a = files["plain"]
        _, _, c2, b = files["lit"]
        added = [0.0, 0.0, 0.0]
        darker = changed = 0
        for y in range(h):
            for x in range(w):
                d = [b[y][x * c2 + k] - a[y][x * c + k] for k in range(3)]
                if any(d):
                    changed += 1
                    darker += any(v < 0 for v in d)
                    for k in range(3):
                        added[k] += d[k]
        self.assertGreater(changed, 50, "a visible area glows")
        self.assertEqual(darker, 0, "a glow only adds light")
        self.assertGreater(added[0], added[2], "in its warm colour")

    def test_schemas_describe_the_cues(self):
        motion_schema = json.loads((ROOT / "schemas" / "motion.schema.json").read_text())
        by_type = {e["properties"]["type"]["const"]: e for e in motion_schema["properties"]["effects"]["items"]["oneOf"]}
        glow = by_type["glow"]
        self.assertEqual(set(glow["properties"]), {"id", "type", "enabled", "nodes", "colour", "strength", "pulse_hz", "cue"})
        self.assertEqual(validate(dict(GLOW, nodes=["drop_01"]), glow, motion_schema), [])
        self.assertNotEqual(validate(dict(GLOW, nodes=[]), glow, motion_schema), [])
        self.assertNotEqual(validate(dict(GLOW, nodes=["a"], cue={"duration_s": 1, "loop": True}), glow, motion_schema), [])
        for name, entry in by_type.items():
            if name != "glow":
                self.assertNotIn("cue", entry["properties"], f"only glow takes a cue ({name})")
        sound_schema = json.loads((ROOT / "schemas" / "sound.schema.json").read_text())
        good = {"schema_version": 1, "seed": 3, "cues": [{"id": "chime", "asset_ids": ["chime"], "azimuth_deg": 10, "gain_db": -8, "delay_s": 0.1}]}
        self.assertEqual(validate(good, sound_schema, sound_schema), [])
        bad = {"schema_version": 1, "cues": [{"id": "chime", "asset_ids": ["chime"], "interval_s": [1, 2]}]}
        self.assertNotEqual(validate(bad, sound_schema, sound_schema), [])
        trick_schema = json.loads((ROOT / "schemas" / "trick.schema.json").read_text())
        trick = json.loads((self.island / "trick.json").read_text())
        trick["figures"][0]["effect"] = {"motion_ids": ["drop_glow"], "sound_ids": ["chime"]}
        self.assertEqual(validate(trick, trick_schema, trick_schema), [])


if __name__ == "__main__":
    unittest.main(verbosity=2)
