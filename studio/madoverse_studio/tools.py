"""Running the media tools (madoverse-import, madoverse-window) at low priority, cancellable."""

from __future__ import annotations

import ctypes
import json
import os
import select
import signal
import subprocess
import sys
import threading
import time
from pathlib import Path


class ToolError(Exception):
    def __init__(self, message: str, kind: str = "failed"):
        super().__init__(message)
        self.kind = kind  # failed | timeout | invalid_response | cancelled


def _die_with_parent(parent: int):
    """For the child before exec: SIGKILL when the Studio dies (prctl PR_SET_PDEATHSIG), so a killed
    Studio never leaves a tool writing into a job's work directory. A Studio that died between the
    fork and the prctl sends nothing, so the child checks that its parent is still the Studio."""
    def run():
        if sys.platform == "darwin":
            _guard_on_macos(parent)
        else:
            try:
                ctypes.CDLL("libc.so.6", use_errno=True).prctl(1, signal.SIGKILL, 0, 0, 0)
            except OSError:
                pass
        if os.getppid() != parent:
            os._exit(1)
    return run


def _guard_on_macos(parent: int):
    """macOS has no PR_SET_PDEATHSIG: a guard process (forked by the child before exec, in the tool's
    own session) waits with kqueue for the Studio or the tool to exit; when the Studio goes first it
    kills the tool's process group. A Studio already gone fails the registration: kill at once."""
    tool = os.getpid()  # the session leader; exec keeps the pid
    if os.fork() != 0:
        return
    try:
        os.closerange(0, 1024)  # hold none of the tool's pipes open
        queue = select.kqueue()
        events = [select.kevent(pid, select.KQ_FILTER_PROC, select.KQ_EV_ADD, select.KQ_NOTE_EXIT) for pid in (parent, tool)]
        try:
            queue.control(events, 0)
            fired = queue.control(None, 1)
            studio_gone = any(e.ident == parent for e in fired)
        except OSError:
            studio_gone = True
        if studio_gone:
            os.killpg(tool, signal.SIGKILL)
    except BaseException:
        pass
    os._exit(0)


class Runner:
    """One subprocess at a time per job; cancel() kills its process group."""

    def __init__(self, nice: int = 10):
        self._nice = nice
        self._lock = threading.Lock()
        self._running: dict[str, subprocess.Popen] = {}
        self._cancelled: set[str] = set()

    def cancel(self, job_id: str):
        with self._lock:
            self._cancelled.add(job_id)
            proc = self._running.get(job_id)
        if proc and proc.poll() is None:
            try:
                os.killpg(proc.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass

    def cancelled(self, job_id: str) -> bool:
        with self._lock:
            return job_id in self._cancelled

    def forget(self, job_id: str):
        with self._lock:
            self._cancelled.discard(job_id)

    def run(self, job_id: str, args: list[str], *, timeout: float, env: dict | None = None, log: Path | None = None) -> subprocess.CompletedProcess:
        if self.cancelled(job_id):
            raise ToolError("cancelled", "cancelled")
        full_env = dict(os.environ)
        if env:
            full_env.update(env)
        # nice: SPEC 3.2. Each tool runs in its own session so a cancel takes its threads too.
        cmd = ["nice", "-n", str(self._nice), *[str(a) for a in args]]
        started = time.monotonic()
        proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=full_env, start_new_session=True, text=True,
                                preexec_fn=_die_with_parent(os.getpid()))
        with self._lock:
            self._running[job_id] = proc
        try:
            out, err = proc.communicate(timeout=timeout)
        except subprocess.TimeoutExpired:
            os.killpg(proc.pid, signal.SIGKILL)
            proc.communicate()
            raise ToolError(f"{Path(args[0]).name} {args[1] if len(args) > 1 else ''}: no result after {timeout:.0f} s", "timeout")
        finally:
            with self._lock:
                self._running.pop(job_id, None)
        if log is not None:
            with open(log, "a", encoding="utf-8") as f:
                f.write(f"$ {' '.join(Path(a).name if i == 0 else str(a) for i, a in enumerate(args))}\n"
                        f"exit {proc.returncode} after {time.monotonic() - started:.1f} s\n{err[-4000:]}\n")
        if self.cancelled(job_id):
            raise ToolError("cancelled", "cancelled")
        return subprocess.CompletedProcess(cmd, proc.returncode, out, err)

    def json(self, job_id: str, args: list[str], *, timeout: float, env: dict | None = None, log: Path | None = None,
             ok_codes: tuple[int, ...] = (0,)) -> dict:
        """Runs a tool that prints one JSON object; its {"error": ...} becomes a ToolError."""
        done = self.run(job_id, args, timeout=timeout, env=env, log=log)
        text = done.stdout.strip()
        try:
            data = json.loads(text.splitlines()[-1]) if text else None
        except (json.JSONDecodeError, IndexError):
            data = None
        if not isinstance(data, dict):
            if done.returncode not in ok_codes:
                raise ToolError(f"{Path(args[0]).name} exited {done.returncode}: {done.stderr.strip()[-300:]}")
            raise ToolError(f"{Path(args[0]).name}: no JSON result", "invalid_response")
        if "error" in data:
            raise ToolError(str(data["error"]))
        if done.returncode not in ok_codes:
            raise ToolError(f"{Path(args[0]).name} exited {done.returncode}")
        return data
