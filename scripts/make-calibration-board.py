#!/usr/bin/env python3
"""Write an A4 landscape vector PDF: 9x6 inner corners, nominal 20mm squares.

Print at actual size and measure the printed board. Nominal PDF geometry is not
a physical calibration measurement. Uses only the Python standard library.
"""
import argparse
from pathlib import Path

MM = 72 / 25.4


def board_pdf():
    width, height = 297 * MM, 210 * MM
    operations = [f"1 g 0 0 {width:.6f} {height:.6f} re f", "0 g"]
    for row in range(7):
        for col in range(10):
            if (row + col) % 2 == 0:
                operations.append(f"{(48.5+col*20)*MM:.6f} {(40+row*20)*MM:.6f} "
                                  f"{20*MM:.6f} {20*MM:.6f} re f")
    def text(x, y, label, size=10):
        operations.append(f"BT /F1 {size} Tf {x*MM:.6f} {y*MM:.6f} Td ({label}) Tj ET")
    text(18, 195, "CAMERA CALIBRATION: 9 x 6 INNER CORNERS / NOMINAL SQUARE 20 mm", 13)
    operations.append(f"0.7 w {48.5*MM:.6f} {22*MM:.6f} m {148.5*MM:.6f} {22*MM:.6f} l S")
    for x in (48.5, 148.5):
        operations.append(f"{x*MM:.6f} {20*MM:.6f} m {x*MM:.6f} {24*MM:.6f} l S")
    text(48.5, 12, "100 mm reference: measure after printing")
    text(177, 24, "Print at 100% / Actual size")
    text(177, 17, "Disable fit-to-page. Keep flat.")
    stream = ("\n".join(operations) + "\n").encode("ascii")
    objects = [b"<< /Type /Catalog /Pages 2 0 R >>",
               b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
               (f"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 {width:.6f} {height:.6f}] "
                "/Resources << /Font << /F1 5 0 R >> >> /Contents 4 0 R >>").encode("ascii"),
               f"<< /Length {len(stream)} >>\nstream\n".encode("ascii") + stream + b"endstream",
               b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>"]
    result = bytearray(b"%PDF-1.4\n% Portal calibration target\n")
    offsets = [0]
    for index, value in enumerate(objects, 1):
        offsets.append(len(result))
        result.extend(f"{index} 0 obj\n".encode("ascii") + value + b"\nendobj\n")
    xref = len(result)
    result.extend(f"xref\n0 {len(offsets)}\n0000000000 65535 f \n".encode("ascii"))
    for offset in offsets[1:]:
        result.extend(f"{offset:010d} 00000 n \n".encode("ascii"))
    result.extend((f"trailer\n<< /Size {len(offsets)} /Root 1 0 R >>\nstartxref\n{xref}\n%%EOF\n").encode("ascii"))
    return bytes(result)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True, help="new PDF path; existing files refused")
    args = parser.parse_args()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    try:
        with args.output.open("xb") as destination:
            destination.write(board_pdf())
    except FileExistsError:
        parser.error("output already exists; choose a new path")
    print(f"Saved {args.output}; A4 landscape; print at actual size and MEASURE printed squares")


if __name__ == "__main__":
    main()
