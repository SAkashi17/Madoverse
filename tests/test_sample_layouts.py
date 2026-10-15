import json
import math
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
COUNTS = {"one_screen": 1, "l_two": 2, "front_left_right": 3,
          "front_left_right_floor": 4}


def sub(a, b):
    return [x-y for x, y in zip(a, b)]


def dot(a, b):
    return sum(x*y for x, y in zip(a, b))


def cross(a, b):
    return [a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]]


def length(a):
    return math.sqrt(dot(a, a))


def unit(a):
    return [x/length(a) for x in a]


def corners(surface):
    a, b, c = [surface[k] for k in ["bottom_left_m", "bottom_right_m", "top_left_m"]]
    d = [b[i]+c[i]-a[i] for i in range(3)]
    return a, b, c, d


def edge_points(surface, edge):
    a, b, c, d = corners(surface)
    return {"left": (a, c), "right": (b, d), "bottom": (a, b), "top": (c, d)}[edge]


class LayoutFixtures(unittest.TestCase):
    def setUp(self):
        self.layouts = {name: json.loads((ROOT/"config/sample"/(name+".json")).read_text()) for name in COUNTS}

    def test_surface_counts_and_stable_ids(self):
        for name, count in COUNTS.items():
            layout = self.layouts[name]
            ids = [s["id"] for s in layout["surfaces"]]
            self.assertEqual(len(ids), count)
            self.assertEqual(len(set(ids)), count)
            self.assertEqual(ids, list("ABCD")[:count])
            self.assertEqual(layout["calibration_status"], "sample")

    def test_rectangles_and_output_aspect(self):
        for layout in self.layouts.values():
            for surface in layout["surfaces"]:
                a, b, c, _ = corners(surface)
                right, up = sub(b, a), sub(c, a)
                self.assertTrue(all(math.isfinite(v) for point in [a, b, c] for v in point))
                self.assertGreater(length(right), 0)
                self.assertGreater(length(up), 0)
                self.assertAlmostEqual(dot(unit(right), unit(up)), 0)
                self.assertAlmostEqual(length(right)/length(up), surface["output_width_px"]/surface["output_height_px"])

    def test_four_normals(self):
        expected = {"A": [0, 0, 1], "B": [-1, 0, 0], "C": [1, 0, 0], "D": [0, 1, 0]}
        for surface in self.layouts["front_left_right_floor"]["surfaces"]:
            a, b, c, _ = corners(surface)
            normal = unit(cross(sub(b, a), sub(c, a)))
            self.assertEqual(normal, expected[surface["id"]])

    def test_reference_eye_in_front(self):
        for layout in self.layouts.values():
            for surface in layout["surfaces"]:
                a, b, c, _ = corners(surface)
                normal = unit(cross(sub(b, a), sub(c, a)))
                self.assertGreater(dot(sub(layout["reference_eye_world_m"], a), normal), layout["min_eye_distance_m"])

    def test_sample_edge_gaps(self):
        for layout in self.layouts.values():
            surfaces = {s["id"]: s for s in layout["surfaces"]}
            for adjacency in layout["adjacency"]:
                first = edge_points(surfaces[adjacency["surface_a"]], adjacency["edge_a"])
                second = edge_points(surfaces[adjacency["surface_b"]], adjacency["edge_b"])
                if adjacency["reverse"]:
                    second = second[::-1]
                for a, b in zip(first, second):
                    self.assertAlmostEqual(length(sub(a, b)), adjacency["sample_gap_m"])

    def test_ray_intersection_and_projection(self):
        for layout in self.layouts.values():
            eye = layout["reference_eye_world_m"]
            for surface in layout["surfaces"]:
                a, b, c, _ = corners(surface)
                right, up = sub(b, a), sub(c, a)
                normal = unit(cross(right, up))
                for u, v in [(0, 0), (1, 0), (0, 1), (1, 1), (.25, .73)]:
                    point = [a[i]+u*right[i]+v*up[i] for i in range(3)]
                    direction = unit(sub(point, eye))
                    t = dot(sub(a, eye), normal)/dot(direction, normal)
                    hit = [eye[i]+t*direction[i] for i in range(3)]
                    self.assertGreater(t, 0)
                    self.assertAlmostEqual(dot(sub(hit, a), right)/dot(right, right), u)
                    self.assertAlmostEqual(dot(sub(hit, a), up)/dot(up, up), v)

    def test_total_pixel_policy(self):
        for name in ["front_left_right", "front_left_right_floor"]:
            layout = self.layouts[name]
            self.assertEqual(layout["quality"]["policy"], "fixed_total_pixels")
            output_pixels = sum(s["output_width_px"]*s["output_height_px"] for s in layout["surfaces"])
            budget = layout["quality"]["total_internal_pixel_budget"]
            scale = math.sqrt(budget/output_pixels)
            self.assertGreater(scale, .25)
            self.assertLess(scale, .5)
            self.assertAlmostEqual(output_pixels*scale*scale, budget)


if __name__ == "__main__":
    unittest.main()

