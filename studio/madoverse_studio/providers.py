"""Provider adapters (SPEC 7.1 ProviderAdapters, T39).

Phase 1 has one local processing provider: depth, layers, fill and extrapolation by
madoverse-import (MiDaS v2.1 small through OpenCV DNN, OpenCV inpainting). The mock provider
stands in for it in tests: it injects the failures an external provider can have (time-outs,
429, 5xx, safety refusals, malformed answers) and otherwise reconstructs with a synthetic depth
map, so the whole path runs without the model.
"""

from __future__ import annotations

import struct
import threading
import zlib
from pathlib import Path

from .tools import Runner, ToolError

RETRYABLE = frozenset({"timeout", "rate_limited", "server_error", "invalid_response"})


class ProviderError(Exception):
    """kind: timeout | rate_limited | server_error | safety_refusal | invalid_response | failed."""

    def __init__(self, kind: str, message: str, retry_after_s: float | None = None):
        super().__init__(message)
        self.kind = kind
        self.retry_after_s = retry_after_s

    @property
    def retryable(self) -> bool:
        return self.kind in RETRYABLE


def _from_tool(e: ToolError) -> ProviderError:
    if e.kind == "cancelled":
        raise e
    return ProviderError({"timeout": "timeout", "invalid_response": "invalid_response"}.get(e.kind, "failed"), str(e))


class LocalReconstruct:
    name = "midas_small_opencv"

    def __init__(self, tool: Path, runner: Runner, timeout_s: float, model_path: Path | None = None, env: dict | None = None):
        self.tool, self.runner, self.timeout_s, self.model_path, self.env = tool, runner, timeout_s, model_path, env

    def describe(self) -> dict:
        return {"provider": self.name, "model": "MiDaS v2.1 small (midas_v21_small.onnx)", "runtime": "OpenCV DNN (CPU)", "license": "MIT"}

    def args(self, request: dict) -> list[str]:
        a = [str(self.tool), "reconstruct"]
        for key, value in request.items():
            if value is None or value is False:
                continue
            a.append("--" + key.replace("_", "-"))
            if value is not True:
                a.append(str(value))
        if self.model_path and "depth_input" not in request:
            a += ["--model", str(self.model_path)]
        return a

    def reconstruct(self, job_id: str, request: dict, log: Path | None = None) -> dict:
        try:
            return self.runner.json(job_id, self.args(request), timeout=self.timeout_s, env=self.env, log=log)
        except ToolError as e:
            raise _from_tool(e)


def write_float_tiff(path: Path, width: int, height: int, values) -> None:
    """A single-channel 32-bit float TIFF (uncompressed, one strip) that OpenCV reads as CV_32F."""
    data = struct.pack(f"<{width * height}f", *values)
    entries = [
        (256, 4, 1, width), (257, 4, 1, height), (258, 3, 1, 32), (259, 3, 1, 1), (262, 3, 1, 1),
        (273, 4, 1, 0), (277, 3, 1, 1), (278, 4, 1, height), (279, 4, 1, len(data)), (339, 3, 1, 3),
    ]
    ifd_offset = 8
    data_offset = ifd_offset + 2 + 12 * len(entries) + 4
    out = bytearray(b"II*\x00" + struct.pack("<I", ifd_offset))
    out += struct.pack("<H", len(entries))
    for tag, kind, count, value in entries:
        if tag == 273:
            value = data_offset
        out += struct.pack("<HHI", tag, kind, count)
        out += struct.pack("<HH", value, 0) if kind == 3 else struct.pack("<I", value)
    out += struct.pack("<I", 0)
    out += data
    path.write_bytes(bytes(out))


def synthetic_depth(width: int = 480, height: int = 270, near_m: float = 3.0, far_m: float = 60.0):
    """Sky in the top quarter (infinite), ground from the horizon (far) to the bottom (near)."""
    values = []
    horizon = height // 4
    for y in range(height):
        for _x in range(width):
            if y < horizon:
                values.append(float("inf"))
            else:
                t = (y - horizon + 0.5) / (height - horizon)
                values.append(max(near_m, min(far_m, near_m / t)))
    return values


def image_size(path: Path) -> tuple[int, int]:
    """Width and height of a PNG or JPEG from its header."""
    data = Path(path).read_bytes()
    if data[:8] == b"\x89PNG\r\n\x1a\n":
        return struct.unpack(">II", data[16:24])
    i = 2
    while data[:2] == b"\xff\xd8" and i + 9 < len(data):
        marker, length = data[i + 1], struct.unpack(">H", data[i + 2:i + 4])[0]
        if 0xC0 <= marker <= 0xCF and marker not in (0xC4, 0xC8, 0xCC):
            h, w = struct.unpack(">HH", data[i + 5:i + 9])
            return w, h
        i += 2 + length
    raise ValueError(f"not a PNG or JPEG: {Path(path).name}")


def write_grey_png(path: Path, width: int, height: int, row) -> None:
    """An 8-bit greyscale PNG; row(y) gives the bytes of one row."""
    raw = b"".join(b"\x00" + bytes(row(y)) for y in range(height))

    def chunk(kind: bytes, body: bytes) -> bytes:
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))

    Path(path).write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0))
                           + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


def synthetic_elements(path: Path, width: int, height: int, horizon: float) -> None:
    """Element map (value = SceneElement + 1: 1 sky, 2 sea, 6 trees) matching synthetic_depth: sky
    above the horizon, sea below it, trees in the near bottom-left corner."""
    top, sea = int(height * horizon), int(height * (horizon + 0.15))
    plants = bytes([6] * (width // 4) + [0] * (width - width // 4))

    def row(y):
        if y < top:
            return bytes([1]) * width
        if y < sea:
            return bytes([2]) * width
        return plants if y >= height * 3 // 4 else bytes(width)

    write_grey_png(path, width, height, row)


class MockReconstruct(LocalReconstruct):
    name = "mock"

    def __init__(self, tool: Path, runner: Runner, timeout_s: float, script: list, env: dict | None = None, near_m: float = 3.0, far_m: float = 60.0):
        super().__init__(tool, runner, timeout_s, None, env)
        self._script = list(script)
        self._lock = threading.Lock()
        self.calls = 0
        self.near_m, self.far_m = near_m, far_m

    def describe(self) -> dict:
        return {"provider": self.name, "model": "synthetic depth and scene elements (test)", "runtime": "none", "license": "n/a"}

    def reconstruct(self, job_id: str, request: dict, log: Path | None = None) -> dict:
        with self._lock:
            self.calls += 1
            step = self._script.pop(0) if self._script else "ok"
        if step == "timeout":
            raise ProviderError("timeout", "mock: no answer in time")
        if step == "429":
            raise ProviderError("rate_limited", "mock: 429 Too Many Requests", retry_after_s=0.2)
        if step == "5xx":
            raise ProviderError("server_error", "mock: 503 Service Unavailable")
        if step == "safety":
            raise ProviderError("safety_refusal", "mock: refused by the provider's safety policy")
        if step == "garbage":
            raise ProviderError("invalid_response", "mock: the answer was not the expected JSON")
        if step == "fail":
            raise ProviderError("failed", "mock: processing failed")
        depth = Path(request["output"]).parent / "mock_depth.tiff"
        write_float_tiff(depth, 480, 270, synthetic_depth(480, 270, self.near_m, self.far_m))
        request = {**request, "depth_input": str(depth)}
        if "image" in request and not request.get("no_motion"):
            # Scene elements as the segmentation would give them for the synthetic depth.
            request.pop("segmentation_model", None)
            elements = Path(request["output"]).parent / "mock_elements.png"
            width, height = image_size(request["image"])
            synthetic_elements(elements, width, height, 0.5 if request.get("equirect") or request.get("cylindrical") else 0.25)
            request["element_map"] = str(elements)
        return super().reconstruct(job_id, request, log)
