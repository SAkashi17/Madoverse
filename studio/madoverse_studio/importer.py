"""The import path (SPEC 5.0): stages I1-I7 of import jobs, one job at a time.

Each stage's result is stored with the job when the stage completes; a stage that was running
when the Studio stopped starts again from scratch (its outputs are rewritten), so a restart
resumes at the first unfinished stage (SPEC 2.3, T38). Decisions the user must take (a shorter
loop than asked, the front of a 360 video, a photo's projection, a photo that fails the image
checks) stop the job in needs_decision; the answer continues it at the same stage.

Photos (M9): I4 settles the projection (perspective, cylindrical, 360x180) and runs the image
checks (SPEC 5.4); a tilted horizon is levelled and checked again, other failures are the user's
call, and what was accepted stays in the result and the provenance. I5 gives the reconstruction
the scene elements (the local segmentation model) for procedural motion (SPEC 5.6, motion.json).
"""

from __future__ import annotations

import datetime as dt
import json
import math
import shutil
import threading
import time
from pathlib import Path

from . import VERSION
from .config import StudioConfig
from .jobs import IMPORT_STAGES, JobStore, TransitionError
from .library import Library, slug
from .providers import LocalReconstruct, MockReconstruct, ProviderError
from .tools import Runner, ToolError

NS = 1_000_000_000
VIDEO_EXT = {".mp4", ".mov", ".m4v", ".mkv", ".webm", ".avi", ".mts", ".m2ts"}
IMAGE_EXT = {".jpg", ".jpeg", ".png", ".tif", ".tiff", ".webp", ".heic", ".heif"}  # HEIC and HEIF: read on macOS (madoverse-import)
PROJECTIONS = ("perspective", "cylindrical", "equirectangular")
CHECK_LABELS = {"resolution": "pixels per degree", "horizon_tilt": "horizon tilt (degrees)", "sharpness_far": "sharpness, far half",
                "sharpness_near": "sharpness, near half", "exposure_clipping": "clipped pixels", "panorama_seam": "0/360 seam SSIM",
                "near_people": "people near the camera"}


class StageFailure(Exception):
    pass


class NeedsDecision(Exception):
    def __init__(self, payload: dict):
        super().__init__(payload.get("question", "decision"))
        self.payload = payload


def _rmtree(path: Path):
    if path.exists():
        for p in [path, *path.rglob("*")]:
            try:
                p.chmod(p.stat().st_mode | 0o200)
            except OSError:
                pass
        shutil.rmtree(path, ignore_errors=True)


class Importer:
    def __init__(self, cfg: StudioConfig, store: JobStore, library: Library, runner: Runner, window=None):
        self.cfg, self.store, self.library, self.runner, self.window = cfg, store, library, runner, window
        env = dict(cfg.preview_env)
        if cfg.depth_adapter == "mock":
            self.provider = MockReconstruct(cfg.import_tool, runner, cfg.provider_timeout_s, cfg.mock_script, env, cfg.near_m, cfg.far_m)
        else:
            self.provider = LocalReconstruct(cfg.import_tool, runner, cfg.provider_timeout_s, cfg.model_path, env)
        self._wake = threading.Event()
        self._stop = threading.Event()
        self._thread: threading.Thread | None = None
        self.active: str | None = None

    # ---- lifecycle ----
    def recover(self):
        """After a restart: jobs that were running wait in suspended and resume (SPEC 2.3)."""
        for job in self.store.in_states(("running",)):
            self.store.transition(job["id"], "suspended", reason="studio_restarted", message=f"resume at {job['stage'] or 'I1'}")

    def start(self):
        self.recover()
        self._thread = threading.Thread(target=self._loop, name="importer", daemon=True)
        self._thread.start()

    def stop(self):
        self._stop.set()
        self._wake.set()
        if self.active:
            self.runner.cancel(self.active)
        if self._thread:
            self._thread.join(timeout=10)

    def wake(self):
        self._wake.set()

    # ---- requests ----
    def submit(self, path: Path, rights: dict, params: dict) -> dict:
        path = path.resolve()
        if not path.is_file():
            raise ValueError(f"no such file: {path.name}")
        if path.suffix.lower() not in VIDEO_EXT | IMAGE_EXT:
            raise ValueError(f"not a video or photo: {path.name}")
        if rights.get("confirmed") is not True:
            raise ValueError("confirm that you shot the material or may use it (rights)")
        if not (rights.get("author") or rights.get("url")):
            raise ValueError("give the author or a URL of the material")
        if not rights.get("license"):
            raise ValueError("give the licence or terms (e.g. own recording)")
        allowed = {"title", "loop_length_s", "segment_start_s", "hfov_deg", "front_azimuth_deg", "audio", "auto_accept", "layers",
                   "projection", "vfov_deg", "motion", "save_as", "photo_depth"}
        unknown = set(params) - allowed
        if unknown:
            raise ValueError(f"unknown parameters: {', '.join(sorted(unknown))}")
        if "loop_length_s" in params and not 10 <= float(params["loop_length_s"]) <= 120:
            raise ValueError("loop length must be 10..120 s")
        if params.get("audio", "source") not in ("source", "none"):
            raise ValueError("audio must be source or none")
        if params.get("projection", "perspective") not in PROJECTIONS:
            raise ValueError("projection must be perspective, cylindrical or equirectangular")
        if not isinstance(params.get("motion", True), bool):
            raise ValueError("motion must be true or false")
        if params.get("save_as", "d2") not in ("d2", "d0"):
            raise ValueError("save_as must be d2 or d0")
        # A photo as it is (the user, 2026-10-26; the default) or with its depth estimated (SPEC 5.0).
        if params.get("photo_depth", "flat") not in ("flat", "estimated"):
            raise ValueError("photo_depth must be flat or estimated")
        source = {"path": str(path), "name": path.name, "size_bytes": path.stat().st_size,
                  "rights": {"confirmed": True, "author": rights.get("author", ""), "url": rights.get("url", ""),
                             "license": rights["license"], "note": rights.get("note", ""),
                             "confirmed_on": dt.date.today().isoformat(),
                             "origin": rights.get("origin", "own_recording")}}
        job = self.store.create("import", "queued", source, params)
        self.wake()
        return job

    def decide(self, job_id: str, values: dict) -> dict:
        job = self.store.get(job_id)
        if job is None:
            raise KeyError(job_id)
        allowed = set(job["decision"].get("fields", []))
        unknown = set(values) - allowed
        if unknown:
            raise ValueError(f"not part of this decision: {', '.join(sorted(unknown))}")
        params = {**job["params"], **values, "decided_" + job["decision"].get("question", "x"): True}
        job = self.store.transition(job_id, "running", expect=("needs_decision",), params=params, decision={}, message="decision received")
        self.wake()
        return job

    def cancel(self, job_id: str) -> dict:
        job = self.store.transition(job_id, "cancelled", reason="cancelled by the user")
        self.runner.cancel(job_id)
        self._cleanup(job_id, keep_previews=False)
        return job

    def discard(self, job_id: str) -> dict:
        job = self.store.transition(job_id, "discarded", expect=("preview_ready", "needs_decision"), reason="discarded by the user")
        self._cleanup(job_id, keep_previews=False)
        return job

    def approve(self, job_id: str) -> dict:
        job = self.store.get(job_id)
        if job is None:
            raise KeyError(job_id)
        if job["state"] != "preview_ready":
            raise TransitionError(f"job {job_id} is {job['state']}, not preview_ready")
        result = job["result"]
        staged = self.cfg.staging_dir / job_id / "pack"
        dest = self.library.install(staged, result["pack_id"], result["version"])
        job = self.store.transition(job_id, "installed", expect=("preview_ready",), message=f"installed {dest.parent.name}@{dest.name}",
                                    result={**result, "installed": True})
        self._cleanup(job_id, keep_previews=True)
        return job

    # ---- worker ----
    def _loop(self):
        while not self._stop.is_set():
            job = self._next()
            if job is None:
                self._wake.wait(1.0)
                self._wake.clear()
                continue
            self.active = job["id"]
            try:
                self._execute(job["id"])
            finally:
                self.active = None
                self.runner.forget(job["id"])

    def _next(self) -> dict | None:
        for job in self.store.in_states(("running",)):
            return job  # continued after a decision
        now = time.time()
        for job in self.store.in_states(("suspended",)):
            resume_at = job["decision"].get("resume_at", 0) if job["reason"].startswith("retry") else 0
            if job["reason"] == "studio_restarted" or (job["reason"].startswith("retry") and now >= resume_at):
                try:
                    attempt = job["attempt"] + (1 if job["reason"].startswith("retry") else 0)
                    return self.store.transition(job["id"], "running", expect=("suspended",), attempt=attempt, decision={},
                                                 message=f"resumed ({job['reason']})")
                except TransitionError:
                    continue
        for job in self.store.in_states(("queued",)):
            try:
                return self.store.transition(job["id"], "running", expect=("queued",), stage="I1", attempt=1, message="started")
            except TransitionError:
                continue
        return None

    def _execute(self, job_id: str):
        job = self.store.get(job_id)
        work = self.cfg.work_dir / job_id
        work.mkdir(parents=True, exist_ok=True)
        for stage in IMPORT_STAGES:
            job = self.store.get(job_id)
            if job["state"] != "running":
                self._after_stop(job_id)
                return
            if stage in job["stage_results"]:
                continue
            if stage in ("I2", "I3") and job["stage_results"].get("I1", {}).get("kind") == "photo":
                self.store.update(job_id, stage=stage, stage_results={**job["stage_results"], stage: {"skipped": "photo"}})
                continue
            self.store.update(job_id, stage=stage, message=f"{stage} started")
            started = time.monotonic()
            try:
                result = getattr(self, "_" + stage)(job, work)
            except NeedsDecision as d:
                self._safe_transition(job_id, "needs_decision", decision=d.payload, message=d.payload.get("question", ""))
                return
            except StageFailure as e:
                self._fail(job_id, f"{stage}: {e}")
                return
            except ProviderError as e:
                self._provider_error(job_id, stage, e)
                return
            except ToolError as e:
                if e.kind == "cancelled" or self.runner.cancelled(job_id):
                    self._after_stop(job_id)
                    return
                self._fail(job_id, f"{stage}: {e}")
                return
            except Exception as e:  # noqa: BLE001 - a job must end with a reason, never hang in running
                self._fail(job_id, f"{stage}: internal error: {e!r}")
                return
            job = self.store.get(job_id)
            if job["state"] != "running":
                self._after_stop(job_id)
                return  # cancelled meanwhile
            timings = {**job["timings"], stage: round((time.monotonic() - started) * 1000)}
            self.store.update(job_id, stage_results={**job["stage_results"], stage: result}, timings=timings, message=f"{stage} done")
        job = self.store.get(job_id)
        summary = self._summary(job)
        self._safe_transition(job_id, "preview_ready", result=summary, message=f"preview ready: {summary['pack_id']}@{summary['version']}")

    def _after_stop(self, job_id: str):
        """The job left `running` while this worker ran a stage. A cancel cleaned up at once (cancel()),
        but the stage or its tool, killed then, may have written more before it ended: clean up again
        now that it has (a cancelled job leaves nothing behind)."""
        job = self.store.get(job_id)
        if job and job["state"] == "cancelled":
            self._cleanup(job_id, keep_previews=False)

    def _safe_transition(self, job_id: str, to_state: str, **fields):
        try:
            self.store.transition(job_id, to_state, expect=("running",), **fields)
        except TransitionError:
            pass  # cancelled while the stage ran

    def _fail(self, job_id: str, reason: str):
        try:
            self.store.transition(job_id, "failed", expect=("running",), reason=reason)
        except TransitionError:
            return
        self._cleanup(job_id, keep_previews=False)

    def _provider_error(self, job_id: str, stage: str, e: ProviderError):
        job = self.store.get(job_id)
        if e.kind == "safety_refusal":
            self._fail(job_id, f"{stage}: provider refused (safety_refusal): {e}")
        elif e.retryable and job["attempt"] < self.cfg.max_attempts:
            delay = e.retry_after_s if e.retry_after_s is not None else self.cfg.retry_backoff_s * 2 ** (job["attempt"] - 1)
            self._safe_transition(job_id, "suspended", reason=f"retry:{e.kind}", decision={"resume_at": time.time() + delay},
                                  message=f"{stage}: {e.kind}: {e}; retry {job['attempt'] + 1} in {delay:.1f} s")
            threading.Timer(delay, self.wake).start()
        else:
            self._fail(job_id, f"{stage}: {e.kind} after {job['attempt']} attempt(s): {e}")

    def _cleanup(self, job_id: str, keep_previews: bool):
        _rmtree(self.cfg.staging_dir / job_id)
        work = self.cfg.work_dir / job_id
        if not work.exists():
            return
        if keep_previews:
            for child in work.iterdir():
                if child.name not in ("I7", "tools.log"):
                    _rmtree(child) if child.is_dir() else child.unlink(missing_ok=True)
        else:
            _rmtree(work)

    def _tool(self, job: dict, args: list, work: Path, timeout: float | None = None) -> dict:
        return self.runner.json(job["id"], [str(self.cfg.import_tool), *map(str, args)], timeout=timeout or self.cfg.provider_timeout_s,
                                log=work / "tools.log", env=self.cfg.preview_env or None)

    # ---- I1: survey ----
    def _I1(self, job: dict, work: Path) -> dict:
        src = Path(job["source"]["path"])
        if not src.is_file():
            raise StageFailure(f"the source is gone: {src.name}")
        survey = self._tool(job, ["probe", src], work, timeout=600)
        if survey.get("problems"):
            raise StageFailure("the source cannot be imported: " + "; ".join(survey["problems"]))
        kind = "photo" if survey["kind"] == "image" else ("360" if survey.get("equirectangular") else "video")
        # Room for the work and the pack (SPEC 5.0: never start without space).
        loop_s = min(float(job["params"].get("loop_length_s", self.cfg.loop_length_s)), int(survey.get("duration_ns", "0")) / NS or 30)
        megabits = 60 if kind == "360" else 25
        estimate = 200 * 2**20 if kind == "photo" else int(loop_s * megabits * 1e6 / 8 * 3 + 300 * 2**20)
        free = shutil.disk_usage(self.cfg.library_dir).free
        if free - estimate < self.cfg.min_free_bytes:
            trash = self.library.trash_bytes()
            hint = f"; emptying the trash frees {trash / 2**30:.1f} GB (control page)" if trash else ""
            raise StageFailure(f"not enough free space: {free / 2**30:.1f} GB free, about {estimate / 2**30:.1f} GB needed plus "
                               f"{self.cfg.min_free_bytes / 2**30:.0f} GB kept free{hint}")
        used = self.library.usage_bytes()
        if used + estimate > self.cfg.quota_bytes:
            raise StageFailure(f"library quota reached: {used / 2**30:.1f} of {self.cfg.quota_bytes / 2**30:.0f} GB used")
        return {"survey": survey, "kind": kind, "estimate_bytes": estimate}

    # ---- I2: still segment, loop and seam ----
    def _unusable(self, job: dict, why: str, segments: list) -> NeedsDecision | StageFailure:
        """SPEC 14.5: a clip without a usable still segment: choose another segment, keep it as a flat
        video (D0, no depth) or cancel. 360 clips and automatic runs just fail with the reason."""
        if job["stage_results"]["I1"]["kind"] == "360" or job["params"].get("auto_accept") or job["params"].get("decided_unusable"):
            return StageFailure(why)
        return NeedsDecision({"question": "unusable", "fields": ["save_as", "segment_start_s"], "choices": {"save_as": ["d0", "d2"]},
                              "message": f"{why}. Keep it as a flat video without depth (D0), choose another start, or cancel.",
                              "defaults": {"save_as": "d0"}, "segments_s": [[a / NS, b / NS] for a, b in segments]})

    def _I2(self, job: dict, work: Path) -> dict:
        src = job["source"]["path"]
        params = job["params"]
        want = float(params.get("loop_length_s", self.cfg.loop_length_s))
        if params.get("save_as") == "d0":
            # A flat video (SPEC 14.5): the asked length from the asked start, no stillness needed.
            duration = int(job["stage_results"]["I1"]["survey"].get("duration_ns", "0"))
            start = int(float(params.get("segment_start_s", 0)) * NS)
            if not 0 <= start < duration - 2 * NS:
                raise StageFailure(f"start {start / NS:.1f} s leaves less than 2 s of the clip")
            length = min(int(want * NS), duration - start)
            crossfade = NS if length >= 4 * NS else 0
            if crossfade and start + length + crossfade > duration:
                length -= crossfade
            return {"start_ns": start, "length_ns": length, "crossfade_ns": crossfade, "stabilize": False, "seam_similarity": None,
                    "segment_ns": [start, start + length], "cuts": None, "max_rms_px": None, "d0": True}
        base = ["motion", src, "--loop-min-ns", 10 * NS, "--loop-max-ns", int(want * NS), "--min-segment-ns", 10 * NS]
        motion = self._tool(job, base, work)
        stabilize = False
        if not motion["segments"]:
            # Small shakes are stabilised (SPEC 5.0); larger motion leaves nothing to use.
            relaxed = self._tool(job, [*base, "--rms-limit", 1.5, "--drift-limit", 8], work)
            if not relaxed["segments"]:
                raise self._unusable(job, f"no still segment of 10 s or more (camera motion up to {motion['max_rms_px']:.2f} px per frame "
                                          f"at 1080p, {motion['cuts']} scene cuts)", [])
            motion, stabilize = relaxed, True
        segments = [(int(s["start_ns"]), int(s["end_ns"])) for s in motion["segments"]]
        if "segment_start_s" in params:
            start = int(float(params["segment_start_s"]) * NS)
            seg = next(((a, b) for a, b in segments if a <= start < b), None)
            if seg is None:
                raise self._unusable(job, f"{params['segment_start_s']} s is not inside a still segment", segments)
        else:
            seg = segments[0]
            start = seg[0]
        available = seg[1] - start
        if available < 10 * NS:
            raise self._unusable(job, f"the still segment is only {available / NS:.1f} s (10 s at least)", segments)
        length = min(int(want * NS), available)
        if length < int(want * NS) - NS // 2 and not params.get("auto_accept") and not params.get("decided_segment"):
            raise NeedsDecision({"question": "segment", "fields": ["loop_length_s", "segment_start_s"],
                                 "message": f"The longest still segment allows a {length / NS:.1f} s loop ({want:.0f} s asked).",
                                 "defaults": {"loop_length_s": math.floor(length / NS * 10) / 10, "segment_start_s": start / NS},
                                 "segments_s": [[a / NS, b / NS] for a, b in segments]})
        crossfade = 0
        similarity = None
        seam = next((l for l in motion["loops"] if seg[0] <= int(l["start_ns"]) < seg[1] and int(l["start_ns"]) + int(l["length_ns"]) <= seg[1]
                     and abs(int(l["length_ns"]) - length) <= NS), None)
        same_start = seam is not None and ("segment_start_s" not in params or abs(int(seam["start_ns"]) - start) < NS // 10)
        if seam and seam["similarity"] >= 0.95 and same_start:
            start, length, similarity = int(seam["start_ns"]), int(seam["length_ns"]), seam["similarity"]
        else:
            # No seam that passes on its own: a 1 s crossfade of the tail into the head (SPEC 5.0 I3).
            crossfade = NS
            if available < length + crossfade:
                length = available - crossfade
            similarity = seam["similarity"] if seam else None
        return {"start_ns": start, "length_ns": length, "crossfade_ns": crossfade, "stabilize": stabilize,
                "seam_similarity": similarity, "segment_ns": list(seg), "cuts": motion["cuts"], "max_rms_px": motion["max_rms_px"]}

    # ---- I3: normalisation ----
    def _I3(self, job: dict, work: Path) -> dict:
        sel = job["stage_results"]["I2"]
        kind = job["stage_results"]["I1"]["kind"]
        survey = job["stage_results"]["I1"]["survey"]
        out = work / "I3"
        _rmtree(out)
        out.mkdir(parents=True)
        crossfade = sel["crossfade_ns"]
        for attempt in (0, 1):
            clip = out / "clip.mp4"
            clip.unlink(missing_ok=True)
            audio = out / "ambience.wav"
            audio.unlink(missing_ok=True)
            args = ["normalize", "--input", job["source"]["path"], "--output", clip, "--start-ns", sel["start_ns"],
                    "--end-ns", sel["start_ns"] + sel["length_ns"] + crossfade, "--crossfade-ns", crossfade,
                    "--long-edge", self.cfg.long_edge_360 if kind == "360" else self.cfg.long_edge, "--preset", self.cfg.preset]
            if kind == "360":
                args.append("--equirect")
            if sel["stabilize"]:
                args.append("--stabilize")
            want_audio = job["params"].get("audio", "source") == "source" and survey.get("audio")
            if want_audio:
                args += ["--audio-output", audio]
            report = self._tool(job, args, work)
            if report["seam_ssim"] >= 0.95 or crossfade or sel.get("d0"):
                break
            crossfade = NS  # the seam failed after all: crossfade it (once)
        # Check again what came out (SPEC 5.0 I3): timing, length, motion, seam.
        probe = self._tool(job, ["probe", clip], work)
        frame_ns = report["fps"][1] * NS / report["fps"][0]
        if abs(int(probe["duration_ns"]) - int(report["duration_ns"])) > frame_ns or probe["variable_frame_rate"]:
            raise StageFailure(f"normalised clip timing is off ({probe['duration_ns']} ns, expected {report['duration_ns']} ns)")
        if sel.get("d0"):  # a flat video: the seam and stillness are reported, not required
            return {"clip": str(clip), "audio": str(audio) if audio.exists() else None, "report": report,
                    "crossfade_ns": crossfade, "seam_ssim": report["seam_ssim"], "fov_scale": report["fov_scale"]}
        if report["seam_ssim"] < 0.95:
            raise StageFailure(f"loop seam SSIM {report['seam_ssim']:.3f} below 0.95 even with a crossfade")
        recheck = self._tool(job, ["motion", clip, "--min-segment-ns", max(NS, int(report["duration_ns"]) - 2 * int(frame_ns))], work)
        if recheck["cuts"] or not recheck["segments"]:
            raise StageFailure(f"the normalised clip is not still throughout (motion up to {recheck['max_rms_px']:.2f} px, {recheck['cuts']} cuts)")
        return {"clip": str(clip), "audio": str(audio) if audio.exists() else None, "report": report,
                "crossfade_ns": crossfade, "seam_ssim": report["seam_ssim"], "fov_scale": report["fov_scale"]}

    # ---- I4: field of view and facing ----
    def _I4(self, job: dict, work: Path) -> dict:
        params = job["params"]
        kind = job["stage_results"]["I1"]["kind"]
        survey = job["stage_results"]["I1"]["survey"]
        if kind == "photo":
            return self._I4_photo(job, work, survey)
        if kind == "360":
            if "front_azimuth_deg" not in params and not params.get("auto_accept"):
                raise NeedsDecision({"question": "front", "fields": ["front_azimuth_deg"],
                                     "message": "Which azimuth of the 360 video is the front (0 = centre of the picture, + right)? "
                                                "The horizon is taken as level.",
                                     "defaults": {"front_azimuth_deg": 0}})
            azimuth = float(params.get("front_azimuth_deg", 0))
            if not -120 <= azimuth <= 120:
                raise StageFailure("the front azimuth must be within +-120 degrees of the picture's centre")
            return {"hfov_deg": self.cfg.crop_hfov_360_deg, "hfov_source": "specified", "front_azimuth_deg": azimuth}
        # SPEC 5.0 I4: metadata, then the user's value, then an estimate.
        if survey.get("hfov_from_metadata"):
            hfov, source = float(survey["hfov_from_metadata"]), "metadata"
        elif "hfov_deg" in params:
            hfov, source = float(params["hfov_deg"]), "user"
        else:
            hfov, source = self.cfg.default_hfov_deg, "estimated"
        if not 10 <= hfov <= 150:
            raise StageFailure(f"field of view {hfov:.1f} degrees is not plausible")
        scale = job["stage_results"].get("I3", {}).get("fov_scale", 1) or 1
        if scale != 1:  # the stabilising crop narrows the view
            hfov = math.degrees(2 * math.atan(math.tan(math.radians(hfov) / 2) * scale))
        return {"hfov_deg": hfov, "hfov_source": source, "front_azimuth_deg": None}

    def _I4_photo(self, job: dict, work: Path, survey: dict) -> dict:
        """Projection, field of view and the image checks of a photo or panorama (SPEC 5.0 I4, 5.4)."""
        params = job["params"]
        auto = params.get("auto_accept")
        width, height = int(survey.get("width", 0)), int(survey.get("height", 0))
        projection = params.get("projection")
        if projection is None:
            wide = bool(survey.get("equirectangular")) or (height > 0 and width / height >= 2.5)
            if wide and not auto and not params.get("decided_projection"):
                raise NeedsDecision({"question": "projection", "fields": ["projection", "hfov_deg", "vfov_deg", "front_azimuth_deg"],
                                     "message": "Is this picture a 360x180 panorama (equirectangular), a cylindrical panorama "
                                                "(give its horizontal and vertical field of view) or an ordinary photo (perspective)?",
                                     "choices": {"projection": list(PROJECTIONS)},
                                     "defaults": {"projection": "equirectangular" if survey.get("equirectangular") else "cylindrical",
                                                  "hfov_deg": 180, "vfov_deg": round(180 * height / max(width, 1), 1), "front_azimuth_deg": 0}})
            projection = "equirectangular" if survey.get("equirectangular") else "perspective"
        if projection not in PROJECTIONS:
            raise StageFailure(f"unknown projection {projection}")
        result = {"projection": projection, "front_azimuth_deg": None, "vfov_deg": None, "roll_deg": 0.0}
        if projection == "equirectangular":
            if abs(width - 2 * height) > 1:
                raise StageFailure(f"a 360x180 panorama is 2:1, this picture is {width}x{height}")
            azimuth = float(params.get("front_azimuth_deg", 0))
            if not -180 <= azimuth <= 180:
                raise StageFailure("the front azimuth must be within +-180 degrees")
            result.update(hfov_deg=self.cfg.crop_hfov_360_deg, hfov_source="specified", front_azimuth_deg=azimuth)
        elif projection == "cylindrical":
            if "hfov_deg" not in params or "vfov_deg" not in params:
                if auto or params.get("decided_panorama_fov"):
                    raise StageFailure("a cylindrical panorama needs its horizontal and vertical field of view (hfov_deg, vfov_deg)")
                raise NeedsDecision({"question": "panorama_fov", "fields": ["hfov_deg", "vfov_deg"],
                                     "message": "Give the panorama's horizontal and vertical field of view in degrees.",
                                     "defaults": {"hfov_deg": 180, "vfov_deg": round(180 * height / max(width, 1), 1)}})
            hfov, vfov = float(params["hfov_deg"]), float(params["vfov_deg"])
            if not (30 <= hfov <= 360 and 10 <= vfov <= 160):
                raise StageFailure(f"a cylindrical panorama of {hfov:.0f} x {vfov:.0f} degrees is not plausible (30..360 x 10..160)")
            result.update(hfov_deg=hfov, hfov_source="user", vfov_deg=vfov)
        else:
            if survey.get("hfov_from_metadata"):
                hfov, source = float(survey["hfov_from_metadata"]), "metadata"
            elif "hfov_deg" in params:
                hfov, source = float(params["hfov_deg"]), "user"
            else:
                hfov, source = self.cfg.default_hfov_deg, "estimated"
            if not 10 <= hfov <= 150:
                raise StageFailure(f"field of view {hfov:.1f} degrees is not plausible")
            result.update(hfov_deg=hfov, hfov_source=source)
        # SPEC 5.4: resolution, horizon, sharpness, exposure, 360 edges, people (with the model).
        args = ["inspect", job["source"]["path"], "--projection", projection, "--hfov", 360 if projection == "equirectangular" else result["hfov_deg"]]
        model = self.cfg.segmentation_model()
        if model and self.cfg.depth_adapter != "mock":
            args += ["--segmentation-model", model]
        checks = self._tool(job, args, work)
        before = None
        tilt = next((c for c in checks["checks"] if c["name"] == "horizon_tilt"), None)
        if projection == "perspective" and tilt and tilt["state"] == "fail" and abs(tilt["value"]) <= 10:
            # Levelled, then checked again (the reconstruction levels the same way).
            before, result["roll_deg"] = checks, float(tilt["value"])
            checks = self._tool(job, [*args, "--roll-deg", tilt["value"]], work)
        failed = [c for c in checks["checks"] if c["state"] == "fail"]
        result["image_checks"] = {"pass": checks["pass"], "checks": checks["checks"],
                                  "levelled_from": before and next(c for c in before["checks"] if c["name"] == "horizon_tilt")}
        if failed and not auto and not params.get("decided_image"):
            described = "; ".join(f"{CHECK_LABELS.get(c['name'], c['name'])} {c['value']:.3g} (limit {c['threshold']:.3g})" for c in failed)
            raise NeedsDecision({"question": "image", "fields": [], "checks": failed,
                                 "message": f"The picture does not pass the image checks: {described}. Continue anyway (the result keeps "
                                            "these measurements) or cancel."})
        result["image_checks"]["accepted_failures"] = [c["name"] for c in failed]
        return result

    # ---- I5 (and I6): depth, layers, fill, extrapolation, meshes ----
    def _I5(self, job: dict, work: Path) -> dict:
        r = job["stage_results"]
        kind = r["I1"]["kind"]
        title = job["params"].get("title") or Path(job["source"]["name"]).stem
        pack_id = slug(title) + "_" + r["I1"]["survey"]["sha256"][:6]
        version = self.library.next_version(pack_id)
        staging = self.cfg.staging_dir / job["id"]
        _rmtree(staging)
        staging.mkdir(parents=True)
        out = staging / "pack"
        debug = work / "I5"
        _rmtree(debug)
        request = {"output": out, "id": pack_id, "title": title, "version": version, "screens": self.cfg.screens_path,
                   "hfov": r["I4"]["hfov_deg"], "hfov_source": r["I4"]["hfov_source"], "layers": int(job["params"].get("layers", self.cfg.layers)),
                   "near": self.cfg.near_m, "far": self.cfg.far_m, "debug_dir": debug}
        segmentation = None
        if kind == "photo" and job["params"].get("photo_depth", "flat") == "flat" and r["I4"].get("projection") == "perspective":
            # A photo as it is (the user, 2026-10-26: "画像を入れた時に推定を挟まずにそのまま表示"): no depth, no
            # provider, no elements; the window mode's far plate (planar_image, D0), levelled as the checks found it.
            args = ["flat-photo", "--image", job["source"]["path"], "--output", out, "--id", pack_id, "--title", title, "--version", version,
                    "--screens", self.cfg.screens_path, "--hfov", r["I4"]["hfov_deg"], "--hfov-source", r["I4"]["hfov_source"]]
            if r["I4"].get("roll_deg"):
                args += ["--roll-deg", r["I4"]["roll_deg"]]
            report = self._tool(job, args, work)
            flat = {"provider": "none", "model": "photo as it is (D0)"}
            self._write_provenance(job, out, report, None, flat)
            return {"pack_id": pack_id, "version": version, "report": report, "provider": flat, "elements": None}
        if kind == "photo":
            request["image"] = job["source"]["path"]
            i4 = r["I4"]
            if i4.get("projection") == "equirectangular":
                request["equirect"] = True
                request["front_azimuth"] = i4["front_azimuth_deg"]
            elif i4.get("projection") == "cylindrical":
                request["cylindrical"] = True
                request["vfov"] = i4["vfov_deg"]
                request["view_hfov"] = self.cfg.crop_hfov_360_deg
            if i4.get("roll_deg"):
                request["roll_deg"] = i4["roll_deg"]
            if job["params"].get("motion", True) is False:
                request["no_motion"] = True
            else:
                if self.cfg.segmentation_model():
                    segmentation = self.cfg.segmentation_model()
                    request["segmentation_model"] = segmentation
                library = self._sound_library(job, work)
                if library:
                    request["sound_library"] = library
        else:
            request["clip"] = r["I3"]["clip"]
            if r["I3"]["audio"]:
                request["audio"] = r["I3"]["audio"]
        if kind == "360":
            request["equirect"] = True
            request["front_azimuth"] = r["I4"]["front_azimuth_deg"]
        if r["I2"].get("d0"):
            # SPEC 14.5: kept as a flat video (D0): no depth, so no provider; the plane covers the
            # camera's view from the reference eye, a direction background the rest.
            args = ["planar", "--clip", r["I3"]["clip"], "--output", out, "--id", pack_id, "--title", title, "--version", version,
                    "--screens", self.cfg.screens_path, "--hfov", r["I4"]["hfov_deg"]]
            if r["I3"]["audio"]:
                args += ["--audio", r["I3"]["audio"]]
            report = self._tool(job, args, work)
            self._write_provenance(job, out, report, None)
            return {"pack_id": pack_id, "version": version, "report": report, "provider": {"provider": "none", "model": "flat video (D0)"}, "elements": None}
        report = self.provider.reconstruct(job["id"], request, log=work / "tools.log")
        if not (out / "manifest.json").exists():
            raise ProviderError("invalid_response", "the provider reported success but wrote no manifest")
        used = "given_element_map" if "given_element_map" in report.get("approximations", []) else (
            "segmented_elements" if "segmented_elements" in report.get("approximations", []) else None)
        elements = None
        if used == "segmented_elements":
            elements = {"model": "ADE20K MobileNetV2dilated-C1 (CSAILVision semantic-segmentation-pytorch)", "runtime": "OpenCV DNN (CPU)",
                        "license": "weights BSD-3-Clause; trained on ADE20K (non-commercial research and education terms): personal use only"}
        elif used:
            elements = {"model": self.provider.describe()["model"], "runtime": "none", "license": "n/a"}
        self._write_provenance(job, out, report, elements)
        return {"pack_id": pack_id, "version": version, "report": report, "provider": self.provider.describe(), "elements": elements}

    def _sound_library(self, job: dict, work: Path) -> Path | None:
        """The ambient sound library, synthesized locally the first time (nothing is downloaded)."""
        library = Path(self.cfg.sound_library_dir)
        if (library / "library.json").exists():
            return library
        if not Path(self.cfg.sounds_tool).exists():
            return None
        done = self.runner.run(job["id"], [str(self.cfg.sounds_tool), str(library)], timeout=600, log=work / "tools.log")
        return library if done.returncode == 0 and (library / "library.json").exists() else None

    def set_items(self, job_id: str, values: dict) -> dict:
        """Switches items of the confirmation list (SPEC 5.9 step 6) On or Off before approval: the
        staged pack's motion.json and sound.json, the provenance and the job's result follow."""
        job = self.store.get(job_id)
        if job is None:
            raise KeyError(job_id)
        if job["state"] != "preview_ready":
            raise TransitionError(f"job {job_id} is {job['state']}, not preview_ready")
        report = job["stage_results"]["I5"]["report"]
        items = {i["id"]: i for i in report.get("scene_items", [])}
        for key, value in values.items():
            if key not in items:
                raise ValueError(f"no item {key}")
            if not isinstance(value, bool):
                raise ValueError(f"{key}: true or false")
        pack = self.cfg.staging_dir / job_id / "pack"
        changes = {}
        for key, value in values.items():
            items[key]["enabled"] = value
            for effect in items[key].get("motion", []) + items[key].get("sound", []):
                changes[effect] = value
        for name, section in (("motion.json", ("effects",)), ("sound.json", ("beds", "point_sources"))):
            path = pack / name
            if not path.exists():
                continue
            data = json.loads(path.read_text(encoding="utf-8"))
            for key in section:
                for entry in data.get(key, []):
                    if entry.get("id") in changes:
                        entry["enabled"] = changes[entry["id"]]
            path.write_text(json.dumps(data, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")
        provenance = pack / "provenance.json"
        if provenance.exists():
            data = json.loads(provenance.read_text(encoding="utf-8"))
            data.setdefault("import", {})["scene_items"] = list(items.values())
            provenance.write_text(json.dumps(data, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")
        stage = {**job["stage_results"], "I5": {**job["stage_results"]["I5"], "report": {**report, "scene_items": list(items.values())}}}
        result = {**job["result"], "scene_items": list(items.values())}
        return self.store.update(job_id, stage_results=stage, result=result, message="elements switched: " + ", ".join(
            f"{k} {'on' if v else 'off'}" for k, v in values.items()))

    def _write_provenance(self, job: dict, pack: Path, report: dict, elements: dict | None = None, depth: dict | None = None):
        """SPEC 15.5, F47: where the material came from and what was made up (T42: fill and extrapolation recorded)."""
        r = job["stage_results"]
        rights = job["source"]["rights"]
        manifest = json.loads((pack / "manifest.json").read_text(encoding="utf-8"))
        layers = []
        for node in manifest.get("nodes", []):
            if node.get("inpaint_mask") or node.get("outpaint_mask"):
                layers.append({"node": node["id"], "inpaint_mask": node.get("inpaint_mask"), "outpaint_mask": node.get("outpaint_mask")})
        provenance = {
            "schema_version": 1,
            "sources": [{
                "origin": rights.get("origin", "own_recording"), "file_name": job["source"]["name"],
                "sha256": r["I1"]["survey"]["sha256"], "author": rights.get("author", ""), "url": rights.get("url", ""),
                "license": rights["license"], "rights_confirmed": True, "rights_confirmed_on": rights["confirmed_on"],
                "note": rights.get("note", ""),
            }],
            "import": {
                "studio_version": VERSION, "job_id": job["id"], "kind": r["I1"]["kind"],
                "segment": {k: r.get("I2", {}).get(k) for k in ("start_ns", "length_ns", "crossfade_ns", "stabilize", "seam_similarity")},
                "normalised": {k: r.get("I3", {}).get("report", {}).get(k) for k in ("width", "height", "fps", "duration_ns", "seam_ssim")},
                "field_of_view": {k: v for k, v in r["I4"].items() if k != "image_checks"},
                "image_checks": r["I4"].get("image_checks"),
                "scene_elements": elements,
                "scene_items": report.get("scene_items", []),
                "motion_effects": report.get("motion_effects", []),
                "sound_sources": report.get("sound_sources", []),
                # SPEC 5.9: where every sound came from and on what terms.
                "sounds": report.get("sounds", []),
                "depth": depth or {**self.provider.describe(), **{k: report.get("quality", {}).get(k) for k in ("depth_tiles", "depth_tile_disagreement")
                                                                   if k in report.get("quality", {})}},
                "scale_source": "estimated",
            },
            "generated_pixels": {
                "note": "Hidden areas were filled (inpaint) and the frame was extended (outpaint) locally with OpenCV; they were not filmed.",
                "inpainted_ratio": report.get("quality", {}).get("inpainted_ratio"),
                "outpainted_ratio": report.get("quality", {}).get("outpainted_ratio"),
                "layers": layers,
            },
            "approximations": report.get("approximations", []),
            "created_at": dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        }
        (pack / "provenance.json").write_text(json.dumps(provenance, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")

    # ---- I7: check and preview ----
    def _I7(self, job: dict, work: Path) -> dict:
        pack = self.cfg.staging_dir / job["id"] / "pack"
        out = work / "I7"
        _rmtree(out)
        out.mkdir(parents=True)
        tool = str(self.cfg.window_tool)
        env = dict(self.cfg.preview_env) or None
        validation = self.runner.json(job["id"], [tool, "--validate-pack", pack, "--screens", self.cfg.screens_path, "--output", out / "validation"],
                                      timeout=1800, env=env, log=work / "tools.log", ok_codes=(0, 2))
        errors = [i for i in validation.get("issues", []) if i.get("severity") == "error"]
        holes = sum(c.get("holes_px", 0) for c in validation.get("coverage", []))
        if errors:
            raise StageFailure("the pack does not pass the check: " + "; ".join(f"{i['where']}: {i['message']}" for i in errors[:3]))
        manifest = json.loads((pack / "manifest.json").read_text(encoding="utf-8"))
        duration = int(manifest.get("timeline", {}).get("duration_ns", "0"))
        time_ms = str(min(1000, duration // 2_000_000)) if duration else "0"
        previews = {}
        for points in ("p7", "sweep"):
            done = self.runner.run(job["id"], [tool, "--render-preview", "--screens", self.cfg.screens_path, "--pack", pack,
                                               "--output", out / points, "--points", points, "--time-ms", time_ms],
                                   timeout=1800, env=env, log=work / "tools.log")
            if done.returncode != 0:
                raise StageFailure(f"preview ({points}) failed: exit {done.returncode}")
            listing = json.loads((out / points / "preview.json").read_text(encoding="utf-8"))
            previews[points] = [{"name": p["name"], "eye_world_m": p["eye_world_m"], "surfaces": [s["id"] for s in p["surfaces"]]}
                                for p in listing["points"]]
        return {"validation": {"issues": validation.get("issues", []), "holes_px": holes, "measured": validation.get("measured", {})},
                "previews": previews, "time_ms": int(time_ms)}

    def _summary(self, job: dict) -> dict:
        r = job["stage_results"]
        report = r["I5"]["report"]
        manifest = json.loads((self.cfg.staging_dir / job["id"] / "pack" / "manifest.json").read_text(encoding="utf-8"))
        return {"pack_id": r["I5"]["pack_id"], "version": r["I5"]["version"], "title": manifest.get("title"),
                "kind": r["I1"]["kind"], "depth_level": manifest.get("depth_level"), "quality": report.get("quality", {}),
                "approximations": report.get("approximations", []), "layer_depths_m": report.get("layer_depths_m", []),
                "coverage": {k: report.get("coverage", {}).get(k) for k in ("captured_ratio", "deficient_surfaces", "azimuth_deg")},
                "loop_s": (r.get("I2", {}).get("length_ns") or 0) / NS, "seam_ssim": r.get("I3", {}).get("seam_ssim"),
                "hfov_deg": r["I4"]["hfov_deg"], "hfov_source": r["I4"]["hfov_source"], "previews": r["I7"]["previews"],
                "projection": r["I4"].get("projection"), "image_checks": r["I4"].get("image_checks"),
                "motion_effects": report.get("motion_effects", []), "elements": report.get("elements", {}),
                "scene_items": report.get("scene_items", []), "sound_sources": report.get("sound_sources", []),
                "validation": r["I7"]["validation"], "timings_ms": job["timings"]}
