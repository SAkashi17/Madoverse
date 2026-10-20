"""What the Studio reads from the Window: its status (SPEC 7.2: the Studio only reads it)."""

from __future__ import annotations

import json
import urllib.error
import urllib.request


def status(window_url: str, timeout: float = 2.0) -> dict | None:
    try:
        with urllib.request.urlopen(window_url.rstrip("/") + "/api/v1/status", timeout=timeout) as r:
            return json.loads(r.read().decode("utf-8"))
    except (urllib.error.URLError, OSError, ValueError):
        return None


def displayed_packs(window_url: str) -> set[str] | None:
    """Pack ids on display (the active scene); None when the Window cannot be asked."""
    s = status(window_url)
    if s is None:
        return None
    scene = s.get("scene") or {}
    return {scene["pack_id"]} if scene.get("pack_id") else set()
