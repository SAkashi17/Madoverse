#!/usr/bin/env python3
"""Write a Madoverse screens JSON from tape-measured sizes (SPEC 9.2 step 2, docs/madoverse/screen-measurement.md).

All lengths are millimetres of the ACTIVE IMAGE AREA (lit pixels, no bezel). Surface A is the front
screen: W origin at its centre, +X right, +Y up, +Z towards the viewer. Optional side screens hinge
at A's right (B) or left (C) edge:

  --right W H PX_W PX_H GAP DY DZ ANGLE
      W, H      active width and height of the side screen
      PX_W PX_H its output size in pixels
      GAP       distance along X from A's active right edge to the side screen's active near edge
      DY        how far the side screen's active bottom edge is ABOVE A's active bottom edge
      DZ        how far that hinge edge is IN FRONT of A's screen plane (towards the viewer)
      ANGLE     inside angle between the two screens seen from the viewer (90 for an L shape)
  --left ...  the same for a screen on A's left.

gap_m of each seam is computed from the corners with the loader's rule, then the file is checked
with `build/madoverse-window --check-config` when that binary exists.
"""
import argparse
import json
import math
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def side_screen(identifier, values, a_width, a_height, right):
    width, height, px_w, px_h, gap, dy, dz, angle = values
    theta = math.radians(angle)
    if not (0 < width and 0 < height and 30 <= angle <= 180 and px_w > 0 and px_h > 0):
        raise SystemExit(f"invalid --{'right' if right else 'left'} values")
    sign = 1 if right else -1
    hinge = [sign * (a_width / 2 + gap) / 1000, (-a_height / 2 + dy) / 1000, dz / 1000]
    # Direction along the side screen away from the hinge, mirrored for the left side.
    away = [sign * -math.cos(theta), 0.0, math.sin(theta)]
    far = [hinge[i] + away[i] * width / 1000 for i in range(3)]
    if right:  # left edge at the hinge, normal towards -X
        a, b = hinge, far
    else:      # right edge at the hinge, normal towards +X
        a, b = far, hinge
    c = [a[0], a[1] + height / 1000, a[2]]
    return {"id": identifier, "bottom_left_m": rounded(a), "bottom_right_m": rounded(b), "top_left_m": rounded(c),
            "output_size_px": [int(px_w), int(px_h)], "enabled": True}


def rounded(v):
    return [round(x, 6) + 0.0 for x in v]


def edge(surface, name):
    a, b, c = surface["bottom_left_m"], surface["bottom_right_m"], surface["top_left_m"]
    d = [b[i] + c[i] - a[i] for i in range(3)]
    return {"left": (a, c), "right": (b, d), "bottom": (a, b), "top": (c, d)}[name]


def gap(s1, e1, s2, e2):
    (p0, p1), (q0, q1) = edge(s1, e1), edge(s2, e2)
    same = max(math.dist(p0, q0), math.dist(p1, q1))
    reverse = max(math.dist(p0, q1), math.dist(p1, q0))
    return round(min(same, reverse), 6)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--front", nargs=4, type=float, required=True, metavar=("W", "H", "PX_W", "PX_H"),
                        help="front screen A: active width and height (mm) and output size (px)")
    parser.add_argument("--right", nargs=8, type=float, metavar=("W", "H", "PX_W", "PX_H", "GAP", "DY", "DZ", "ANGLE"))
    parser.add_argument("--left", nargs=8, type=float, metavar=("W", "H", "PX_W", "PX_H", "GAP", "DY", "DZ", "ANGLE"))
    parser.add_argument("--status", choices=["approximate", "calibrated"], default="approximate",
                        help="calibrated only after checking the ruler diagnostics on every screen")
    parser.add_argument("--reference-eye", nargs=3, type=float, default=[0.0, 0.0, 0.8], metavar=("X", "Y", "Z"),
                        help="reference eye in metres (default 0 0 0.8)")
    parser.add_argument("--volume", nargs=6, type=float, metavar=("X0", "Y0", "Z0", "X1", "Y1", "Z1"),
                        default=[-0.2, -0.15, 0.6, 0.2, 0.15, 1.2], help="intended observation range in metres")
    parser.add_argument("--output", required=True, help="screens JSON to write (refuses to overwrite)")
    args = parser.parse_args()

    width, height, px_w, px_h = args.front
    if not (width > 0 and height > 0 and px_w > 0 and px_h > 0):
        raise SystemExit("invalid --front values")
    if abs((px_w / px_h) / (width / height) - 1) > 0.01:
        print("warning: output aspect differs from the measured active area by more than 1%; "
              "check the measurement or the display scaling", file=sys.stderr)
    w, h = width / 1000, height / 1000
    surfaces = [{"id": "A", "bottom_left_m": rounded([-w / 2, -h / 2, 0]), "bottom_right_m": rounded([w / 2, -h / 2, 0]),
                 "top_left_m": rounded([-w / 2, h / 2, 0]), "output_size_px": [int(px_w), int(px_h)], "enabled": True}]
    adjacency = []
    if args.right:
        surfaces.append(side_screen("B", args.right, width, height, right=True))
        adjacency.append({"surface_a": "A", "edge_a": "right", "surface_b": "B", "edge_b": "left",
                          "gap_m": gap(surfaces[0], "right", surfaces[-1], "left")})
    if args.left:
        surfaces.append(side_screen("C", args.left, width, height, right=False))
        adjacency.append({"surface_a": "A", "edge_a": "left", "surface_b": "C", "edge_b": "right",
                          "gap_m": gap(surfaces[0], "left", surfaces[-1], "right")})
    volume = args.volume
    document = {"schema_version": 1, "world_units": "meters", "calibration_status": args.status,
                "world_anchor_surface_id": "A", "reference_eye_world_m": args.reference_eye,
                "min_eye_distance_m": 0.05, "required_surface_ids": [s["id"] for s in surfaces],
                "observation_volume_m": {"min_m": volume[:3], "max_m": volume[3:]},
                "adjacency_tolerance_m": 0.005, "surfaces": surfaces, "adjacency": adjacency}
    output = Path(args.output)
    if output.exists():
        raise SystemExit(f"{output} exists; choose a new file")
    output.write_text(json.dumps(document, indent=2) + "\n")
    binary = ROOT / "build" / "madoverse-window"
    if binary.exists():
        result = subprocess.run([str(binary), "--check-config", str(output)], capture_output=True, text=True)
        print(result.stdout, end="")
        return result.returncode
    print(f"wrote {output}; build/madoverse-window is missing, so it was not checked", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
