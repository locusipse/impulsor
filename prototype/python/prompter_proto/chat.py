"""Chats: launch, send inside a window, wait for the turn, classify it, resend on a schedule.

Timing comes from the host (the chat's rollout), never from reply text or
herdr's status (finding 3). The safety rule of the prototype is kept: the
library never answers an approval or an unexpected question. It raises
:class:`Stop` with an outcome and leaves the chat running.

Outcomes and exit codes follow the design (design.md 3.5):

=============== ==== =====================================================
outcome         exit meaning
=============== ==== =====================================================
completed       0    every step ran and every expectation held
driver_error    2    herdr or host failure: no confirmation, a timeout
needs_session   3    unexpected state, a missed window, a failed precheck
blocked         4    an approval or question is pending; never answered
crash           5    an unexpected exception
=============== ==== =====================================================

Findings folded in:

- 3, 27: :meth:`Chat.send` waits for herdr ``idle`` or ``done`` until the
  window's deadline, then sends, and logs the deadline and the margin.
  Windows are anchored on the rollout's ``task_complete`` time.
- 5: :meth:`Chat.wait_turn` classifies against a chosen scope: the chat's
  own depth-1 children plus those of any chat passed in ``scope`` (D against
  C's orchestrator).
- 6: :class:`PidRegistry` lets later chats' prechecks allow chats launched
  by earlier runs, which must stay running.
- 13: sends log the herdr statuses seen before them; turn ends log the poll
  count, the statuses seen and the turn's start.
- 14, 19, 20: the first send waits, bounded, for the opening context record
  and fails closed if it does not appear.
- 16, 31: every turn end logs the whole descendant tree of every chat in
  ``trees`` (default: this chat and its scope), with each thread's
  opening-context flags.
- 17: :func:`require_probe` makes the latest probe in a log directory a hard
  precondition.
- 7, 33: reply-driven branches belong to the scenario, through
  :mod:`guards`; :meth:`Chat.check_blocked` is the only automatic stop on
  screen text.

Not exercised live: this module has not driven a real chat. Its logic is
ported from the reviewed driver (sha256 45ee1424...) and restructured;
see the README.
"""
from __future__ import annotations

import datetime as dt
import json
import subprocess
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Iterable

from . import guards
from .codex_reader import SessionIndex, Turn, opening_context, parse_time, surface, turns
from .herdr import IDLE_STATUSES, Herdr

EXIT_CODES = {"completed": 0, "driver_error": 2, "needs_session": 3, "blocked": 4, "crash": 5}


class Stop(Exception):
    """End the scenario with a named outcome, leaving every chat running."""

    def __init__(self, outcome: str, reason: str):
        if outcome not in EXIT_CODES:
            raise ValueError(f"unknown outcome {outcome}")
        super().__init__(reason)
        self.outcome = outcome
        self.code = EXIT_CODES[outcome]


def iso(epoch: float) -> str:
    return dt.datetime.fromtimestamp(epoch, dt.timezone.utc).isoformat(timespec="milliseconds").replace("+00:00", "Z")


def epoch(ts: str) -> float:
    return parse_time(ts).timestamp()


# ---------- classification ----------

def child_states(index: SessionIndex, thread_id: str, until=None) -> list[dict]:
    """Depth-1 children of ``thread_id`` with ``running`` and ``last_started`` (as of ``until``)."""
    out = []
    for k in index.children(thread_id):
        recs = index.load(k.thread_id).records if k.path else []
        ts = turns(recs, until)
        sf = surface(recs)
        out.append({"id": k.thread_id, "parent": thread_id, "agent_path": sf.agent_path if sf else None,
                    "running": bool(ts) and ts[-1].running, "last_started": ts[-1].started if ts else None})
    return out


def classify(turn: Turn, kids: list[dict]) -> str:
    """The turn's kind (brief addenda 9 and 10).

    ``aborted``: it ended ``turn_aborted`` (gate 10 F2). ``pre-yield``: it
    completed while a child that started during it is still running.
    ``still-running``: a child that started earlier is still running.
    ``run-idle``: no child in scope is running.
    """
    if turn.end_type != "task_complete":
        return "aborted"
    t0 = parse_time(turn.started)
    running = [k for k in kids if k["running"]]
    here = [k for k in running if k["last_started"] and parse_time(k["last_started"]) >= t0]
    return "pre-yield" if here else ("still-running" if running else "run-idle")


def classify_turn(index: SessionIndex, thread_id: str, turn: Turn, scope: Iterable[str] = (), until=None):
    """(kind, kids) for ``turn`` against the children of ``thread_id`` and of every thread in ``scope``.

    Live use passes ``until=None`` (the children as they are now, as the
    prototype did). Replaying a capture passes ``until=turn.ended``.
    """
    kids = child_states(index, thread_id, until)
    for s in scope:
        kids += child_states(index, s, until)
    return classify(turn, kids), kids


# ---------- registry and probe gate ----------

class PidRegistry:
    """``{chat label: pid}`` of chats launched from one log directory (gate 10 F5).

    A relaunched label replaces its old pid. Chats are never removed here;
    release is the teardown's job.
    """

    def __init__(self, path):
        self.path = Path(path)

    def load(self) -> dict:
        return json.loads(self.path.read_text()) if self.path.exists() else {}

    def record(self, label: str, pid: int) -> None:
        known = self.load()
        known[label] = pid
        self.path.write_text(json.dumps(known))

    def others(self, exclude: Iterable[str]) -> list[int]:
        ex = set(exclude)
        return [p for k, p in self.load().items() if k not in ex]


def require_probe(probe_log, label: str) -> None:
    """Stop unless the latest of ``start``/``probe_ok``/``stop`` in ``probe_log`` is ``probe_ok``.

    A later failed probe withdraws an earlier pass (gate 14 F5). A truncated
    last line is ignored.
    """
    from .evidence import read_events
    last = None
    for e in read_events(probe_log):
        if e.get("event") in ("start", "probe_ok", "stop"):
            last = e["event"]
    if last != "probe_ok":
        raise Stop("needs_session", f"chat {label}: the latest probe in {Path(probe_log).parent} "
                                    f"did not pass (last event {last})")


# ---------- process facts ----------

def _run(argv):
    return subprocess.run(argv, capture_output=True, text=True)


def process_facts(pid: int, pattern: str, runner=_run) -> dict:
    """Model-free process checks for a chat (brief addendum 7): its children, its cwd,
    and every running process whose command line matches ``pattern`` (``pgrep -f``)."""
    kids = runner(["pgrep", "-P", str(pid)]).stdout.split()
    out = runner(["lsof", "-a", "-p", str(pid), "-d", "cwd", "-Fn"]).stdout
    cwd = next((l[1:] for l in out.splitlines() if l.startswith("n")), None)
    running = runner(["pgrep", "-f", pattern]).stdout.split()
    return {"children": kids, "cwd": cwd, "running": running}


# ---------- chats ----------

@dataclass
class FirstSend:
    """Checks made on a chat's first send, once its rollout exists (brief addenda 7, 13 to 15).

    ``require`` maps :class:`codex_reader.Surface` fields to required values,
    for example ``{"source": "vscode", "cli_version": "0.172.0",
    "originator": "codex-tui"}``. ``exclude`` lists strings no opening
    context may contain (``plugins/cache/planar/``).
    """
    require: dict = field(default_factory=dict)
    exclude: tuple = ()
    wait_s: float = 30


class Chat:
    """One herdr pane running one host chat, bound to its thread."""

    def __init__(self, label: str, pane: str, herdr: Herdr, index: SessionIndex, log,
                 clock=time.time, sleep=time.sleep, poll_s: float = 0.5, markers: Iterable[str] = ()):
        self.label, self.pane = label, pane
        self.herdr, self.index, self.log = herdr, index, log
        self.clock, self.sleep, self.poll_s = clock, sleep, poll_s
        self.markers = tuple(markers)
        self.thread: str | None = None
        self.pid: int | None = None
        self.tab: str | None = None
        self.pending_turn: int | None = None
        self.last_turn_end_epoch: float | None = None

    # -- state --
    def status(self) -> str | None:
        return self.herdr.agent_status(self.pane)[1]

    def turns(self) -> list[Turn]:
        r = self.index.load(self.thread) if self.thread else None
        return turns(r.records) if r else []

    def check_blocked(self) -> str | None:
        """Stop with ``blocked`` if herdr says so or an exact overlay string is visible (finding 4)."""
        st = self.status()
        visible = self.herdr.pane_read(self.pane, "visible")
        hits = guards.approval_overlay(visible)
        if st == "blocked" or hits:
            self.log.event("blocked", chat=self.label, status=st, overlay=hits, screen=visible[-6000:])
            raise Stop("blocked", f"chat {self.label}: Codex shows an approval or question; see the pane")
        return st

    # -- sending --
    def send(self, text: str, step: str, deadline: float | None = None, first: FirstSend | None = None,
             idle_wait_s: float = 30, confirm_s: float = 30) -> float:
        """Send ``text`` once the chat is idle, before ``deadline`` (epoch; default now + ``idle_wait_s``).

        Confirms delivery by a new ``task_started`` within ``confirm_s``. On
        the chat's first turn, applies ``first``. Returns the send time.
        """
        deadline = deadline or self.clock() + idle_wait_s
        st = self.check_blocked()
        waited = [st]
        while st not in IDLE_STATUSES:
            if self.clock() >= deadline:
                raise Stop("needs_session", f"chat {self.label} {step}: agent status {st}, not idle, at the end of the window")
            self.sleep(0.25)
            st = self.check_blocked()
            waited.append(st)
        if self.clock() > deadline:
            raise Stop("needs_session", f"chat {self.label} {step}: window passed before sending")
        before = len(self.turns())
        self.herdr.agent_prompt(self.pane, text)
        sent = self.clock()
        self.log.event("sent", chat=self.label, step=step, text=text, statuses_before=waited,
                       deadline=iso(deadline), margin_s=round(deadline - sent, 3))
        t0 = self.clock()
        while self.clock() - t0 < confirm_s:
            if len(self.turns()) > before:
                break
            self.sleep(self.poll_s)
        else:
            raise Stop("driver_error", f"chat {self.label} {step}: no new turn {confirm_s} s after sending")
        self.pending_turn = before
        if before == 0 and first is not None:
            self._first_send_checks(first)
        return sent

    def _first_send_checks(self, first: FirstSend) -> None:
        r = self.index.load(self.thread)
        sf = surface(r.records)
        self.log.event("rollout", chat=self.label, path=str(r.path), source=sf.source if sf else None,
                       cli=sf.cli_version if sf else None, originator=sf.originator if sf else None,
                       cwd=sf.cwd if sf else None)
        bad = {k: getattr(sf, k, None) for k, v in first.require.items() if getattr(sf, k, None) != v}
        if sf is None or bad:
            raise Stop("needs_session", f"chat {self.label}: rollout line 1 does not match {first.require}: {bad}")
        t0 = self.clock()
        while True:
            oc = opening_context(self.index.load(self.thread).records, first.exclude)
            if oc.ready:
                break
            if self.clock() - t0 >= first.wait_s:
                raise Stop("needs_session", f"chat {self.label}: no opening context {first.wait_s} s after its turn started")
            self.sleep(0.25)
        self.log.event("opening_context", chat=self.label, ready=oc.ready, skill_list=oc.skill_list, found=oc.found)
        listed = [m for m, hit in oc.found.items() if hit]
        if listed:
            raise Stop("needs_session", f"chat {self.label}: the opening context lists {listed}")

    # -- waiting --
    def wait_turn(self, step: str, scope: Iterable["Chat"] = (), trees: Iterable["Chat"] | None = None,
                  timeout_s: float = 3600) -> tuple[str, Turn]:
        """Wait for the turn the last send opened to end; classify it; log it.

        ``scope`` adds other chats' children to the classification (finding 5).
        ``trees`` names the chats whose whole descendant trees are logged
        (finding 31); by default this chat and ``scope``.
        """
        scope = list(scope)
        trees = list(trees) if trees is not None else [self] + scope
        idx = self.pending_turn if self.pending_turn is not None else max(len(self.turns()) - 1, 0)
        t0 = self.clock()
        polls, seen = 0, {}
        while self.clock() - t0 < timeout_s:
            polls += 1
            ts = self.turns()
            if len(ts) > idx and not ts[idx].running:
                turn = ts[idx]
                kind, kids = classify_turn(self.index, self.thread, turn, [c.thread for c in scope])
                self.last_turn_end_epoch = epoch(turn.ended)
                self.log.event("turn_end", chat=self.label, step=step, herdr_status=self.status(),
                               started=turn.started, ended=turn.ended, turn_id=turn.turn_id, polls=polls,
                               statuses_seen=seen, end_type=turn.end_type, kind=kind,
                               calls=[{"name": c.name, "arguments": _short_args(c.arguments)} for c in turn.calls],
                               children=kids, scope=[c.label for c in scope],
                               reply=(turn.last_message or "")[:4000],
                               trees={c.label: [d.as_dict() for d in self.index.descendants(c.thread, self.markers)]
                                      for c in trees if c.thread})
                if kind == "aborted":
                    raise Stop("needs_session", f"chat {self.label} {step}: the turn ended {turn.end_type}")
                return kind, turn
            st = self.check_blocked()
            seen[st] = seen.get(st, 0) + 1
            self.sleep(self.poll_s)
        raise Stop("driver_error", f"chat {self.label} {step}: turn did not end within {timeout_s} s")

    def wait_until(self, at: float) -> None:
        while self.clock() < at:
            self.check_blocked()
            self.sleep(min(1.0, max(0.0, at - self.clock())))

    def timed_send(self, text: str, step: str, at: float, repeat_while_running: bool,
                   scope: Iterable["Chat"] = (), trees=None, every_s: float = 300, max_repeats: int = 4):
        """Send at ``at``; while the turn ends ``still-running``, resend ``every_s`` after each send,
        at most ``max_repeats`` times (the brief's waiting rule)."""
        for n in range(max_repeats + 1):
            self.wait_until(at)
            sent = self.send(text, step if n == 0 else f"{step}-repeat{n}")
            kind, turn = self.wait_turn(step, scope, trees)
            if not (repeat_while_running and kind == "still-running"):
                return kind, turn
            at = sent + every_s
        raise Stop("needs_session", f"chat {self.label} {step}: still running after {max_repeats} repeats")


def _short_args(args, limit: int = 200):
    """Tool-call arguments for the log (finding 32): numbers and short strings as they are,
    long strings (exec input, an encrypted spawn message; finding 36) as their length."""
    if isinstance(args, dict):
        return {k: (v if not isinstance(v, str) or len(v) <= limit else f"<{len(v)} chars>") for k, v in args.items()}
    if isinstance(args, str) and len(args) > limit:
        return f"<{len(args)} chars>"
    return args


def expect(kind: str, wanted: Iterable[str], chat: Chat, step: str) -> None:
    wanted = list(wanted)
    if kind not in wanted:
        raise Stop("needs_session", f"chat {chat.label} {step}: expected {wanted}, got {kind}")


def open_chat(label: str, *, herdr: Herdr, index: SessionIndex, log, workspace: str, cwd: str, launch: str,
              registry: PidRegistry, process_name: str = "codex", ready_s: float = 60,
              clock=time.time, sleep=time.sleep, markers: Iterable[str] = ()) -> Chat:
    """Open a tab, run ``launch`` in it with ``pane run`` (finding 1), wait for the agent, record its pid."""
    r = herdr.tab_create(workspace, cwd, label)
    pane = r["result"]["root_pane"]["pane_id"]
    c = Chat(label, pane, herdr, index, log, clock, sleep, markers=markers)
    c.tab = r["result"]["tab"]["tab_id"]
    log.event("tab", chat=label, tab=c.tab, pane=pane)
    sleep(2)
    herdr.pane_run(pane, launch)
    log.event("launch", chat=label, pane=pane, command=launch)
    t0 = clock()
    while True:
        agent, st = herdr.agent_status(pane)
        if agent == process_name and st in IDLE_STATUSES:
            break
        if st == "blocked":
            log.event("blocked_at_launch", chat=label, screen=herdr.pane_read(pane, "recent", 60)[-6000:])
            raise Stop("blocked", f"chat {label}: the agent asked something at launch")
        if clock() - t0 >= ready_s:
            raise Stop("driver_error", f"chat {label}: {process_name} not ready in {ready_s} s")
        sleep(1)
    info = herdr.process_info(pane)
    pids = [p["pid"] for p in info["foreground_processes"] if p.get("name") == process_name]
    if len(pids) != 1:
        raise Stop("driver_error", f"chat {label}: expected one {process_name} foreground process, got {info}")
    c.pid = pids[0]
    registry.record(label, c.pid)
    log.event("ready", chat=label, pid=c.pid, argv=[p.get("argv") for p in info["foreground_processes"]])
    return c
