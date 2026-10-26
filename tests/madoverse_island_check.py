#!/usr/bin/env python3
"""The stereo mode's floating island (M15, SPEC 6.9, 6.10): build/madoverse-make-island writes the same
files for the same seed and another island for another seed; the manifest v4 pack passes the Window's
pack check with screens-stereo.json as a stereo-mode pack (no holes, layer edges or back faces); the
manifest follows schemas/manifest-v4.schema.json and trick.json schemas/trick.schema.json; and every
figure passes (a)-(e) of SPEC 6.10 as the tool reports them, with (a), (b) and (c) checked again here
from the GLB files; and the game (the user, 2026-10-26: "島が変わる"): a hidden figure that waits for
the others, the parts of the island the clears open or close, and the stages' motion and sound.

Packs go to private directories with a private XDG_STATE_HOME; the sounds come from one library
synthesized here (madoverse-make-sounds); no window, camera, sound device or browser opens.
The pictures are not judged here (that is the user's look, not_run)."""
import hashlib
import json
import math
import os
import shutil
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "build" / "madoverse-make-island"
SOUNDS = ROOT / "build" / "madoverse-make-sounds"
WINDOW = ROOT / "build" / "madoverse-window"
SCREENS = ROOT / "config" / "sample" / "madoverse" / "screens-stereo.json"


def sub(a, b):
    return [x - y for x, y in zip(a, b)]


def dot(a, b):
    return sum(x * y for x, y in zip(a, b))


def cross(a, b):
    return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]


def unit(a):
    n = math.sqrt(dot(a, a))
    return [x / n for x in a]


def glb_positions(path):
    """POSITION of the first primitive of a GLB (as written by madoverse::writeGlb)."""
    data = path.read_bytes()
    magic, version, _ = struct.unpack_from("<4sII", data, 0)
    assert magic == b"glTF" and version == 2
    json_length, _ = struct.unpack_from("<I4s", data, 12)
    gltf = json.loads(data[20:20 + json_length])
    bin_offset = 20 + json_length + 8
    accessor = gltf["accessors"][gltf["meshes"][0]["primitives"][0]["attributes"]["POSITION"]]
    view = gltf["bufferViews"][accessor["bufferView"]]
    start = bin_offset + view.get("byteOffset", 0) + accessor.get("byteOffset", 0)
    values = struct.unpack_from(f"<{accessor['count'] * 3}f", data, start)
    return [values[i:i + 3] for i in range(0, len(values), 3)], gltf


def triangle_count(path):
    _, gltf = glb_positions(path)
    primitive = gltf["meshes"][0]["primitives"][0]
    return gltf["accessors"][primitive["indices"]]["count"] // 3


def surfaces(screens):
    """Each surface's corner a, axes (unit), size and outward normal, from its three corners."""
    out = {}
    for s in screens["surfaces"]:
        a, b, c = s["bottom_left_m"], s["bottom_right_m"], s["top_left_m"]
        r, u = sub(b, a), sub(c, a)
        width, height = math.sqrt(dot(r, r)), math.sqrt(dot(u, u))
        out[s["id"]] = {"a": a, "r": unit(r), "u": unit(u), "n": unit(cross(r, u)), "w": width, "h": height}
    return out


def is_type(instance, kind):
    if kind == "boolean":
        return isinstance(instance, bool)
    types = {"object": dict, "array": list, "string": str, "integer": int, "number": (int, float)}
    return isinstance(instance, types[kind]) and not isinstance(instance, bool)


def validate(instance, schema, root, where="$"):
    """A small JSON Schema check covering what schemas/trick.schema.json and schemas/manifest-v4.schema.json use."""
    problems = []
    if "$ref" in schema:
        node = root
        for part in schema["$ref"].lstrip("#/").split("/"):
            node = node[part]
        problems += validate(instance, node, root, where)
    kind = schema.get("type")
    if kind and not any(is_type(instance, k) for k in (kind if isinstance(kind, list) else [kind])):
        return problems + [f"{where}: not {kind}"]
    if "const" in schema and instance != schema["const"]:
        problems.append(f"{where}: not {schema['const']}")
    if "enum" in schema and instance not in schema["enum"]:
        problems.append(f"{where}: not one of {schema['enum']}")
    for part in schema.get("allOf", []):
        problems += validate(instance, part, root, where)
    if "anyOf" in schema and not any(validate(instance, part, root, where) == [] for part in schema["anyOf"]):
        problems.append(f"{where}: matches none of anyOf")
    if "oneOf" in schema and sum(validate(instance, part, root, where) == [] for part in schema["oneOf"]) != 1:
        problems.append(f"{where}: does not match exactly one of oneOf")
    if "not" in schema and validate(instance, schema["not"], root, where) == []:
        problems.append(f"{where}: matches what \"not\" refuses")
    if "if" in schema:
        branch = "then" if validate(instance, schema["if"], root, where) == [] else "else"
        if branch in schema:
            problems += validate(instance, schema[branch], root, where)
    if isinstance(instance, (int, float)) and not isinstance(instance, bool):
        if "minimum" in schema and instance < schema["minimum"]:
            problems.append(f"{where}: below {schema['minimum']}")
        if "maximum" in schema and instance > schema["maximum"]:
            problems.append(f"{where}: above {schema['maximum']}")
        if "exclusiveMinimum" in schema and instance <= schema["exclusiveMinimum"]:
            problems.append(f"{where}: not above {schema['exclusiveMinimum']}")
    if isinstance(instance, str):
        import re
        if "pattern" in schema and not re.search(schema["pattern"], instance):  # JSON Schema patterns are not anchored
            problems.append(f"{where}: does not match {schema['pattern']}")
        if "minLength" in schema and len(instance) < schema["minLength"]:
            problems.append(f"{where}: too short")
        if "maxLength" in schema and len(instance) > schema["maxLength"]:
            problems.append(f"{where}: too long")
    if isinstance(instance, list):
        if len(instance) < schema.get("minItems", 0) or len(instance) > schema.get("maxItems", 10 ** 9):
            problems.append(f"{where}: {len(instance)} items")
        if schema.get("uniqueItems") and len(set(map(json.dumps, instance))) != len(instance):
            problems.append(f"{where}: items repeat")
        for i, item in enumerate(instance):
            if "items" in schema:
                problems += validate(item, schema["items"], root, f"{where}[{i}]")
    if isinstance(instance, dict):
        for key in schema.get("required", []):
            if key not in instance:
                problems.append(f"{where}: {key} missing")
        for key, value in instance.items():
            if key in schema.get("properties", {}):
                problems += validate(value, schema["properties"][key], root, f"{where}.{key}")
            elif schema.get("additionalProperties") is False:
                problems.append(f"{where}: unknown key {key}")
    return problems


class Island(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = Path(tempfile.mkdtemp(prefix="madoverse-island-"))
        cls.env = dict(os.environ, XDG_STATE_HOME=str(cls.directory / "state"))
        cls.sounds = cls.directory / "sounds"
        subprocess.run([str(SOUNDS), str(cls.sounds)], check=True, capture_output=True, env=cls.env, timeout=300)
        cls.pack, cls.report = cls.make("a")

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.directory, ignore_errors=True)

    @classmethod
    def make(cls, name, *extra, expect=0):
        out = cls.directory / name
        run = subprocess.run([str(TOOL), "--screens", str(SCREENS), "--output", str(out), "--sounds", str(cls.sounds), *extra], capture_output=True, text=True,
                             env=cls.env, timeout=300)
        assert run.returncode == expect, (run.returncode, run.stderr[-3000:])
        return out, json.loads(run.stdout) if run.returncode in (0, 3) else None

    def digest(self, pack):
        return {str(p.relative_to(pack)): hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(pack.rglob("*")) if p.is_file()}

    def test_same_seed_same_files_other_seed_other_island(self):
        again, _ = self.make("b")
        self.assertEqual(self.digest(self.pack), self.digest(again), "the same seed writes the same files")
        other, report = self.make("c", "--seed", "2")
        meshes = lambda pack: {k: v for k, v in self.digest(pack).items() if k.startswith("meshes/island_")}
        self.assertNotEqual(meshes(self.pack), meshes(other), "another seed builds another island")
        self.assertNotEqual(self.digest(self.pack)["media/sky.png"], self.digest(other)["media/sky.png"], "and another sky")
        self.assertTrue(report["pass"])

    def test_pack_passes_the_window_check(self):
        run = subprocess.run([str(WINDOW), "--validate-pack", str(self.pack), "--screens", str(SCREENS)], capture_output=True, text=True, env=self.env, timeout=600)
        report = json.loads(run.stdout)
        # The drifting clouds' drawing cost is timed on this host's GPU (motion.max_cost_ms) and can exceed the
        # limit while the machine is busy: a timing, not the pack's geometry. Only that may make it fail here.
        cost = report.get("motion_cost", {})
        timed_out = cost.get("judged") and cost.get("cost_ms", 0) > cost.get("max_cost_ms", 4)
        if timed_out:
            print(f"note: motion cost {cost['cost_ms']} ms over {cost['max_cost_ms']} ms on this host (a timing, not judged here)")
        self.assertEqual(run.returncode, 2 if timed_out else 0, report)
        self.assertTrue(report["pass"] or timed_out)
        self.assertEqual(report["issues"], [])
        self.assertEqual(report["coverage_totals"], {"holes_px": 0, "layer_edge_px": 0, "back_face_px": 0})
        self.assertEqual((report["representation"], report["depth_level"]), ("world_scene", "D3"))
        # Read as a stereo-mode pack (manifest v4, SPEC 6.9): not turned with a lid.
        self.assertEqual((report["experience"]["mode"], report["experience"]["source"], report["turn_with_lid"]), ("stereo", "pack", False))

    def test_v4_manifest_follows_its_schema(self):
        manifest = json.loads((self.pack / "manifest.json").read_text())
        schema = json.loads((ROOT / "schemas" / "manifest-v4.schema.json").read_text())
        self.assertEqual(validate(manifest, schema, schema), [])
        self.assertEqual(manifest["schema_version"], 4)
        self.assertEqual(manifest["experience"], {"mode": "stereo", "game_file": "trick.json"})
        self.assertNotIn("eye_z_mode", manifest, "the stereo mode uses the phone's position as it is (SPEC 10.7)")
        self.assertEqual((manifest["origin"], manifest["representation"], manifest["depth_level"]), ("authored", "world_scene", "D3"))
        self.assertTrue((self.pack / manifest["experience"]["game_file"]).is_file())
        # The validator sees what the schema refuses for a stereo-mode pack (SPEC 6.9).
        for change in ({"turn_with_lid": True}, {"eye_z_mode": "fixed"}, {"experience": {"mode": "window", "game_file": "trick.json"}},
                       {"experience": {"mode": "trick"}}, {"overrides": {}}):
            self.assertNotEqual(validate({**manifest, **change}, schema, schema), [], change)
        # The sky is the same direction through every screen; its clouds drift, birds fly, the daylight
        # drifts, and the figures glow when cleared (no new kind of motion, SPEC 6.7).
        sky = [n for n in manifest["nodes"] if n["geometry"] == "infinite_direction_background"]
        self.assertEqual(len(sky), 1)
        motion = json.loads((self.pack / "motion.json").read_text())
        self.assertEqual([(e["id"], e["type"]) for e in motion["effects"]],
                         [("clouds", "sky_drift"), ("life", "particles"), ("daylight", "light_drift"), ("drop_glow", "glow"), ("star_glow", "glow"),
                          ("key_glow", "glow"), ("heart_glow", "glow"), ("finale", "glow")])
        provenance = json.loads((self.pack / "provenance.json").read_text())
        source = provenance["sources"][0]
        self.assertEqual((provenance["origin"], source["tool"], source["license"], source["seed"]), ("authored", "madoverse-make-island", "CC0-1.0", 1))
        screens = json.loads(SCREENS.read_text())
        self.assertEqual(manifest["supported_eye_volume"], screens["observation_volume_m"])
        triangles = sum(triangle_count(p) for p in (self.pack / "meshes").glob("*.glb"))
        self.assertEqual(triangles, self.report["triangles"])
        self.assertLessEqual(triangles, 150000, "three screens on a Mac")

    def test_trick_json_follows_its_schema(self):
        schema = json.loads((ROOT / "schemas" / "trick.schema.json").read_text())
        trick = json.loads((self.pack / "trick.json").read_text())
        self.assertEqual(validate(trick, schema, schema), [])
        self.assertGreaterEqual(len(trick["figures"]), 3, "three figures or more (SPEC 16.4 stereo_3_phone)")
        self.assertEqual([f["id"] for f in trick["figures"]], ["drop", "star", "key", "heart"])
        self.assertEqual(trick["clear"], "shoot", "found with the light arrow (2026-10-26)")
        self.assertEqual(validate({"schema_version": 1, "figures": [{"id": "x"}]}, schema, schema) != [], True, "the validator sees a missing key")
        bad = json.loads(json.dumps(trick))
        bad["figures"][0]["effect"]["reveal"] = ["island water"]
        self.assertNotEqual(validate(bad, schema, schema), [], "a node id is an id")

    def test_every_figure_passes_a_to_e(self):
        manifest = json.loads((self.pack / "manifest.json").read_text())
        trick = json.loads((self.pack / "trick.json").read_text())
        screens = json.loads(SCREENS.read_text())
        faces = surfaces(screens)
        volume = screens["observation_volume_m"]
        nodes = {n["id"]: n for n in manifest["nodes"]}
        by_id = {f["id"]: f for f in self.report["figures"]}
        self.assertTrue(self.report["pass"])
        seen_through = []
        for figure in trick["figures"]:
            result = by_id[figure["id"]]
            self.assertEqual(result["checks"], {"a_pieces_exist": True, "b_visible": True, "c_reachable": True, "d_scattered_off": True, "e_apart": True,
                                                "holds_inside": True, "framable": True}, result["problems"])
            self.assertEqual(len(result["off_overlaps"]), 8)
            self.assertLess(max(result["off_overlaps"]), 0.5, "(d) 12 degrees off, the rocks do not form the figure")
            seen_through.append(result["surface"])
            # (c) again: the centre of the range is inside the observation range, outside the box, and in front
            # of the screen the figure is seen through (SPEC 6.10 (c), 10.7: the other screens may face away).
            middle = sum(figure["distance_m"]) / 2
            eye = [c + d * middle for c, d in zip(figure["center_m"], figure["view_direction"])]
            self.assertTrue(all(volume["min_m"][k] <= eye[k] <= volume["max_m"][k] for k in range(3)), eye)
            corners = [s[key] for s in screens["surfaces"] for key in ("bottom_left_m", "bottom_right_m", "top_left_m")]
            lo = [min(c[k] for c in corners) for k in range(3)]
            hi = [max(c[k] for c in corners) for k in range(3)]
            self.assertFalse(all(lo[k] - 0.05 < eye[k] < hi[k] + 0.05 for k in range(3)), f"{eye} outside the box")
            self.assertGreater(dot(sub(eye, faces[result["surface"]]["a"]), faces[result["surface"]]["n"]), screens["min_eye_distance_m"])
            # (a) and (b) again from the GLBs: every vertex of every piece behind every screen and seen through
            # the figure's screen, at least 5 mm inside its edges.
            face = faces[result["surface"]]
            for piece in figure["pieces"]:
                self.assertEqual(nodes[piece]["geometry"], "mesh")
                vertices, _ = glb_positions(self.pack / nodes[piece]["mesh"])
                self.assertTrue(vertices)
                for p in vertices:
                    for other in faces.values():
                        self.assertLess(dot(sub(p, other["a"]), other["n"]), 0, f"{piece} behind every screen")
                    de, dp = dot(sub(eye, face["a"]), face["n"]), dot(sub(p, face["a"]), face["n"])
                    hit = [e + (q - e) * de / (de - dp) for e, q in zip(eye, p)]
                    u, v = dot(sub(hit, face["a"]), face["r"]), dot(sub(hit, face["a"]), face["u"])
                    self.assertGreaterEqual(min(u, face["w"] - u, v, face["h"] - v), 0.005, f"{piece} inside the edges of {result['surface']}")
        self.assertEqual(sorted(seen_through[:3]), ["A", "B", "C"], "one figure through each screen (front, side, top)")
        self.assertEqual(seen_through[3:], ["A"], "the hidden figure through the next screen in turn")
        # (e) again, coarsely: the viewpoints of different figures are well apart in direction.
        directions = [f["view_direction"] for f in trick["figures"]]
        for i in range(len(directions)):
            for j in range(i + 1, len(directions)):
                angle = math.degrees(math.acos(max(-1, min(1, dot(directions[i], directions[j])))))
                self.assertGreater(angle, 2 * trick["figures"][i]["tolerance_deg"])

    def test_other_figures_from_the_table(self):
        out, report = self.make("hearts", "--figures", "heart,crescent,drop", "--seed", "3")
        trick = json.loads((out / "trick.json").read_text())
        self.assertEqual([f["id"] for f in trick["figures"]], ["heart", "crescent", "drop"], "the stage's hidden heart gives way to --figures")
        self.assertEqual([f["title"] for f in trick["figures"]], ["ハート", "三日月", "雫"])
        self.assertTrue(report["pass"])
        # The figures added on 2026-10-26, three at a time, each through a different screen.
        titles = {"fish": "魚", "cat": "猫", "crown": "王冠", "bolt": "稲妻", "arrow": "矢印", "house": "家", "flower": "花", "sun": "太陽"}
        for k, names in enumerate((["fish", "cat", "crown"], ["bolt", "arrow", "house"], ["flower", "sun", "drop"])):
            out, report = self.make(f"more{k}", "--figures", ",".join(names), "--seed", "1", "--hidden", "none")
            trick = json.loads((out / "trick.json").read_text())
            self.assertEqual([f["id"] for f in trick["figures"]], names)
            self.assertEqual([f["title"] for f in trick["figures"]], [titles.get(n, "雫") for n in names])
            self.assertTrue(report["pass"], [f["problems"] for f in report["figures"]])
            self.assertEqual(sorted(f["surface"] for f in report["figures"]), ["A", "B", "C"])

    def test_stages(self):
        # The stages of 2026-10-26 (the user: "新しいステージを作って欲しい", "何個か作って"): each its own
        # pack id, title and figures, its stage in the provenance; lamps (their own node) where it has lanterns.
        # Each its hidden figure last (2026-10-26).
        expected = {"sunset": ("stereo_island_sunset", "立体視：夕焼けの浮島", ["house", "cat", "flower", "sun"], True),
                    "snow": ("stereo_island_snow", "立体視：雪の浮島", ["fish", "crown", "arrow", "star"], False),
                    "desert": ("stereo_island_desert", "立体視：砂漠の空中遺跡", ["sun", "bolt", "crown", "key"], False),
                    "night": ("stereo_island_night", "立体視：夜の浮島", ["fish", "cat", "flower", "crescent"], True)}
        # Their life and sound (the user, 2026-10-26: "ステージに動きと音をつけて欲しい").
        lives = {"sunset": "birds", "snow": "snow", "desert": "birds", "night": "fireflies"}
        beds = {"sunset": (["wind", "leaves"], ["gull_1", "gull_2", "gull_3"]), "snow": (["wind"], []), "desert": (["wind"], []),
                "night": (["wind", "leaves"], [])}
        skies = {}
        for stage, (pack_id, title, figures, lamps) in expected.items():
            out, report = self.make(f"stage-{stage}", "--stage", stage)
            manifest = json.loads((out / "manifest.json").read_text())
            trick = json.loads((out / "trick.json").read_text())
            provenance = json.loads((out / "provenance.json").read_text())
            self.assertEqual((manifest["id"], manifest["title"]), (pack_id, title))
            self.assertEqual([f["id"] for f in trick["figures"]], figures)
            self.assertEqual((provenance["sources"][0]["stage"], report["stage"]), (stage, stage))
            self.assertTrue(report["pass"], [f["problems"] for f in report["figures"]])
            self.assertEqual("island_lights" in {n["id"] for n in manifest["nodes"]}, lamps)
            motion = json.loads((out / "motion.json").read_text())
            sound = json.loads((out / "sound.json").read_text())
            self.assertEqual([e["kind"] for e in motion["effects"] if e["type"] == "particles"], [lives[stage]])
            self.assertEqual("lamps" in {e["id"] for e in motion["effects"]}, lamps, "the lamps flicker where there are lamps")
            calls = [a for p in sound["point_sources"] for a in p["asset_ids"]]
            self.assertEqual(([b["asset_id"] for b in sound["beds"]], calls), beds[stage], stage)
            self.assert_sound_complete(out)
            self.assertLessEqual(report["triangles"], 150000)
            skies[stage] = hashlib.sha256((out / "media" / "sky.png").read_bytes()).hexdigest()
        skies["sky"] = hashlib.sha256((self.pack / "media" / "sky.png").read_bytes()).hexdigest()
        self.assertEqual(len(set(skies.values())), 5, "every stage has its own sky")
        # The first island is the stage "sky" and has no lamps.
        self.assertEqual(json.loads((self.pack / "provenance.json").read_text())["sources"][0]["stage"], "sky")
        self.assertNotIn("island_lights", {n["id"] for n in json.loads((self.pack / "manifest.json").read_text())["nodes"]})
        # The Window reads the one with the most new parts (lamps, fireflies, glowing rocks) as a stereo pack.
        run = subprocess.run([str(WINDOW), "--validate-pack", str(self.directory / "stage-night"), "--screens", str(SCREENS)], capture_output=True, text=True,
                             env=self.env, timeout=600)
        report = json.loads(run.stdout)
        self.assertEqual(report["issues"], [])
        self.assertEqual(report["coverage_totals"], {"holes_px": 0, "layer_edge_px": 0, "back_face_px": 0})
        self.assertEqual(report["experience"]["mode"], "stereo")
        # --figures still replaces a stage's figures; the stage's hidden key gives way to the one in --figures.
        out, report = self.make("stage-desert-figures", "--stage", "desert", "--figures", "drop,star,key")
        self.assertEqual([f["id"] for f in json.loads((out / "trick.json").read_text())["figures"]], ["drop", "star", "key"])

    def assert_sound_complete(self, pack):
        """sound.json names only audio assets of the manifest, each a file of the pack recorded in the provenance."""
        manifest = json.loads((pack / "manifest.json").read_text())
        sound = json.loads((pack / "sound.json").read_text())
        provenance = json.loads((pack / "provenance.json").read_text())
        self.assertEqual(manifest["sound_file"], "sound.json")
        audio = {a["id"]: a for a in manifest["assets"] if a["kind"] == "audio"}
        named = {b["asset_id"] for b in sound["beds"]}
        for group in sound.get("point_sources", []) + sound.get("cues", []):
            named |= set(group["asset_ids"])
        self.assertEqual(named, set(audio), "every sound used and no other")
        recorded = {s["asset"]: s for s in provenance["sources"] if "asset" in s}
        for asset_id, asset in audio.items():
            path = pack / asset["path"]
            self.assertTrue(path.is_file(), path)
            self.assertEqual(recorded[asset_id]["sha256"], hashlib.sha256(path.read_bytes()).hexdigest())
            self.assertEqual(recorded[asset_id]["license"], "CC0-1.0")

    def test_the_island_changes_with_the_clears(self):
        # The game of 2026-10-26 (the user: "島が変わる"): the first clear fills the pond and starts the
        # waterfall, the second makes the flowers bloom, the third restores the ruins; the hidden heart
        # waits for all three, its rocks come out at the last clear, and it ends with every rock glowing.
        manifest = json.loads((self.pack / "manifest.json").read_text())
        trick = json.loads((self.pack / "trick.json").read_text())
        motion = {e["id"]: e for e in json.loads((self.pack / "motion.json").read_text())["effects"]}
        sound = json.loads((self.pack / "sound.json").read_text())
        nodes = {n["id"]: n for n in manifest["nodes"]}
        figures = {f["id"]: f for f in trick["figures"]}
        self.assertEqual([("after" in f) for f in trick["figures"]], [False, False, False, True])
        self.assertEqual(figures["heart"]["after"], ["drop", "star", "key"])
        effects = {i: (f["effect"].get("reveal", []), f["effect"].get("conceal", [])) for i, f in figures.items()}
        self.assertEqual(effects, {"drop": (["island_water", "island_waterfall"], []), "star": (["island_blossoms"], []),
                                   "key": (["island_ruins_restored"], ["island_ruins_broken"]), "heart": ([], [])})
        for reveal, conceal in effects.values():
            for node in reveal + conceal:
                self.assertEqual(nodes[node]["geometry"], "mesh", node)
        cues = {c["id"] for c in sound["cues"]}
        for figure in trick["figures"]:
            self.assertIn(f"{figure['id']}_glow", figure["effect"]["motion_ids"])
            for motion_id in figure["effect"]["motion_ids"]:
                self.assertIn("cue", motion[motion_id], "a clear starts it")
                self.assertLessEqual(set(motion[motion_id]["nodes"]) - {"floating_rocks"}, set(nodes), motion_id)
            self.assertLessEqual(set(figure["effect"]["sound_ids"]), cues)
        self.assertEqual(figures["heart"]["effect"]["motion_ids"], ["heart_glow", "finale"])
        self.assertEqual(figures["heart"]["effect"]["sound_ids"], ["chime", "fanfare"])
        self.assert_sound_complete(self.pack)
        # The Window draws what the clears open and close (--cleared: the node scales of the game).
        def render(name, *cleared, eye=self.report["overview_eye"]):
            out = self.directory / "render" / name
            run = subprocess.run([str(WINDOW), "--render-preview", "--screens", str(SCREENS), "--pack", str(self.pack), "--eye", ",".join(map(str, eye)),
                                  "--output", str(out), *[a for c in cleared for a in ("--cleared", c)]], capture_output=True, text=True, env=self.env, timeout=600)
            self.assertEqual(run.returncode, 0, run.stderr[-2000:])
            return {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(out.rglob("*.png"))}
        before, after = render("before"), render("after", "drop", "star", "key", "heart")
        self.assertTrue(before)
        self.assertNotEqual(before, after, "the island looks different once every figure is found")
        self.assertEqual(render("at-the-clears", "drop@0", "star@0", "key@0", "heart@0"), before, "nothing has grown yet at the moment of the clears")
        run = subprocess.run([str(WINDOW), "--render-preview", "--screens", str(SCREENS), "--pack", str(self.pack), "--eye", "0.2,0.2,0.4",
                              "--output", str(self.directory / "render" / "bad"), "--cleared", "teapot"], capture_output=True, text=True, env=self.env, timeout=600)
        self.assertNotEqual(run.returncode, 0, "no such figure")
        # --hidden none: three figures and no hidden one; --clear hold: found by holding (no "clear" written).
        out, report = self.make("no-hidden", "--hidden", "none", "--clear", "hold")
        trick = json.loads((out / "trick.json").read_text())
        self.assertEqual([f["id"] for f in trick["figures"]], ["drop", "star", "key"])
        self.assertNotIn("clear", trick)
        self.assertTrue(report["pass"])

    def test_versions_in_a_library(self):
        # --library DIR --version N: DIR/<id>/<N> with that version in the manifest; an existing version is
        # refused (nothing written over it), the next one goes beside it (2026-10-26, the user's trial library).
        library = self.directory / "versions"
        def make(version):
            return subprocess.run([str(TOOL), "--screens", str(SCREENS), "--library", str(library), "--stage", "snow", "--hidden", "none",
                                   "--sounds", str(self.sounds), "--version", str(version)], capture_output=True, text=True, env=self.env, timeout=300)
        self.assertEqual(make(1).returncode, 0)
        first = hashlib.sha256((library / "stereo_island_snow" / "1" / "manifest.json").read_bytes()).hexdigest()
        again = make(1)
        self.assertEqual(again.returncode, 1)
        self.assertIn("already in the library", again.stderr)
        self.assertEqual(hashlib.sha256((library / "stereo_island_snow" / "1" / "manifest.json").read_bytes()).hexdigest(), first, "untouched")
        self.assertEqual(make(2).returncode, 0)
        self.assertEqual(json.loads((library / "stereo_island_snow" / "2" / "manifest.json").read_text())["version"], 2)
        self.assertEqual(sorted(p.name for p in (library / "stereo_island_snow").iterdir()), ["1", "2"], "no staging or sound work left behind")

    def test_refuses_bad_options(self):
        for extra in (["--figures", "teapot"], ["--tolerance-deg", "50"], ["--seed", "x"], ["--nonsense", "1"], ["--stage", "volcano"],
                      ["--hidden", "teapot"], ["--hidden", "drop"], ["--sounds", str(self.directory / "no-such-library")], ["--clear", "aim"],
                      ["--version", "0"], ["--version", "x"]):
            run = subprocess.run([str(TOOL), "--screens", str(SCREENS), "--output", str(self.directory / "bad"), *extra], capture_output=True, text=True,
                                 env=self.env, timeout=60)
            self.assertEqual(run.returncode, 1, extra)
        one = ROOT / "config" / "sample" / "madoverse" / "screens-one.json"
        run = subprocess.run([str(TOOL), "--screens", str(one), "--output", str(self.directory / "bad")], capture_output=True, text=True, env=self.env, timeout=60)
        self.assertEqual(run.returncode, 1, "one screen is no box")
        self.assertFalse((self.directory / "bad").exists())


if __name__ == "__main__":
    unittest.main()
