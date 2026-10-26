"""The scene library as the Studio writes it (SPEC 7.2, pack-format.md, T48).

<library>/<pack_id>/<version>/ are immutable once installed (moved in from .staging with one
rename, then made read-only). <library>/<pack_id>/library.json holds favourite, tags, order, the
trash mark and the place on the globe; the Window only reads it. Trashed packs are deleted after
trash_days, never the one on display.
"""

from __future__ import annotations

import datetime as dt
import json
import math
import os
import re
import shutil
import stat
import threading
from pathlib import Path

VERSION_RE = re.compile(r"[1-9][0-9]{0,8}")
PACK_ID_RE = re.compile(r"[a-z0-9][a-z0-9_-]{0,63}")


def slug(text: str) -> str:
    s = re.sub(r"[^a-z0-9]+", "_", text.lower()).strip("_")
    return (s or "scene")[:40]


def tree_size(path: Path) -> int:
    total = 0
    for root, _dirs, files in os.walk(path):
        for name in files:
            try:
                total += (Path(root) / name).stat().st_size
            except OSError:
                pass
    return total


def _set_writable(path: Path, writable: bool):
    for root, dirs, files in os.walk(path):
        for name in files:
            p = Path(root) / name
            mode = p.stat().st_mode
            p.chmod((mode | stat.S_IWUSR) if writable else (mode & ~(stat.S_IWUSR | stat.S_IWGRP | stat.S_IWOTH)))
        for name in dirs:
            p = Path(root) / name
            mode = p.stat().st_mode
            p.chmod((mode | stat.S_IWUSR) if writable else (mode & ~(stat.S_IWUSR | stat.S_IWGRP | stat.S_IWOTH)))
    mode = path.stat().st_mode
    path.chmod((mode | stat.S_IWUSR) if writable else (mode & ~(stat.S_IWUSR | stat.S_IWGRP | stat.S_IWOTH)))


def manual_place(value):
    """A place the user sets on the library's globe (library.json "place", ui-design-brief.md 6 C):
    None removes it; {"lat", "lon"} (and "source": "manual") is kept to 0.01 degree (about 1 km).
    A place is personal: it is never logged."""
    if value is None:
        return None
    if not isinstance(value, dict) or set(value) - {"lat", "lon", "source"} or value.get("source", "manual") != "manual":
        raise ValueError("place must be null or {lat, lon}")
    lat, lon = value.get("lat"), value.get("lon")
    for v, limit in ((lat, 90), (lon, 180)):
        if isinstance(v, bool) or not isinstance(v, (int, float)) or not math.isfinite(v) or not -limit <= v <= limit:
            raise ValueError("place needs lat within -90..90 and lon within -180..180")
    return {"lat": round(float(lat), 2), "lon": round(float(lon), 2), "source": "manual"}


class Library:
    def __init__(self, root: Path, trash_days: int = 30):
        self.root = root
        self.trash_days = trash_days
        self._lock = threading.Lock()
        root.mkdir(parents=True, exist_ok=True)

    # ---- versions ----
    def versions(self, pack_id: str) -> list[int]:
        d = self.root / pack_id
        if not d.is_dir():
            return []
        return sorted(int(v.name) for v in d.iterdir() if v.is_dir() and VERSION_RE.fullmatch(v.name))

    def next_version(self, pack_id: str) -> int:
        return (max(self.versions(pack_id)) if self.versions(pack_id) else 0) + 1

    def install(self, staged: Path, pack_id: str, version: int) -> Path:
        if not PACK_ID_RE.fullmatch(pack_id):
            raise ValueError(f"invalid pack id {pack_id!r}")
        with self._lock:
            dest = self.root / pack_id / str(version)
            if dest.exists():
                raise FileExistsError(f"{pack_id} version {version} exists (versions never change)")
            dest.parent.mkdir(parents=True, exist_ok=True)
            os.rename(staged, dest)  # same file system: .staging lives inside the library
            _set_writable(dest, False)
            if not (dest.parent / "library.json").exists():
                self._write_meta(pack_id, {"favorite": False, "tags": [], "order": 0, "trashed_at": None})
            return dest

    # ---- metadata (written by the Studio only) ----
    def meta(self, pack_id: str) -> dict:
        try:
            data = json.loads((self.root / pack_id / "library.json").read_text(encoding="utf-8"))
            return data if isinstance(data, dict) else {}
        except (OSError, json.JSONDecodeError):
            return {}

    def _write_meta(self, pack_id: str, data: dict):
        path = self.root / pack_id / "library.json"
        tmp = path.with_suffix(".json.tmp")
        tmp.write_text(json.dumps(data, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")
        os.replace(tmp, path)

    def set_meta(self, pack_id: str, **changes) -> dict:
        if not self.versions(pack_id):
            raise KeyError(pack_id)
        with self._lock:
            data = {"favorite": False, "tags": [], "order": 0, "trashed_at": None, **self.meta(pack_id)}
            for key, value in changes.items():
                if key == "favorite" and not isinstance(value, bool):
                    raise ValueError("favorite must be true or false")
                if key == "tags" and not (isinstance(value, list) and all(isinstance(t, str) and len(t) <= 40 for t in value) and len(value) <= 20):
                    raise ValueError("tags must be up to 20 strings")
                if key == "order" and not isinstance(value, int):
                    raise ValueError("order must be an integer")
                if key in ("switches", "items") and not (isinstance(value, dict) and len(value) <= 256 and
                                                         all(isinstance(k, str) and isinstance(v, bool) for k, v in value.items())):
                    raise ValueError(f"{key} must map ids to true or false")
                if key == "place":
                    value = manual_place(value)
                if key not in ("favorite", "tags", "order", "trashed_at", "switches", "items", "place"):
                    raise ValueError(f"unknown metadata {key}")
                data[key] = value
            self._write_meta(pack_id, data)
            return data

    def trash(self, pack_id: str) -> dict:
        return self.set_meta(pack_id, trashed_at=dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"))

    def restore(self, pack_id: str) -> dict:
        return self.set_meta(pack_id, trashed_at=None)

    # ---- the confirmation list of installed packs (SPEC 5.9 step 6, 14.1) ----
    def items(self, pack_id: str, version: int) -> list[dict]:
        """The pack's elements as imported (provenance), with the user's On/Off from library.json."""
        listed = (self.provenance(pack_id, version).get("import") or {}).get("scene_items") or []
        chosen = self.meta(pack_id).get("items") or {}
        return [{**item, "enabled": chosen.get(item["id"], item.get("enabled", False))} for item in listed]

    def set_items(self, pack_id: str, version: int, values: dict) -> list[dict]:
        """Switches elements On/Off: their effects and sound sources become library.json switches,
        which the Window applies over the pack when it shows it (the pack itself is not changed)."""
        items = {i["id"]: i for i in self.items(pack_id, version)}
        for key, value in values.items():
            if key not in items:
                raise ValueError(f"no item {key}")
            if not isinstance(value, bool):
                raise ValueError(f"{key}: true or false")
        meta = self.meta(pack_id)
        switches, chosen = dict(meta.get("switches") or {}), dict(meta.get("items") or {})
        for key, value in values.items():
            chosen[key] = value
            for effect in items[key].get("motion", []) + items[key].get("sound", []):
                switches[effect] = value
        self.set_meta(pack_id, switches=switches, items=chosen)
        return self.items(pack_id, version)

    def empty_trash(self, displayed: set[str]) -> dict:
        """Deletes every trashed pack now, except one on display (SPEC 14.5: low disk space)."""
        removed, freed = [], 0
        for d in sorted(self.root.iterdir()) if self.root.is_dir() else []:
            if not d.is_dir() or d.name.startswith(".") or d.name in displayed or not self.meta(d.name).get("trashed_at"):
                continue
            size = tree_size(d)
            with self._lock:
                _set_writable(d, True)
                shutil.rmtree(d)
            removed.append(d.name)
            freed += size
        return {"removed": removed, "freed_bytes": freed}

    def trash_bytes(self) -> int:
        return sum(tree_size(d) for d in (self.root.iterdir() if self.root.is_dir() else [])
                   if d.is_dir() and not d.name.startswith(".") and self.meta(d.name).get("trashed_at"))

    def purge(self, displayed: set[str], now: dt.datetime | None = None) -> list[str]:
        """Deletes packs trashed longer than trash_days, except those on display."""
        now = now or dt.datetime.now(dt.timezone.utc)
        removed = []
        for d in sorted(self.root.iterdir()) if self.root.is_dir() else []:
            if not d.is_dir() or d.name.startswith("."):
                continue
            at = self.meta(d.name).get("trashed_at")
            if not at or d.name in displayed:
                continue
            try:
                when = dt.datetime.strptime(at, "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=dt.timezone.utc)
            except ValueError:
                continue
            if now - when >= dt.timedelta(days=self.trash_days):
                with self._lock:
                    _set_writable(d, True)
                    shutil.rmtree(d)
                removed.append(d.name)
        return removed

    # ---- listing ----
    def usage_bytes(self, include_staging: bool = True) -> int:
        total = 0
        if not self.root.is_dir():
            return 0
        for d in self.root.iterdir():
            if d.is_dir() and (include_staging or not d.name.startswith(".")):
                total += tree_size(d)
        return total

    def list(self) -> list[dict]:
        out = []
        for d in sorted(self.root.iterdir()) if self.root.is_dir() else []:
            if not d.is_dir() or d.name.startswith("."):
                continue
            versions = self.versions(d.name)
            if not versions:
                continue
            meta = self.meta(d.name)
            title, depth, origin, quality = d.name, "", "", {}
            try:
                manifest = json.loads((d / str(versions[-1]) / "manifest.json").read_text(encoding="utf-8"))
                title = manifest.get("title") or d.name
                depth = manifest.get("depth_level", "")
                origin = manifest.get("origin", "")
                quality = manifest.get("quality", {})
            except (OSError, json.JSONDecodeError):
                pass
            out.append({"pack_id": d.name, "versions": versions, "title": title, "depth_level": depth, "origin": origin,
                        "quality": quality, "favorite": bool(meta.get("favorite")), "tags": meta.get("tags", []),
                        "order": meta.get("order", 0), "trashed_at": meta.get("trashed_at"), "place": self.place(d.name),
                        "size_bytes": tree_size(d)})
        return out

    def place(self, pack_id: str):
        """The pack's place on the globe as the Window reads it: library.json's "place" when it says
        (None: removed), else the newest version's provenance "place" (source "authored")."""
        meta = self.meta(pack_id)
        if "place" in meta:
            try:
                return manual_place(meta["place"])
            except ValueError:
                pass  # a bad place is as if not there
        versions = self.versions(pack_id)
        try:
            place = self.provenance(pack_id, versions[-1]).get("place") if versions else None
        except (OSError, KeyError, ValueError, AttributeError):
            return None
        if (isinstance(place, dict) and set(place) == {"lat", "lon", "source"} and place["source"] == "authored" and
                all(not isinstance(place[k], bool) and isinstance(place[k], (int, float)) and math.isfinite(place[k]) and -limit <= place[k] <= limit
                    for k, limit in (("lat", 90), ("lon", 180)))):
            return place
        return None

    def provenance(self, pack_id: str, version: int) -> dict:
        if not PACK_ID_RE.fullmatch(pack_id) or version not in self.versions(pack_id):
            raise KeyError(f"{pack_id}@{version}")
        d = self.root / pack_id / str(version)
        manifest = json.loads((d / "manifest.json").read_text(encoding="utf-8"))
        name = manifest.get("provenance_file")
        if not name:
            return {}
        return json.loads((d / name).read_text(encoding="utf-8"))
