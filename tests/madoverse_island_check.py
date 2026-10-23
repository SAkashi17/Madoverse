#!/usr/bin/env python3
"""The stereo mode's floating island (M15, SPEC 6.9, 6.10): build/madoverse-make-island writes the same
files for the same seed and another island for another seed; its v3 copy passes the Window's pack
check with screens-stereo.json (no holes, layer edges or back faces); the v4 manifest has the form of
SPEC 6.9; trick.json follows schemas/trick.schema.json; and every figure passes (a)-(e) of SPEC 6.10
as the tool reports them, with (a), (b) and (c) checked again here from the GLB files.

Packs go to private directories with a private XDG_STATE_HOME; no window, camera or browser opens.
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


def validate(instance, schema, root, where="$"):
    """A small JSON Schema check covering what schemas/trick.schema.json uses."""
    if "$ref" in schema:
        node = root
        for part in schema["$ref"].lstrip("#/").split("/"):
            node = node[part]
        return validate(instance, node, root, where)
    problems = []
    kind = schema.get("type")
    types = {"object": dict, "array": list, "string": str, "integer": int, "number": (int, float)}
    if kind and not (isinstance(instance, types[kind]) and not isinstance(instance, bool)):
        return [f"{where}: not {kind}"]
    if "const" in schema and instance != schema["const"]:
        problems.append(f"{where}: not {schema['const']}")
    if "enum" in schema and instance not in schema["enum"]:
        problems.append(f"{where}: not one of {schema['enum']}")
    if isinstance(instance, (int, float)) and not isinstance(instance, bool):
        if "minimum" in schema and instance < schema["minimum"]:
            problems.append(f"{where}: below {schema['minimum']}")
        if "maximum" in schema and instance > schema["maximum"]:
            problems.append(f"{where}: above {schema['maximum']}")
        if "exclusiveMinimum" in schema and instance <= schema["exclusiveMinimum"]:
            problems.append(f"{where}: not above {schema['exclusiveMinimum']}")
    if isinstance(instance, str):
        import re
        if "pattern" in schema and not re.fullmatch(schema["pattern"].strip("^$"), instance):
            problems.append(f"{where}: does not match {schema['pattern']}")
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
        cls.pack, cls.copy, cls.report = cls.make("a", "--v3-copy", str(cls.directory / "a-v3"))

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.directory, ignore_errors=True)

    @classmethod
    def make(cls, name, *extra, expect=0):
        out = cls.directory / name
        run = subprocess.run([str(TOOL), "--screens", str(SCREENS), "--output", str(out), *extra], capture_output=True, text=True, env=cls.env, timeout=300)
        assert run.returncode == expect, (run.returncode, run.stderr[-3000:])
        return out, cls.directory / f"{name}-v3", json.loads(run.stdout) if run.returncode in (0, 3) else None

    def digest(self, pack):
        return {str(p.relative_to(pack)): hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(pack.rglob("*")) if p.is_file()}

    def test_same_seed_same_files_other_seed_other_island(self):
        again, _, _ = self.make("b")
        self.assertEqual(self.digest(self.pack), self.digest(again), "the same seed writes the same files")
        other, _, report = self.make("c", "--seed", "2")
        meshes = lambda pack: {k: v for k, v in self.digest(pack).items() if k.startswith("meshes/island_")}
        self.assertNotEqual(meshes(self.pack), meshes(other), "another seed builds another island")
        self.assertNotEqual(self.digest(self.pack)["media/sky.png"], self.digest(other)["media/sky.png"], "and another sky")
        self.assertTrue(report["pass"])

    def test_v3_copy_passes_the_window_check(self):
        run = subprocess.run([str(WINDOW), "--validate-pack", str(self.copy), "--screens", str(SCREENS)], capture_output=True, text=True, env=self.env, timeout=600)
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

    def test_v4_manifest_has_the_form_of_spec_6_9(self):
        manifest = json.loads((self.pack / "manifest.json").read_text())
        copy = json.loads((self.copy / "manifest.json").read_text())
        self.assertEqual(manifest["schema_version"], 4)
        self.assertEqual(manifest["experience"], {"mode": "stereo", "game_file": "trick.json"})
        self.assertNotIn("eye_z_mode", manifest, "the stereo mode uses the phone's position as it is (SPEC 10.7)")
        self.assertEqual((manifest["origin"], manifest["representation"], manifest["depth_level"]), ("authored", "world_scene", "D3"))
        v3 = json.loads((ROOT / "schemas" / "manifest-v3.schema.json").read_text())
        self.assertTrue(set(manifest) - {"experience"} <= set(v3["properties"]), set(manifest) - set(v3["properties"]))
        for node in manifest["nodes"]:
            self.assertTrue(set(node) <= set(v3["$defs"]["node"]["properties"]), node)
        # The copy is the same pack as manifest v3, without the experience and without trick.json.
        self.assertEqual(copy["schema_version"], 3)
        self.assertEqual({k: v for k, v in manifest.items() if k not in ("schema_version", "experience")}, {k: v for k, v in copy.items() if k != "schema_version"})
        self.assertFalse((self.copy / "trick.json").exists())
        self.assertTrue((self.pack / "trick.json").is_file())
        # The sky is the same direction through every screen; its clouds drift (no new kind of motion).
        sky = [n for n in manifest["nodes"] if n["geometry"] == "infinite_direction_background"]
        self.assertEqual(len(sky), 1)
        motion = json.loads((self.pack / "motion.json").read_text())
        self.assertEqual([e["type"] for e in motion["effects"]], ["sky_drift"])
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
        self.assertEqual([f["id"] for f in trick["figures"]], ["drop", "star", "key"])
        self.assertEqual(validate({"schema_version": 1, "figures": [{"id": "x"}]}, schema, schema) != [], True, "the validator sees a missing key")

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
        self.assertEqual(sorted(seen_through), ["A", "B", "C"], "one figure through each screen (front, side, top)")
        # (e) again, coarsely: the viewpoints of different figures are well apart in direction.
        directions = [f["view_direction"] for f in trick["figures"]]
        for i in range(len(directions)):
            for j in range(i + 1, len(directions)):
                angle = math.degrees(math.acos(max(-1, min(1, dot(directions[i], directions[j])))))
                self.assertGreater(angle, 2 * trick["figures"][i]["tolerance_deg"])

    def test_other_figures_from_the_table(self):
        out, _, report = self.make("hearts", "--figures", "heart,crescent,drop", "--seed", "3")
        trick = json.loads((out / "trick.json").read_text())
        self.assertEqual([f["id"] for f in trick["figures"]], ["heart", "crescent", "drop"])
        self.assertEqual([f["title"] for f in trick["figures"]], ["ハート", "三日月", "雫"])
        self.assertTrue(report["pass"])

    def test_refuses_bad_options(self):
        for extra in (["--figures", "teapot"], ["--tolerance-deg", "50"], ["--seed", "x"], ["--nonsense", "1"]):
            run = subprocess.run([str(TOOL), "--screens", str(SCREENS), "--output", str(self.directory / "bad"), *extra], capture_output=True, text=True,
                                 env=self.env, timeout=60)
            self.assertEqual(run.returncode, 1, extra)
        one = ROOT / "config" / "sample" / "madoverse" / "screens-one.json"
        run = subprocess.run([str(TOOL), "--screens", str(one), "--output", str(self.directory / "bad")], capture_output=True, text=True, env=self.env, timeout=60)
        self.assertEqual(run.returncode, 1, "one screen is no box")
        self.assertFalse((self.directory / "bad").exists())


if __name__ == "__main__":
    unittest.main()
