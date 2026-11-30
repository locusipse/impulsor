"""A JSONL evidence log that stamps its own times, and resume from it.

Findings folded in:

- 8, 13: the ``start`` record names the code that wrote the log: the sha256
  of the driver script and of every file of this library, and the codex,
  herdr and Python versions. Run 1's logs were written by three driver
  versions without saying so.
- 22: every record's ``t`` is the library's own UTC clock reading;
  :meth:`EvidenceLog.event` refuses a caller-supplied ``t``.
- 8: :func:`resume_state` rebuilds a chat's pane, thread and pid from the log
  (the ``B-from-B5`` pattern) and returns the writers' hashes, so a resume can
  see whether the code changed. A resume still needs the full precheck before
  it sends anything (gate 13 F7).
"""
from __future__ import annotations

import datetime as dt
import hashlib
import json
import os
import subprocess
import sys
import time
from dataclasses import dataclass, field
from pathlib import Path

PACKAGE_DIR = Path(__file__).resolve().parent


def utc_now(clock=time.time) -> str:
    """``YYYY-MM-DDTHH:MM:SS.mmmZ``, the rollout format (validation report R6)."""
    return dt.datetime.fromtimestamp(clock(), dt.timezone.utc).isoformat(timespec="milliseconds").replace("+00:00", "Z")


def sha256_file(path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 16), b""):
            h.update(chunk)
    return h.hexdigest()


def library_digest(root: Path = PACKAGE_DIR) -> dict:
    """sha256 per ``.py`` file of the package, and one digest over all of them (path + bytes, sorted)."""
    files = sorted(p for p in root.rglob("*.py") if "__pycache__" not in p.parts)
    per = {str(p.relative_to(root)): sha256_file(p) for p in files}
    h = hashlib.sha256()
    for k, v in per.items():
        h.update(f"{k}\0{v}\n".encode())
    return {"sha256": h.hexdigest(), "files": per}


def tool_versions(runner=None) -> dict:
    """``codex --version`` and ``herdr --version`` (first 80 chars each), and Python's.

    Neither command changes state. A missing tool reads as None.
    """
    runner = runner or (lambda argv: subprocess.run(argv, capture_output=True, text=True))
    out = {"python": sys.version.split()[0]}
    for name in ("codex", "herdr"):
        try:
            out[name] = (runner([name, "--version"]).stdout or "").strip()[:80] or None
        except FileNotFoundError:
            out[name] = None
    return out


class EvidenceLog:
    """Append-only JSONL. Each record is ``{"t": <utc>, "event": <name>, ...}``.

    ``echo`` also prints each record to stdout, as the prototype did.
    """

    def __init__(self, path, clock=time.time, echo: bool = False):
        self.path = Path(path)
        self.clock = clock
        self.echo = echo
        self.path.parent.mkdir(parents=True, exist_ok=True)

    def event(self, event: str, **fields) -> dict:
        if "t" in fields or "event" in fields:
            raise ValueError("evidence times are stamped by the log, never by the caller (finding 22)")
        rec = {"t": utc_now(self.clock), "event": event, **fields}
        line = json.dumps(rec, default=str)
        with open(self.path, "a") as f:
            f.write(line + "\n")
        if self.echo:
            print(line, flush=True)
        return rec

    def start(self, chat: str, driver: str | os.PathLike | None = None, versions: dict | None = None, **fields) -> dict:
        """The start record: code hashes and tool versions (findings 8, 13)."""
        lib = library_digest()
        return self.event("start", chat=chat,
                          driver_sha256=sha256_file(driver) if driver else None,
                          library_sha256=lib["sha256"], library_files=lib["files"],
                          **(versions if versions is not None else tool_versions()), **fields)


def read_events(path) -> list[dict]:
    """Every record of a log. A half-written last line is skipped."""
    out = []
    p = Path(path)
    if not p.exists():
        return out
    with open(p) as f:
        lines = f.read().split("\n")
    for i, line in enumerate(lines):
        if not line.strip():
            continue
        try:
            out.append(json.loads(line))
        except json.JSONDecodeError:
            if i < len(lines) - 1:
                raise  # a damaged record before the end is not "still being written"
    return out


@dataclass
class ResumeState:
    """What a resume needs, rebuilt from the log alone."""
    chat: str
    pane: str | None = None
    tab: str | None = None
    thread: str | None = None
    pid: int | None = None
    last_step: str | None = None
    writers: list[dict] = field(default_factory=list)

    @property
    def complete(self) -> bool:
        return bool(self.pane and self.thread and self.pid)


def resume_state(path, chat: str) -> ResumeState:
    """Rebuild one chat's binding from its log.

    Unlike the prototype's ``run_b_from_b5`` this filters by chat label, so a
    log holding several chats (``driver-CD.jsonl``) resolves each one.
    ``writers`` lists each ``start`` record's hashes, so the caller can see
    that more than one version wrote the log (finding 8).
    """
    st = ResumeState(chat)
    for e in read_events(path):
        ev = e.get("event")
        if ev == "start":
            st.writers.append({k: e.get(k) for k in ("t", "chat", "driver_sha256", "library_sha256")})
            continue
        if e.get("chat") != chat:
            continue
        if ev in ("tab", "launch") and e.get("pane"):
            st.pane = e["pane"]
            st.tab = e.get("tab", st.tab)
        elif ev == "precheck" and e.get("thread"):
            st.thread = e["thread"]
        elif ev == "ready" and e.get("pid"):
            st.pid = e["pid"]
        elif ev in ("sent", "turn_end") and e.get("step"):
            st.last_step = e["step"]
    return st
