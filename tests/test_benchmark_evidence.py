"""Reject plausible-looking rates when their underlying render evidence is invalid."""
import copy
import importlib.util
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("surface_benchmark", ROOT / "scripts/benchmark-surfaces.py")
BENCHMARK = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(BENCHMARK)


def cycles():
    return [dict(frame_id=str(frame), surface_id=id_, eye_sequence="8",
                 eye_world_m=[0, 0, .8], scene_time_s=frame / 30,
                 render_started_ns=str(10**18 + frame * 40_000_000),
                 layout_revision=1, renderable=True)
            for frame in range(4) for id_ in ("front.main", "side")]


class BenchmarkEvidence(unittest.TestCase):
    def intervals(self, rows):
        return BENCHMARK.cycle_intervals(rows, {"front.main", "side"}, 4, 1)

    def test_rate_uses_complete_cycle_start_intervals_after_warmup(self):
        # 40ms = 25 complete surface sets/s, independent of exports or face count.
        values = self.intervals(cycles())
        self.assertEqual(values, [40, 40])
        self.assertEqual(1000 / BENCHMARK.statistics.fmean(values), 25)

    def test_missing_or_duplicate_surface_does_not_count_as_complete_cycle(self):
        original = cycles()
        missing = original[:3] + original[4:]
        duplicate = original + [original[0].copy()]
        for rows in (missing, duplicate):
            with self.subTest(rows=rows), self.assertRaises(RuntimeError):
                self.intervals(rows)

    def test_same_timestamp_cannot_hide_different_eye_or_scene(self):
        for field, replacement in (("eye_sequence", "9"), ("eye_world_m", [.1, 0, .8]),
                                   ("scene_time_s", .9), ("layout_revision", 2)):
            rows = cycles()
            rows[1][field] = replacement
            with self.subTest(field=field), self.assertRaises(RuntimeError):
                self.intervals(rows)

    def test_missing_frame_unexpected_surface_or_invalid_projection_is_rejected(self):
        original = cycles()
        missing_frame = original[2:]
        unexpected = copy.deepcopy(original)
        unexpected[0]["surface_id"] = "unknown"
        invalid = copy.deepcopy(original)
        invalid[0]["renderable"] = False
        for rows in (missing_frame, unexpected, invalid):
            with self.subTest(rows=rows), self.assertRaises(RuntimeError):
                self.intervals(rows)

    def test_clock_reversal_or_nonfinite_input_is_rejected(self):
        reversed_clock = cycles()
        for row in reversed_clock[-2:]:
            row["render_started_ns"] = "1"
        nonfinite = cycles()
        nonfinite[0]["eye_world_m"][0] = float("nan")
        for rows in (reversed_clock, nonfinite):
            with self.subTest(rows=rows), self.assertRaises(RuntimeError):
                self.intervals(rows)

    def test_cpu_renderer_cannot_be_reported_as_hardware(self):
        for renderer in ({"renderer": "llvmpipe (LLVM)", "software_renderer": True},
                         {"renderer": "SwiftShader Device", "software_renderer": False},
                         {"renderer": "unknown"}):
            with self.subTest(renderer=renderer), self.assertRaises(RuntimeError):
                BENCHMARK.check_renderer(renderer, "hardware")
        BENCHMARK.check_renderer({"renderer": "Mesa Intel(R) Graphics (ARL)",
                                  "software_renderer": False}, "hardware")


if __name__ == "__main__":
    unittest.main()
