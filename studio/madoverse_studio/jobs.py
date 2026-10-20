"""The persisted job state machine (SPEC 2.3), shared by import and (later) generation jobs.

Every change is one SQLite transaction that checks the current state, so a crash leaves each job
in a state it really reached; the event log keeps every transition with its reason.
"""

from __future__ import annotations

import json
import sqlite3
import threading
import time
import uuid
from contextlib import contextmanager
from pathlib import Path

# All states of SPEC 2.3. Import jobs (phase 1) start at queued and never pass interpreting or the
# awaiting_* states; their names are kept for phase 2.
STATES = (
    "interpreting", "awaiting_clarification", "awaiting_confirm", "queued", "running",
    "awaiting_keyframe_approval", "suspended", "needs_decision", "preview_ready",
    "installed", "failed", "cancelled", "rejected", "expired", "discarded",
)
TERMINAL = frozenset({"installed", "failed", "cancelled", "rejected", "expired", "discarded"})
_NEXT = {
    "interpreting": {"awaiting_clarification", "awaiting_confirm", "rejected", "failed"},
    "awaiting_clarification": {"interpreting", "expired"},
    "awaiting_confirm": {"queued", "interpreting", "expired"},
    "queued": {"running"},
    "running": {"awaiting_keyframe_approval", "suspended", "needs_decision", "preview_ready", "failed"},
    "awaiting_keyframe_approval": {"running", "expired"},
    "suspended": {"running", "needs_decision", "failed"},
    "needs_decision": {"running", "preview_ready", "discarded"},
    "preview_ready": {"installed", "discarded"},
}
# Cancelling is accepted from every state that is not terminal (SPEC 2.3).
TRANSITIONS = {state: (targets | {"cancelled"}) for state, targets in _NEXT.items()}

IMPORT_STAGES = ("I1", "I2", "I3", "I4", "I5", "I7")  # I6 (fill, extrapolation) runs inside I5's tool


class TransitionError(Exception):
    pass


def now_iso() -> str:
    return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())


class JobStore:
    def __init__(self, path: Path):
        path.parent.mkdir(parents=True, exist_ok=True)
        self._path = path
        self._lock = threading.Lock()
        self._db = sqlite3.connect(str(path), check_same_thread=False, isolation_level=None)
        self._db.row_factory = sqlite3.Row
        self._db.execute("PRAGMA journal_mode=WAL")
        self._db.execute("PRAGMA synchronous=FULL")
        self._db.executescript(
            """
            CREATE TABLE IF NOT EXISTS jobs (
                id TEXT PRIMARY KEY,
                kind TEXT NOT NULL,
                state TEXT NOT NULL,
                stage TEXT NOT NULL DEFAULT '',
                attempt INTEGER NOT NULL DEFAULT 0,
                reason TEXT NOT NULL DEFAULT '',
                created_at TEXT NOT NULL,
                updated_at TEXT NOT NULL,
                source TEXT NOT NULL DEFAULT '{}',
                params TEXT NOT NULL DEFAULT '{}',
                stage_results TEXT NOT NULL DEFAULT '{}',
                decision TEXT NOT NULL DEFAULT '{}',
                result TEXT NOT NULL DEFAULT '{}',
                timings TEXT NOT NULL DEFAULT '{}'
            );
            CREATE TABLE IF NOT EXISTS events (
                job_id TEXT NOT NULL,
                at TEXT NOT NULL,
                from_state TEXT NOT NULL,
                to_state TEXT NOT NULL,
                stage TEXT NOT NULL,
                message TEXT NOT NULL
            );
            CREATE INDEX IF NOT EXISTS events_job ON events(job_id);
            """
        )

    @contextmanager
    def _tx(self):
        with self._lock:
            self._db.execute("BEGIN IMMEDIATE")
            try:
                yield self._db
                self._db.execute("COMMIT")
            except BaseException:
                self._db.execute("ROLLBACK")
                raise

    @staticmethod
    def _row(row: sqlite3.Row | None) -> dict | None:
        if row is None:
            return None
        job = dict(row)
        for key in ("source", "params", "stage_results", "decision", "result", "timings"):
            job[key] = json.loads(job[key])
        return job

    def create(self, kind: str, state: str, source: dict, params: dict) -> dict:
        if state not in STATES:
            raise TransitionError(f"unknown state {state}")
        job_id = time.strftime("%Y%m%d-%H%M%S", time.gmtime()) + "-" + uuid.uuid4().hex[:6]
        at = now_iso()
        with self._tx() as db:
            db.execute(
                "INSERT INTO jobs (id, kind, state, created_at, updated_at, source, params) VALUES (?, ?, ?, ?, ?, ?, ?)",
                (job_id, kind, state, at, at, json.dumps(source), json.dumps(params)),
            )
            db.execute("INSERT INTO events VALUES (?, ?, '', ?, '', 'created')", (job_id, at, state))
        return self.get(job_id)

    def get(self, job_id: str) -> dict | None:
        with self._lock:
            return self._row(self._db.execute("SELECT * FROM jobs WHERE id = ?", (job_id,)).fetchone())

    def list(self, limit: int = 50) -> list[dict]:
        with self._lock:
            rows = self._db.execute("SELECT * FROM jobs ORDER BY created_at DESC, id DESC LIMIT ?", (limit,)).fetchall()
        return [self._row(r) for r in rows]

    def in_states(self, states: tuple[str, ...]) -> list[dict]:
        marks = ",".join("?" * len(states))
        with self._lock:
            rows = self._db.execute(f"SELECT * FROM jobs WHERE state IN ({marks}) ORDER BY created_at, id", states).fetchall()
        return [self._row(r) for r in rows]

    def events(self, job_id: str) -> list[dict]:
        with self._lock:
            rows = self._db.execute("SELECT * FROM events WHERE job_id = ? ORDER BY rowid", (job_id,)).fetchall()
        return [dict(r) for r in rows]

    def transition(self, job_id: str, to_state: str, *, expect: tuple[str, ...] | None = None, reason: str | None = None,
                   message: str = "", **fields) -> dict:
        """Moves a job to `to_state` if the table allows it (and its state is one of `expect`)."""
        with self._tx() as db:
            row = db.execute("SELECT state, stage FROM jobs WHERE id = ?", (job_id,)).fetchone()
            if row is None:
                raise TransitionError(f"no job {job_id}")
            current = row["state"]
            if expect is not None and current not in expect:
                raise TransitionError(f"job {job_id} is {current}, not {'/'.join(expect)}")
            if to_state not in TRANSITIONS.get(current, set()):
                raise TransitionError(f"job {job_id}: {current} -> {to_state} is not allowed")
            self._update(db, job_id, state=to_state, reason=reason, **fields)
            db.execute("INSERT INTO events VALUES (?, ?, ?, ?, ?, ?)",
                       (job_id, now_iso(), current, to_state, fields.get("stage", row["stage"]), message or (reason or "")))
        return self.get(job_id)

    def update(self, job_id: str, message: str = "", **fields) -> dict:
        """Changes fields without a state change (stage, attempt, results, timings)."""
        with self._tx() as db:
            row = db.execute("SELECT state, stage FROM jobs WHERE id = ?", (job_id,)).fetchone()
            if row is None:
                raise TransitionError(f"no job {job_id}")
            self._update(db, job_id, **fields)
            if message:
                db.execute("INSERT INTO events VALUES (?, ?, ?, ?, ?, ?)",
                           (job_id, now_iso(), row["state"], row["state"], fields.get("stage", row["stage"]), message))
        return self.get(job_id)

    @staticmethod
    def _update(db, job_id: str, *, state=None, reason=None, **fields):
        sets, values = ["updated_at = ?"], [now_iso()]
        if state is not None:
            sets.append("state = ?")
            values.append(state)
        if reason is not None:
            sets.append("reason = ?")
            values.append(reason)
        for key, value in fields.items():
            if key not in ("stage", "attempt", "source", "params", "stage_results", "decision", "result", "timings"):
                raise ValueError(f"unknown job field {key}")
            sets.append(f"{key} = ?")
            values.append(json.dumps(value) if isinstance(value, (dict, list)) else value)
        values.append(job_id)
        db.execute(f"UPDATE jobs SET {', '.join(sets)} WHERE id = ?", values)

    def close(self):
        with self._lock:
            self._db.close()
