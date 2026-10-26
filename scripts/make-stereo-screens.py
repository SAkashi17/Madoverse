#!/usr/bin/env python3
"""Write the stereo mode's screens JSON (SPEC 6.9, 9.2 step 2) from tape-measured sizes and each
screen's display (docs/madoverse/stereo-displays.md, chapter 3).

Three screens make the corner of a box (or two, front and side, without --top: the user's trial of 2026-10-25): the front A stands facing the viewer (+Z), the side B stands
at A's right (or left) edge facing outwards (+X, or -X), and the top C lies flat above them facing up
(+Y). All lengths are millimetres of the ACTIVE IMAGE AREA (the lit picture the Mac sends: on an
AirPlay receiver or in Sidecar the part that shows the Mac's screen, without black bars or bezel).
W's origin is A's centre, +X right, +Y up, +Z towards the front viewer.

  --front W H PX_W PX_H DISPLAY
  --side  W H PX_W PX_H GAP DZ DY DISPLAY
      GAP  along X, from A's lit right edge (left edge with --side-on left) to B's glass
      DZ   how far B's lit edge next to A is BEHIND A's glass (towards the box's inside)
      DY   how far B's lit bottom edge is ABOVE A's lit bottom edge (negative: below)
  --top   W H PX_W PX_H GAP DZ DX DISPLAY
      W H  the lit picture's width and height as the Mac draws it (its up: --top-up)
      GAP  how far C's glass is ABOVE A's lit top edge
      DZ   how far C's lit front edge (the one nearest the front viewer) is BEHIND A's glass
      DX   how far C's lit left edge (smallest X) is RIGHT of A's lit left edge (negative: left)
  DISPLAY  builtin | name:NAME | uuid:UUID | none  (madoverse-window --list-displays shows names and UUIDs)
  --top-up away|toward|right|left
      where the top picture's up points, seen from above: away from the front viewer (-Z, default),
      towards them (+Z), right (+X) or left (-X)

The reference eye and the observation range follow the box as in config/sample/madoverse/screens-stereo.json
(outside the box, around it). gap_m of each seam comes from the corners with the loader's rule; the file
is checked with build/madoverse-window --check-config when that binary exists. Existing files are not
overwritten; measured values belong in local/ (git-ignored).
"""
import argparse
import json
import math
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
UP = {"away": ([0, 0, -1], [1, 0, 0]), "toward": ([0, 0, 1], [-1, 0, 0]), "right": ([1, 0, 0], [0, 0, 1]), "left": ([-1, 0, 0], [0, 0, -1])}


def rounded(v):
    return [round(x, 6) + 0.0 for x in v]


def add(a, b, s=1.0):
    return [a[i] + s * b[i] for i in range(3)]


def display(text, flag):
    if text == "none":
        return None
    if text == "builtin":
        return {"builtin": True}
    kind, sep, value = text.partition(":")
    if not sep or kind not in ("name", "uuid") or not value:
        raise SystemExit(f"{flag}: DISPLAY must be builtin, name:NAME, uuid:UUID or none (got {text!r})")
    return {kind: value}


def numbers(values, count, flag):
    try:
        out = [float(v) for v in values[:count]]
    except ValueError:
        raise SystemExit(f"{flag}: the first {count} values must be numbers")
    if not all(math.isfinite(v) for v in out) or out[0] <= 0 or out[1] <= 0 or out[2] < 1 or out[3] < 1:
        raise SystemExit(f"{flag}: sizes must be positive")
    return out


def surface(identifier, a, b, c, px, shows):
    s = {"id": identifier, "bottom_left_m": rounded(a), "bottom_right_m": rounded(b), "top_left_m": rounded(c),
         "output_size_px": [int(px[0]), int(px[1])], "enabled": True}
    if shows:
        s["display"] = shows
    return s


def edges(s):
    a, b, c = s["bottom_left_m"], s["bottom_right_m"], s["top_left_m"]
    d = [b[i] + c[i] - a[i] for i in range(3)]
    return {"left": (a, c), "right": (b, d), "bottom": (a, b), "top": (c, d)}


def gap(s1, e1, s2, e2):
    (p0, p1), (q0, q1) = edges(s1)[e1], edges(s2)[e2]
    return round(min(max(math.dist(p0, q0), math.dist(p1, q1)), max(math.dist(p0, q1), math.dist(p1, q0))), 6)


def facing(s, axis, sign):
    """The edge whose middle lies furthest along sign * axis."""
    def middle(edge):
        p, q = edges(s)[edge]
        return sign * (p[axis] + q[axis]) / 2
    return max(("left", "right", "bottom", "top"), key=middle)


def aspect_warning(name, w, h, px_w, px_h):
    if abs((px_w / px_h) / (w / h) - 1) > 0.01:
        print(f"warning: {name}: the output's shape ({px_w:g}x{px_h:g} px) differs from the measured lit area ({w:g}x{h:g} mm) by more than 1%; "
              "measure the lit area again or check the display's resolution (black bars?)", file=sys.stderr)


def top_surface(args, fw, fh, tw, th, tpx, tpy, tgap, tdz, tdx, m):
    """C: flat above, facing up; its footprint from its front-left corner, the picture's axes from --top-up."""
    up, rightward = UP[args.top_up]
    along_x = tw if up[2] != 0 else th
    along_z = th if up[2] != 0 else tw
    yc = (fh / 2 + tgap) * m
    x0, x1 = (-fw / 2 + tdx) * m, (-fw / 2 + tdx + along_x) * m
    z1, z0 = -tdz * m, (-tdz - along_z) * m
    start = {"away": [x0, yc, z1], "toward": [x1, yc, z0], "right": [x0, yc, z0], "left": [x1, yc, z1]}[args.top_up]
    return surface("C", start, add(start, rightward, tw * m), add(start, up, th * m), (tpx, tpy), display(args.top[7], "--top"))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--front", nargs=5, required=True, metavar=("W", "H", "PX_W", "PX_H", "DISPLAY"))
    parser.add_argument("--side", nargs=8, required=True, metavar=("W", "H", "PX_W", "PX_H", "GAP", "DZ", "DY", "DISPLAY"))
    parser.add_argument("--top", nargs=8, metavar=("W", "H", "PX_W", "PX_H", "GAP", "DZ", "DX", "DISPLAY"),
                        help="leave it out for two screens, front and side (the user's trial of 2026-10-25)")
    parser.add_argument("--side-on", choices=["right", "left"], default="right")
    parser.add_argument("--top-up", choices=list(UP), default="away")
    parser.add_argument("--status", choices=["approximate", "calibrated"], default="approximate",
                        help="calibrated only after checking the rulers on every screen (screen-measurement.md)")
    parser.add_argument("--reference-eye", nargs=3, type=float, metavar=("X", "Y", "Z"), help="default: outside the box's corner, as the sample")
    parser.add_argument("--volume", nargs=6, type=float, metavar=("X0", "Y0", "Z0", "X1", "Y1", "Z1"), help="default: around the box, as the sample")
    parser.add_argument("--output", required=True, help="screens JSON to write (refuses to overwrite)")
    args = parser.parse_args()

    fw, fh, fpx, fpy = numbers(args.front, 4, "--front")
    sw, sh, spx, spy, sgap, sdz, sdy = numbers(args.side, 7, "--side")
    top = args.top is not None
    tw, th, tpx, tpy, tgap, tdz, tdx = numbers(args.top, 7, "--top") if top else (0, 0, 0, 0, 0, 0, 0)
    if sgap < 0 or tgap < 0:
        raise SystemExit("GAP must not be negative (the screens cannot pass through each other)")
    for name, w, h, px, py in (("front", fw, fh, fpx, fpy), ("side", sw, sh, spx, spy)) + ((("top", tw, th, tpx, tpy),) if top else ()):
        aspect_warning(name, w, h, px, py)
    m = 0.001
    # A: the front, centred at W's origin.
    A = surface("A", [-fw / 2 * m, -fh / 2 * m, 0], [fw / 2 * m, -fh / 2 * m, 0], [-fw / 2 * m, fh / 2 * m, 0], (fpx, fpy), display(args.front[4], "--front"))
    # B: standing at A's right (left) edge; its edge next to A is its left (right) edge.
    right = args.side_on == "right"
    x = (fw / 2 + sgap) * m * (1 if right else -1)
    y0, z_near = (-fh / 2 + sdy) * m, -sdz * m
    if right:
        a, b = [x, y0, z_near], [x, y0, z_near - sw * m]
    else:
        a, b = [x, y0, z_near - sw * m], [x, y0, z_near]
    B = surface("B", a, b, add(a, [0, sh * m, 0]), (spx, spy), display(args.side[7], "--side"))
    a_edge = "right" if right else "left"
    b_edge = "left" if right else "right"
    surfaces = [A, B]
    adjacency = [{"surface_a": "A", "edge_a": a_edge, "surface_b": "B", "edge_b": b_edge, "gap_m": gap(A, a_edge, B, b_edge)}]
    if top:
        C = top_surface(args, fw, fh, tw, th, tpx, tpy, tgap, tdz, tdx, m)
        surfaces.append(C)
        c_front = facing(C, 2, 1)
        c_side = facing(C, 0, 1 if right else -1)
        adjacency += [{"surface_a": "A", "edge_a": "top", "surface_b": "C", "edge_b": c_front, "gap_m": gap(A, "top", C, c_front)},
                      {"surface_a": "B", "edge_a": "top", "surface_b": "C", "edge_b": c_side, "gap_m": gap(B, "top", C, c_side)}]

    corners = [p for s in surfaces for p in edges(s)["bottom"] + edges(s)["top"]]  # all four corners of each
    lo = [min(c[i] for c in corners) for i in range(3)]
    hi = [max(c[i] for c in corners) for i in range(3)]
    if args.reference_eye:
        eye = args.reference_eye
    else:
        eye = [hi[0] + 0.29 if right else lo[0] - 0.29, hi[1] + 0.26, 0.45]
    if args.volume:
        volume = args.volume
    elif right:
        volume = [lo[0] - 0.30, lo[1], lo[2] - 0.29, hi[0] + 0.69, hi[1] + 0.59, 0.85]
    else:
        volume = [lo[0] - 0.69, lo[1], lo[2] - 0.29, hi[0] + 0.30, hi[1] + 0.59, 0.85]
    document = {"schema_version": 1, "world_units": "meters", "calibration_status": args.status,
                "world_anchor_surface_id": "A", "reference_eye_world_m": rounded(eye), "min_eye_distance_m": 0.05,
                "required_surface_ids": [x["id"] for x in surfaces],
                "observation_volume_m": {"min_m": rounded(volume[:3]), "max_m": rounded(volume[3:])},
                "adjacency_tolerance_m": 0.005, "surfaces": surfaces, "adjacency": adjacency}
    output = Path(args.output)
    if output.exists():
        raise SystemExit(f"{output} exists; choose a new file")
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(document, indent=2, ensure_ascii=False) + "\n")
    binary = ROOT / "build" / "madoverse-window"
    if binary.exists():
        result = subprocess.run([str(binary), "--check-config", str(output)], capture_output=True, text=True)
        print(result.stdout, end="")
        return result.returncode
    print(f"wrote {output}; build/madoverse-window is missing, so it was not checked", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
