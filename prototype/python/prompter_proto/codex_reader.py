"""Read Codex rollouts: turns, tool calls, the thread tree and the opening context.

A Codex thread writes one rollout, ``<sessions>/YYYY/MM/DD/rollout-<local
time>-<thread id>.jsonl``, or ``.jsonl.zst`` once Codex has compressed it.
Line 1 is ``session_meta``. The reader turns those records into typed values
and pure predicates; it never waits, so callers decide how long to wait for a
record (finding 14).

The record layout this module relies on was checked against Codex
:data:`CODEX_VERSION_CHECKED` only. Other versions may differ; check
:attr:`Surface.cli_version` before trusting a result.

Findings folded in (see the README's table):

- 14, 19, 20: :func:`opening_context` waits for a *record*, the first
  ``response_item`` message with role ``user``, never for a string, and
  excludes ``session_meta`` (whose ``base_instructions`` also carry the
  skill heading). An unfinished last line is ignored, so a half-written
  record reads as "not there yet".
- 16, 31: :meth:`SessionIndex.descendants` walks the whole thread tree by
  ``parent_thread_id`` at any depth, and also takes child IDs from the
  parent's own ``SubAgentActivity`` items, so a child whose rollout is not
  found yet is still listed (with ``path=None``).
- 29: the same predicates read TUI and ``codex exec`` rollouts;
  :class:`Surface` exposes the fields that differ (source, originator).
- 32: :class:`ToolCall` carries the parsed arguments, not just the name.
- Validation report §7.5: ``.jsonl.zst`` files are read through
  ``compression.zstd`` (Python 3.14+) or the ``zstd`` tool, and
  :class:`ZstdUnavailable` says which is missing.
"""
from __future__ import annotations

import datetime as dt
import glob
import io
import json
import os
import shutil
import subprocess
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Iterable

CODEX_VERSION_CHECKED = "0.172.0"
SKILLS_MARK = "### Available skills"  # heading of the skill list in the opening developer message


class ZstdUnavailable(RuntimeError):
    """A ``.jsonl.zst`` rollout was found but nothing here can decompress it."""


# ---------- time ----------

def parse_time(value) -> dt.datetime | None:
    """Parse a rollout time: an ISO string (``...Z`` or an offset), epoch seconds or epoch milliseconds.

    Returns an aware UTC datetime, or None for None. Validation report R6:
    rollouts mix ISO strings, 10-digit seconds and 13-digit milliseconds.
    """
    if value is None:
        return None
    if isinstance(value, (int, float)):
        secs = value / 1000 if value > 1e11 else value
        return dt.datetime.fromtimestamp(secs, dt.timezone.utc)
    s = str(value)
    if s.endswith("Z"):
        s = s[:-1] + "+00:00"
    t = dt.datetime.fromisoformat(s)
    if t.tzinfo is None:
        raise ValueError(f"timestamp without offset: {value!r}")
    return t.astimezone(dt.timezone.utc)


# ---------- files ----------

def zstd_support() -> str | None:
    """How ``.zst`` rollouts would be read here: ``"module"``, ``"tool"`` or None."""
    try:
        import compression.zstd  # noqa: F401  (Python 3.14+)
        return "module"
    except ImportError:
        pass
    return "tool" if shutil.which("zstd") else None


def _read_text(path: Path) -> str:
    if path.suffix != ".zst":
        with open(path, encoding="utf-8", errors="replace") as f:
            return f.read()
    how = zstd_support()
    if how == "module":
        import compression.zstd
        with compression.zstd.open(path, "rt", encoding="utf-8", errors="replace") as f:
            return f.read()
    if how == "tool":
        p = subprocess.run(["zstd", "-dc", str(path)], capture_output=True)
        if p.returncode != 0:
            raise ZstdUnavailable(f"zstd -dc {path} failed: {p.stderr.decode(errors='replace').strip()}")
        return p.stdout.decode("utf-8", errors="replace")
    raise ZstdUnavailable(
        f"{path} is compressed, and neither the compression.zstd module (Python 3.14+) "
        "nor a zstd tool on PATH is available")


@dataclass
class Rollout:
    """The parsed records of one rollout file.

    ``partial_tail`` is true when the last line had no newline and did not
    parse: a record still being written. ``bad_lines`` counts other lines
    that did not parse (none were seen on 0.172.0).
    """
    path: Path | None
    records: list[dict]
    partial_tail: bool = False
    bad_lines: int = 0

    @classmethod
    def load(cls, path) -> "Rollout":
        return cls.parse(_read_text(Path(path)), Path(path))

    @classmethod
    def parse(cls, text: str, path: Path | None = None) -> "Rollout":
        lines = text.split("\n")
        tail_unterminated = bool(lines) and lines[-1] != ""
        if not tail_unterminated:
            lines = lines[:-1]
        recs, bad, partial = [], 0, False
        for i, line in enumerate(lines):
            if not line.strip():
                continue
            try:
                recs.append(json.loads(line))
            except json.JSONDecodeError:
                if i == len(lines) - 1 and tail_unterminated:
                    partial = True
                else:
                    bad += 1
        return cls(path, recs, partial, bad)


def _payload(d: dict) -> dict:
    p = d.get("payload")
    return p if isinstance(p, dict) else {}


# ---------- surface ----------

@dataclass
class Surface:
    """Identity fields from ``session_meta`` (line 1). Findings 25 and 29.

    ``source`` is a string for top-level threads (``vscode`` for the TUI on
    the shared daemon, ``exec`` for ``codex exec``, ``cli`` for a standalone
    ``-c`` launch) and ``"subagent"`` for spawned threads.
    """
    thread_id: str | None
    source: str | None
    originator: str | None
    cli_version: str | None
    cwd: str | None
    created: str | None
    thread_source: str | None = None
    parent_thread_id: str | None = None
    depth: int | None = None
    agent_path: str | None = None


def surface(records: list[dict]) -> Surface | None:
    """The thread's :class:`Surface`, or None when line 1 is not written yet."""
    if not records or records[0].get("type") != "session_meta":
        return None
    p = _payload(records[0])
    src = p.get("source")
    parent = depth = agent_path = None
    kind = src
    if isinstance(src, dict):
        kind = next(iter(src), None)
        sub = src.get("subagent") if isinstance(src.get("subagent"), dict) else {}
        ts = sub.get("thread_spawn") if isinstance(sub.get("thread_spawn"), dict) else {}
        parent, depth, agent_path = ts.get("parent_thread_id"), ts.get("depth"), ts.get("agent_path")
    return Surface(p.get("id"), kind, p.get("originator"), p.get("cli_version"), p.get("cwd"),
                   p.get("timestamp"), p.get("thread_source"), parent, depth, agent_path)


# ---------- turns ----------

@dataclass
class ToolCall:
    """One tool call. ``arguments`` is the parsed JSON object for ``function_call``
    records (finding 32), ``{"input": ...}`` for ``custom_tool_call``, or the raw
    string when it does not parse."""
    name: str | None
    kind: str
    arguments: dict | str | None
    call_id: str | None
    timestamp: str | None


@dataclass
class Turn:
    """A turn from ``task_started`` to ``task_complete`` or ``turn_aborted``.

    ``ended`` is None while the turn runs; ``end_type`` is the closing event's
    type.
    """
    turn_id: str | None
    started: str
    ended: str | None = None
    end_type: str | None = None
    last_message: str | None = None
    calls: list[ToolCall] = field(default_factory=list)

    @property
    def running(self) -> bool:
        return self.ended is None

    def calls_named(self, name: str) -> list[ToolCall]:
        return [c for c in self.calls if c.name == name]


def _args(p: dict):
    if p.get("type") == "custom_tool_call":
        return {"input": p.get("input")}
    raw = p.get("arguments")
    if isinstance(raw, str):
        try:
            return json.loads(raw)
        except json.JSONDecodeError:
            return raw
    return raw


def turns(records: list[dict], until: str | dt.datetime | None = None) -> list[Turn]:
    """The thread's turns, in order, from its records.

    Ends are paired with starts by ``turn_id``; a record without one closes
    the last open turn, as the prototype did. An end with no matching start
    is ignored: on 2026-11-28 some child rollouts begin with a zero-length
    ``task_complete`` and ``turn_aborted`` pair before the real turn
    (validation report §7.13). Calls are assigned to the turn named in their
    metadata, else to the last open turn.

    ``until`` cuts the records at a time (inclusive), to see the thread as a
    poll at that moment would have.
    """
    limit = parse_time(until) if isinstance(until, str) else until
    out: list[Turn] = []
    by_id: dict[str, Turn] = {}
    for d in records:
        if limit is not None and d.get("timestamp") and parse_time(d["timestamp"]) > limit:
            break
        p = _payload(d)
        typ = p.get("type")
        if d.get("type") == "event_msg" and typ == "task_started":
            t = Turn(p.get("turn_id"), d.get("timestamp"))
            out.append(t)
            if t.turn_id:
                by_id[t.turn_id] = t
        elif d.get("type") == "event_msg" and typ in ("task_complete", "turn_aborted"):
            t = by_id.get(p.get("turn_id")) if p.get("turn_id") else (out[-1] if out and out[-1].running else None)
            if t is None or not t.running:
                continue
            t.ended, t.end_type, t.last_message = d.get("timestamp"), typ, p.get("last_agent_message")
        elif d.get("type") == "response_item" and typ in ("function_call", "custom_tool_call"):
            tid = (p.get("internal_chat_message_metadata_passthrough") or {}).get("turn_id")
            t = by_id.get(tid) if tid else None
            if t is None:
                t = next((x for x in reversed(out) if x.running), None)
            if t is not None:
                t.calls.append(ToolCall(p.get("name"), typ, _args(p), p.get("call_id"), d.get("timestamp")))
    return out


def subagent_activity(records: list[dict]) -> list[dict]:
    """The parent's own ``SubAgentActivity`` items: ``{kind, agent_thread_id, agent_path, timestamp}``.

    Depth-2 children appear only in their depth-1 parent's file.
    """
    out = []
    for d in records:
        p = _payload(d)
        item = p.get("item") if isinstance(p.get("item"), dict) else {}
        if d.get("type") == "event_msg" and p.get("type") == "item_completed" and item.get("type") == "SubAgentActivity":
            out.append({"kind": item.get("kind"), "agent_thread_id": item.get("agent_thread_id"),
                        "agent_path": item.get("agent_path"), "timestamp": d.get("timestamp")})
    return out


# ---------- opening context ----------

@dataclass
class OpeningContext:
    """The developer records a thread's first turn opens with.

    ``ready`` is true only once the first ``response_item`` message with role
    ``user`` exists *and* a developer message before it carries the skill
    list. Until then every other field is "unknown so far", never "false"
    (finding 14). ``found`` maps each searched string to whether any record
    before the user message (``session_meta`` excluded, finding 19) contains it.
    """
    ready: bool
    skill_list: bool
    found: dict[str, bool]
    user_index: int | None
    records_before: int

    def lists(self, marker: str) -> bool:
        return self.found.get(marker, False)


def opening_context(records: list[dict], markers: Iterable[str] = ()) -> OpeningContext:
    """Apply the readiness rule of brief addendum 15 to a thread's records.

    On 0.172.0 Codex writes ``task_started``, then ``additional_tools`` and the
    developer messages (one holds the skill roots), then the user message,
    the last three in the same millisecond batch. The user record is the
    structural marker that the batch is complete (finding 19). Gate 15 F3
    notes the ordering dependence; it held in all 33 rollouts checked.
    """
    markers = tuple(markers)
    for i, d in enumerate(records):
        p = _payload(d)
        if d.get("type") == "response_item" and p.get("type") == "message" and p.get("role") == "user":
            before = [r for r in records[:i] if r.get("type") != "session_meta"]
            dev = [json.dumps(r) for r in before if _payload(r).get("role") == "developer"]
            has_list = any(SKILLS_MARK in t for t in dev)
            dumped = [json.dumps(r) for r in before]
            found = {m: any(m in t for t in dumped) for m in markers}
            return OpeningContext(has_list, has_list, found, i, len(before))
    return OpeningContext(False, False, {m: False for m in markers}, None, 0)


# ---------- the sessions folder ----------

@dataclass
class ThreadInfo:
    thread_id: str
    path: Path | None
    surface: Surface | None


@dataclass
class Descendant:
    """One thread below a chat, with what a turn-end log needs (finding 31)."""
    thread_id: str
    depth: int
    parent: str
    agent_path: str | None
    path: Path | None
    running: bool | None
    last_started: str | None
    opening: OpeningContext | None

    def as_dict(self) -> dict:
        o = self.opening
        return {"id": self.thread_id, "depth": self.depth, "parent": self.parent, "agent_path": self.agent_path,
                "rollout_found": self.path is not None, "running": self.running, "last_started": self.last_started,
                "opening_ready": o.ready if o else None, "opening_found": dict(o.found) if o else None}


class SessionIndex:
    """Find rollouts under a sessions folder and index their line 1.

    The index caches each file's ``session_meta`` by (path, mtime, size), so
    repeated scans read only new or changed files. ``max_age_s`` limits scans
    to recently modified files, as the prototype did (two days); None scans
    all. ``.zst`` files are skipped by :meth:`scan` unless
    ``include_compressed`` is set, because a sessions folder holds thousands
    of them (validation report R4); :meth:`find` always considers them.
    """

    def __init__(self, root, max_age_s: float | None = 2 * 86400, include_compressed: bool = False,
                 clock=time.time):
        self.root = Path(os.path.expanduser(str(root)))
        self.max_age_s = max_age_s
        self.include_compressed = include_compressed
        self.clock = clock
        self._meta: dict[Path, tuple[tuple, Surface | None]] = {}

    def find(self, thread_id: str) -> Path | None:
        """The rollout of ``thread_id``: the plain file if there is one, else the ``.zst``."""
        for ext in (".jsonl", ".jsonl.zst"):
            hits = sorted(glob.glob(str(self.root / "*" / "*" / "*" / f"rollout-*-{thread_id}{ext}")))
            if hits:
                return Path(hits[0])
        return None

    def load(self, thread_id: str) -> Rollout | None:
        p = self.find(thread_id)
        return Rollout.load(p) if p else None

    def _first_line_surface(self, path: Path) -> Surface | None:
        if path.suffix == ".zst":
            text = _read_text(path)
            first = text.split("\n", 1)[0]
        else:
            with open(path, encoding="utf-8", errors="replace") as f:
                first = f.readline()
        try:
            return surface([json.loads(first)])
        except json.JSONDecodeError:
            return None  # line 1 still being written

    def scan(self) -> list[ThreadInfo]:
        pats = ["rollout-*.jsonl"] + (["rollout-*.jsonl.zst"] if self.include_compressed else [])
        now = self.clock()
        out = []
        for pat in pats:
            for s in glob.glob(str(self.root / "*" / "*" / "*" / pat)):
                path = Path(s)
                try:
                    st = path.stat()
                except FileNotFoundError:
                    continue  # vanished between glob and stat: unknown, not a crash (gate 14 F3)
                if self.max_age_s is not None and st.st_mtime < now - self.max_age_s:
                    continue
                key = (st.st_mtime_ns, st.st_size)
                cached = self._meta.get(path)
                if cached and cached[0] == key and cached[1] is not None:
                    sf = cached[1]
                else:
                    try:
                        sf = self._first_line_surface(path)
                    except (FileNotFoundError, ZstdUnavailable):
                        continue
                    self._meta[path] = (key, sf)
                if sf and sf.thread_id:
                    out.append(ThreadInfo(sf.thread_id, path, sf))
        return out

    def children(self, thread_id: str, parent_records: list[dict] | None = None) -> list[ThreadInfo]:
        """Depth-1 children: rollouts whose ``parent_thread_id`` is ``thread_id``, plus any
        ``agent_thread_id`` the parent's ``SubAgentActivity`` names whose rollout is not found."""
        kids = {t.thread_id: t for t in self.scan() if t.surface and t.surface.parent_thread_id == thread_id}
        if parent_records is None:
            r = self.load(thread_id)
            parent_records = r.records if r else []
        for a in subagent_activity(parent_records):
            k = a.get("agent_thread_id")
            if k and k not in kids:
                kids[k] = ThreadInfo(k, self.find(k), None)
        return list(kids.values())

    def descendants(self, thread_id: str, markers: Iterable[str] = (), until=None,
                    _depth: int = 1, _seen: set | None = None) -> list[Descendant]:
        """Every thread below ``thread_id`` at any depth, depth first (findings 16 and 31).

        ``until`` evaluates each child's running state as of that time (for
        replaying a turn end from a capture)."""
        markers = tuple(markers)
        seen = _seen if _seen is not None else {thread_id}
        parent = self.load(thread_id)
        out = []
        for k in self.children(thread_id, parent.records if parent else []):
            if k.thread_id in seen:
                continue
            seen.add(k.thread_id)
            r = Rollout.load(k.path) if k.path else None
            recs = r.records if r else []
            ts = turns(recs, until)
            sf = surface(recs)
            out.append(Descendant(k.thread_id, _depth, thread_id, sf.agent_path if sf else None, k.path,
                                  (bool(ts) and ts[-1].running) if r else None,
                                  ts[-1].started if ts else None,
                                  opening_context(recs, markers) if r else None))
            out += self.descendants(k.thread_id, markers, until, _depth + 1, seen)
        return out

    def tree_paths(self, thread_ids: Iterable[str]) -> list[Path]:
        """Rollout paths of the given threads and all their descendants (for :func:`env.quiesce`)."""
        paths = []
        for t in thread_ids:
            p = self.find(t)
            if p:
                paths.append(p)
            paths += [d.path for d in self.descendants(t) if d.path]
        return paths
