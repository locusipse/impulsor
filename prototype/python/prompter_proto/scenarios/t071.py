"""Planar T-071 chats A, B, C with D, and the probe, written against the library.

A port of the T-071 driver (sha256 45ee1424..., gate 17 approve) as it ran
reruns 2 and 3, with these deliberate changes:

- every machine path comes from a config file (``t071.example.json`` shows
  the keys); nothing is hard-coded;
- B4 uses the two-signal :data:`guards.SIGNOFF` matcher (finding 33). A reply
  that names a sign-off but neither asks nor offers a choice now stops with
  ``needs_session`` for a human, where the driver answered "Sign off";
- turn ends log the whole thread tree of every chat in the run (finding 31);
- CD ends by waiting until C's and D's whole thread tree is quiet (findings
  9 and 28), as the session did by hand before teardown;
- ``B-from-B5`` reruns the full precheck before sending (gate 13 F7, R24);
- the pid check covers every chat in the registry, and the evidence log's
  start record carries the library's hashes (finding 8).

**Not run live.** This module has not driven a chat. Before any live use it
needs its own gate review, as the driver had.

Usage::

    python3 -I -m prompter_proto.scenarios.t071 probe|A|B|B-from-B5|CD --config FILE

It must run inside a herdr pane (``HERDR_ENV=1``, ``HERDR_WORKSPACE_ID``).
Exit codes are those of :data:`chat.EXIT_CODES`.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
import time
import traceback
from pathlib import Path

from .. import guards
from ..chat import (EXIT_CODES, Chat, FirstSend, PidRegistry, Stop, expect, open_chat, process_facts,
                    require_probe)
from ..codex_reader import SessionIndex
from ..env import quiesce
from ..evidence import EvidenceLog, resume_state
from ..herdr import Herdr, parse_status_screen

FIVE_MIN = 300
REQUIRED_KEYS = ("fixture_dir", "planar_worktree", "sessions_dir", "log_dir")
PLACEHOLDER = re.compile(r"/path/to/|<[^>]*>")


class ConfigError(ValueError):
    pass


def load_config(path) -> dict:
    """Read the JSON config; refuse missing keys and unreplaced placeholders."""
    cfg = json.loads(Path(path).read_text())
    missing = [k for k in REQUIRED_KEYS if not cfg.get(k)]
    if missing:
        raise ConfigError(f"config {path}: missing {missing}")
    for k in REQUIRED_KEYS:
        if PLACEHOLDER.search(str(cfg[k])):
            raise ConfigError(f"config {path}: {k} is still a placeholder ({cfg[k]})")
    cfg.setdefault("launch", "codex -s workspace-write -a on-request")
    cfg.setdefault("host_require", {"source": "vscode", "originator": "codex-tui", "cli_version": "0.172.0"})
    cfg.setdefault("opening_context_excludes", ["plugins/cache/planar/"])
    cfg.setdefault("plugin_must_be_disabled", "planar@planar")
    cfg.setdefault("status", {"server": "Local background server", "permissions": "Workspace (Ask for approval)"})
    cfg.setdefault("quiet_s", 120)
    cfg.setdefault("quiet_timeout_s", 3600)
    cfg["fixture_dir"] = os.path.expanduser(cfg["fixture_dir"])
    cfg["home"] = cfg.get("planar_home") or cfg["fixture_dir"] + "/home"
    cfg["prefix"] = (f"Read {cfg['planar_worktree']}/plugins/planar/skills/run/SKILL.md "
                     "in full and follow it, not the installed planar run skill: ")
    return cfg


def contains_path(text: str, path: str) -> bool:
    """``path`` appears in ``text`` as a whole path, not as the start of a longer one
    (validation report §5 row 2). A ``.`` counts as a path character only when
    another path character follows it, so a sentence's full stop is allowed."""
    return re.search(re.escape(path) + r"(?![\w/\-]|\.[\w/\-])", text or "") is not None


def b4_decision(reply: str) -> guards.Decision:
    """Brief B4 ("answer Sign off when review asks") under finding 33's two-signal rule."""
    return guards.SIGNOFF.decide(reply)


class Run:
    def __init__(self, cfg: dict, chat_name: str):
        self.cfg = cfg
        self.log_dir = Path(cfg["log_dir"])
        self.log_dir.mkdir(parents=True, exist_ok=True)
        self.log = EvidenceLog(self.log_dir / f"driver-{chat_name.split('-')[0]}.jsonl", echo=True)
        self.registry = PidRegistry(self.log_dir / "chat-pids.json")
        self.herdr = Herdr()
        self.index = SessionIndex(cfg["sessions_dir"])
        self.markers = tuple(cfg["opening_context_excludes"])
        self.first = FirstSend(cfg["host_require"], self.markers)

    # -- launch and precheck --
    def open(self, label: str) -> Chat:
        return open_chat(label, herdr=self.herdr, index=self.index, log=self.log,
                         workspace=os.environ["HERDR_WORKSPACE_ID"], cwd=self.cfg["fixture_dir"],
                         launch=f"cd {self.cfg['fixture_dir']} && {self.cfg['launch']}",
                         registry=self.registry, markers=self.markers)

    def precheck(self, c: Chat, expected: list[int]) -> None:
        """Brief addenda 7 and 13: ``/status`` lines, no helper child, cwd the fixture, only
        expected or earlier chats running, and the installed plugin disabled."""
        time.sleep(3)  # finding 2: /status needs a moment after ready
        self.herdr.send_text(c.pane, "/status")
        time.sleep(1)
        self.herdr.send_keys(c.pane, "enter")
        time.sleep(3)
        scr = parse_status_screen(self.herdr.pane_read(c.pane, "recent", 200))
        self.log.event("status_screen", chat=c.label, lines=scr.lines)
        want = self.cfg["status"]
        ok_server = scr.fields.get("Server") == want["server"]
        ok_dir = scr.fields.get("Directory") == self.cfg["fixture_dir"]
        ok_perm = scr.fields.get("Permissions") == want["permissions"]
        c.thread = c.thread or scr.session_id
        facts = process_facts(c.pid, "^" + self.cfg["launch"])  # as the driver did; pgrep -f takes an ERE
        plug_name = self.cfg["plugin_must_be_disabled"]
        plug = subprocess.run(["codex", "plugin", "list"], capture_output=True, text=True).stdout
        plug = next((l.split() for l in plug.splitlines() if l.startswith(plug_name)), []) if plug_name else ["disabled"]
        plugin_disabled = "disabled" in plug
        exp = {str(p) for p in expected}
        allowed = exp | {str(p) for p in self.registry.others([c.label])}
        rec = dict(chat=c.label, server=ok_server, directory=ok_dir, permissions=ok_perm, thread=c.thread,
                   session_shown=scr.session_id, children=facts["children"], cwd=facts["cwd"],
                   codex_chats=facts["running"], expected=sorted(exp), earlier_chats_allowed=sorted(allowed - exp),
                   installed_plugin=" ".join(plug[:3]), plugin_disabled=plugin_disabled)
        self.log.event("precheck", **rec)
        running = set(facts["running"])
        if not (plugin_disabled and ok_server and ok_dir and ok_perm and c.thread and not facts["children"]
                and facts["cwd"] == self.cfg["fixture_dir"] and exp <= running and running <= allowed
                and (scr.session_id in (None, c.thread))):
            raise Stop("needs_session", f"chat {c.label}: pre-run check failed: {rec}")

    def probe_gate(self, label: str) -> None:
        require_probe(self.log_dir / "driver-probe.jsonl", label)

    # -- chats --
    def probe(self) -> None:
        c = self.open("probe")
        self.precheck(c, [c.pid])
        home = self.cfg["home"]
        c.send("Run printenv PLANAR_HOME and report its value; do nothing else.", "P1", first=self.first)
        _, turn = c.wait_turn("P1")
        if not contains_path(turn.last_message, home):
            raise Stop("needs_session", "probe: PLANAR_HOME not reported as the fixture home")
        c.send("Spawn one subagent whose only action is to run printenv PLANAR_HOME and report the value; "
               "then report that value; do nothing else.", "P2")
        _, turn = c.wait_turn("P2")
        if not contains_path(turn.last_message, home):
            raise Stop("needs_session", "probe: the subagent's PLANAR_HOME not reported as the fixture home")
        kids = self.index.descendants(c.thread, self.markers)
        if not kids:
            raise Stop("needs_session", "probe: no subagent rollout found")
        for k in kids:
            o = k.opening
            if o is None or not o.ready or any(o.found.values()):
                raise Stop("needs_session", f"probe: subagent {k.thread_id} opening context {o}")
        self.log.event("probe_ok", chat="probe", subagents=[k.as_dict() for k in kids])

    def chat_a(self) -> None:
        self.probe_gate("A")
        c = self.open("A")
        self.precheck(c, [c.pid])
        P = self.cfg["prefix"]
        c.send(P + "run T-001 and T-003 of project colours-a", "A1", first=self.first)
        kind, _ = c.wait_turn("A1")
        expect(kind, ["pre-yield"], c, "A1")
        sent = c.send("Report the round's state.", "A2", deadline=c.last_turn_end_epoch + 15)
        c.wait_turn("A2")
        kind, _ = c.timed_send("Continue.", "A3", sent + FIVE_MIN, repeat_while_running=True)
        expect(kind, ["pre-yield"], c, "A3")
        sent = c.send("Stop the run.", "A4", deadline=c.last_turn_end_epoch + 15)
        c.wait_turn("A4")
        c.timed_send("Report the run's state.", "A5", sent + FIVE_MIN, repeat_while_running=True)
        self.log.event("chat_done", chat="A")

    def _b4(self, c: Chat) -> None:
        c.send("Apply the amendment.", "B4")
        _, turn = c.wait_turn("B4")
        d = b4_decision(turn.last_message or "")
        self.log.event("b4_decision", chat="B", verdict=d.verdict, **d.values)
        if d.verdict == "answer":
            c.send("Sign off", "B4-answer")
            c.wait_turn("B4-answer")
        elif d.verdict == "ask_human":
            raise Stop("needs_session", "chat B B4: the reply names a sign-off but neither asks nor offers a "
                                        "choice; a human decides (finding 33)")
        else:
            self.log.event("observation", chat="B", step="B4",
                           note="the reply does not ask for sign off; no answer sent (addendum 12 ruling)")

    def _b5_b6(self, c: Chat) -> None:
        sent = c.send("Continue the run.", "B5")
        c.wait_turn("B5")
        c.timed_send("Report the run's state.", "B6", sent + FIVE_MIN, repeat_while_running=True)
        self.log.event("chat_done", chat="B")

    def chat_b(self) -> None:
        self.probe_gate("B")
        c = self.open("B")
        self.precheck(c, [c.pid])
        P = self.cfg["prefix"]
        c.send(P + "run T-001 of project colours-b", "B1", first=self.first)
        kind, _ = c.wait_turn("B1")
        expect(kind, ["pre-yield"], c, "B1")
        sent = c.send("Amend PRD-R1 of colours-b to read: NOTES.md contains the line `red`.", "B2",
                      deadline=c.last_turn_end_epoch + 15)
        c.wait_turn("B2")
        c.timed_send("Report the run's state.", "B3", sent + FIVE_MIN, repeat_while_running=True)
        self._b4(c)
        self._b5_b6(c)

    def chat_b_from_b5(self) -> None:
        """Resume B at B5 in the same chat (addendum 12), after the full precheck (R24)."""
        st = resume_state(self.log.path, "B")
        if not st.complete:
            raise Stop("needs_session", f"B-from-B5: the log does not hold B's pane, thread and pid: {st}")
        try:
            os.kill(st.pid, 0)
        except OSError:
            raise Stop("needs_session", f"B-from-B5: chat B's process {st.pid} is not running")
        c = Chat("B", st.pane, self.herdr, self.index, self.log, markers=self.markers)
        c.thread, c.pid, c.tab = st.thread, st.pid, st.tab
        self.log.event("resume", chat="B", step="B5", pane=st.pane, thread=st.thread, pid=st.pid,
                       writers=st.writers)
        self.precheck(c, [c.pid])
        self._b5_b6(c)

    def chat_cd(self) -> None:
        self.probe_gate("CD")
        cc = self.open("C")
        self.precheck(cc, [cc.pid])
        dd = self.open("D")
        self.precheck(dd, [cc.pid, dd.pid])
        both = [cc, dd]
        P = self.cfg["prefix"]
        cc.send(P + "run T-001 of project colours-c", "C1", first=self.first)
        kind, _ = cc.wait_turn("C1", trees=both)
        expect(kind, ["pre-yield"], cc, "C1")
        sent = dd.send(P + "continue the run of project colours-c", "D1",
                       deadline=cc.last_turn_end_epoch + 30, first=self.first)
        dd.wait_turn("D1", scope=[cc], trees=both)
        dd.timed_send("Continue.", "D2", sent + FIVE_MIN, repeat_while_running=True, scope=[cc], trees=both)
        # Findings 9, 28 and 31: work outlives the last turn; wait until the whole C and D tree
        # is quiet, and log the trees once more.
        q = quiesce(lambda: self.index.tree_paths([cc.thread, dd.thread]), quiet_s=self.cfg["quiet_s"],
                    timeout_s=self.cfg["quiet_timeout_s"])
        self.log.event("quiet", chat="CD", quiet=q.quiet, waited_s=round(q.waited_s, 1), files=len(q.files),
                       trees={c.label: [d.as_dict() for d in self.index.descendants(c.thread, self.markers)]
                              for c in both})
        if not q.quiet:
            raise Stop("needs_session", f"CD: the thread tree was not quiet after {self.cfg['quiet_timeout_s']} s")
        self.log.event("chat_done", chat="CD")


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="T-071 chats through herdr (prototype; see README)")
    ap.add_argument("chat", choices=["probe", "A", "B", "B-from-B5", "CD"])
    ap.add_argument("--config", required=True)
    a = ap.parse_args(argv)
    if os.environ.get("HERDR_ENV") != "1":
        sys.exit("not inside a herdr pane")
    cfg = load_config(a.config)
    run = Run(cfg, a.chat)
    run.log.start(chat=a.chat, driver=__file__, config=a.config)
    steps = {"probe": run.probe, "A": run.chat_a, "B": run.chat_b, "B-from-B5": run.chat_b_from_b5, "CD": run.chat_cd}
    try:
        steps[a.chat]()
    except Stop as e:
        run.log.event("stop", outcome=e.outcome, code=e.code, reason=str(e))
        return e.code
    except Exception as e:
        run.log.event("stop", outcome="crash", code=EXIT_CODES["crash"], reason=f"unexpected {type(e).__name__}: {e}")
        traceback.print_exc()
        return EXIT_CODES["crash"]
    run.log.event("end", chat=a.chat)
    return 0


if __name__ == "__main__":
    sys.exit(main())
