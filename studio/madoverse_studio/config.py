"""Studio settings (JSON) and the paths it shares with the Window."""

from __future__ import annotations

import json
import os
from dataclasses import dataclass, field
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]


def _env_dir(name: str, fallback: Path) -> Path:
    value = os.environ.get(name)
    return Path(value) if value else fallback


def runtime_dir() -> Path:
    """Where the shared secret lives: $XDG_RUNTIME_DIR/madoverse (the Window reads the same path)."""
    base = os.environ.get("XDG_RUNTIME_DIR")
    if base:
        return Path(base) / "madoverse"
    return Path("/tmp") / f"madoverse-{os.getuid()}"


@dataclass
class StudioConfig:
    # SPEC 16.3 keys (studio.json): listen.port, max_auto_retries, library_quota_gb, import_dir,
    # work_dir, min_free_disk_gb, trash_retention_days; phase-2 keys are accepted and unused.
    library_dir: Path
    state_dir: Path                    # jobs.sqlite3, studio.lock
    work_dir: Path                     # work/<job>/ (SPEC 16.3 work_dir)
    import_dir: Path                   # the import folder (SPEC 2.1)
    screens_path: Path
    port: int = 8766
    window_url: str = "http://127.0.0.1:8765"
    import_tool: Path = REPO_ROOT / "build" / "madoverse-import"
    window_tool: Path = REPO_ROOT / "build" / "madoverse-window"
    model_path: Path | None = None     # default: the import tool's (local/models/midas_v21_small.onnx)
    # Scene elements for the procedural motion of photos (SPEC 5.6; ADE20K-trained, personal use
    # only: docs/dependencies.md). Default: local/models/ade20k_mobilenetv2dilated_c1.onnx when present.
    segmentation_model_path: Path | None = None
    # The ambient sound library (SPEC 5.9): synthesized by madoverse-make-sounds on first use; add
    # licensed recordings to its library.json (docs/madoverse/import-studio.md).
    sound_library_dir: Path = Path("sounds")
    sounds_tool: Path = REPO_ROOT / "build" / "madoverse-make-sounds"
    quota_bytes: int = 8 * 2**30       # library plus unapproved packs (library_quota_gb 8)
    min_free_bytes: int = 3 * 2**30    # never start an import that would leave less free (min_free_disk_gb 3)
    nice: int = 10                     # SPEC 3.2: the Studio's work yields to the Window
    trash_days: int = 30
    loop_length_s: float = 30.0        # SPEC 2.1: default 30 s, 10..120 s
    default_hfov_deg: float = 65.0     # a phone's main camera in 16:9, when nothing better is known
    crop_hfov_360_deg: float = 100.0   # the front view of a 360x180 source
    long_edge: int = 1920
    long_edge_360: int = 3840
    layers: int = 3
    near_m: float = 3.0
    far_m: float = 60.0
    preset: str = "medium"
    depth_adapter: str = "midas_small_opencv"  # providers.depth.adapter; mock: a synthetic depth (tests)
    mock_script: list = field(default_factory=list)  # failures the mock provider injects, in order
    provider_timeout_s: float = 3600.0
    retry_backoff_s: float = 5.0
    max_attempts: int = 3              # 1 + max_auto_retries (2)
    preview_env: dict = field(default_factory=dict)  # extra environment for the renderer (tests: software GL)

    def segmentation_model(self) -> Path | None:
        path = self.segmentation_model_path or REPO_ROOT / "local" / "models" / "ade20k_mobilenetv2dilated_c1.onnx"
        return path if path.is_file() else None

    @property
    def jobs_db(self) -> Path:
        return self.state_dir / "jobs.sqlite3"

    @property
    def staging_dir(self) -> Path:
        return self.library_dir / ".staging"

    @property
    def secret_path(self) -> Path:
        return runtime_dir() / "studio.secret"


_PHASE2_KEYS = {"confirm_expiry_h", "confirm_keyframe", "keep_voice_audio"}


def load_config(path: str | None = None) -> StudioConfig:
    """Defaults, then $XDG_CONFIG_HOME/madoverse/studio.json (or `path`)."""
    home = Path.home()
    config_home = _env_dir("XDG_CONFIG_HOME", home / ".config")
    state_home = _env_dir("XDG_STATE_HOME", home / ".local" / "state")
    data_home = _env_dir("XDG_DATA_HOME", home / ".local" / "share")
    cache_home = _env_dir("XDG_CACHE_HOME", home / ".cache")
    cfg = StudioConfig(
        library_dir=data_home / "madoverse" / "library",
        state_dir=state_home / "madoverse" / "studio",
        work_dir=cache_home / "madoverse" / "work",
        import_dir=home / "Madoverse" / "import",
        screens_path=config_home / "madoverse" / "screens.json",
        sound_library_dir=data_home / "madoverse" / "sounds",
    )
    file = Path(path) if path else config_home / "madoverse" / "studio.json"
    if not file.exists():
        return cfg
    data = json.loads(file.read_text(encoding="utf-8"))
    if not isinstance(data, dict):
        raise ValueError(f"{file}: expected an object")

    def number(key, value, low, high):
        if not isinstance(value, (int, float)) or isinstance(value, bool) or not low <= value <= high:
            raise ValueError(f"{file}: {key} must be a number {low}..{high}")
        return value

    for key, value in data.items():
        if key == "schema_version":
            if value != 1:
                raise ValueError(f"{file}: schema_version must be 1")
        elif key == "listen":
            if not isinstance(value, dict) or value.get("host", "127.0.0.1") not in ("127.0.0.1", "localhost"):
                raise ValueError(f"{file}: listen.host must be loopback (SPEC 7.2)")
            cfg.port = int(number("listen.port", value.get("port", cfg.port), 1, 65535))
        elif key == "compute_host":
            if value != "local":
                raise ValueError(f"{file}: compute_host other than local is not part of phase 1")
        elif key == "default_depth_level":
            if value != "D2":
                raise ValueError(f"{file}: imports make D2 packs")
        elif key == "max_concurrent_jobs":
            if value != 1:
                raise ValueError(f"{file}: one job at a time (max_concurrent_jobs 1)")
        elif key == "max_auto_retries":
            cfg.max_attempts = 1 + int(number(key, value, 0, 10))
        elif key == "library_quota_gb":
            cfg.quota_bytes = int(number(key, value, 0, 100000) * 2**30)
        elif key == "min_free_disk_gb":
            cfg.min_free_bytes = int(number(key, value, 0, 100000) * 2**30)
        elif key == "trash_retention_days":
            cfg.trash_days = int(number(key, value, 1, 3650))
        elif key in _PHASE2_KEYS:
            continue
        elif hasattr(cfg, key) and not key.startswith("_"):
            current = getattr(cfg, key)
            if isinstance(current, Path) or key in ("model_path", "segmentation_model_path"):
                value = Path(os.path.expanduser(value)) if value else None
            setattr(cfg, key, value)
        else:
            raise ValueError(f"{file}: unknown key {key!r}")
    if not 10 <= cfg.loop_length_s <= 120:
        raise ValueError("loop_length_s must be 10..120")
    if cfg.depth_adapter not in ("midas_small_opencv", "mock"):
        raise ValueError("depth_adapter must be midas_small_opencv or mock")
    return cfg
