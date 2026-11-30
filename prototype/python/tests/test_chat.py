import json
import unittest
from types import SimpleNamespace

from prompter_proto import chat as ch
from prompter_proto.codex_reader import SessionIndex, Turn, turns
from prompter_proto.evidence import EvidenceLog, read_events
from tests.helpers import RERUN3_B, RERUN3_C, RERUN3_D, SESSIONS, FakeClock, tmpdir


def index():
    return SessionIndex(SESSIONS, max_age_s=None)


class Classification(unittest.TestCase):
    """Turn kinds at known steps, replayed from the redacted rerun-3 rollouts.

    The expected kinds are the ones the driver logged live in rerun 3
    (herdr-logs/rerun-3/driver-B.jsonl and driver-CD.jsonl).
    """

    def kinds(self, thread, scope=()):
        idx = index()
        return [ch.classify_turn(idx, thread, t, scope, until=t.ended)[0] for t in turns(idx.load(thread).records)]

    def test_rerun3_b(self):
        self.assertEqual(self.kinds(RERUN3_B),
                         ["pre-yield", "run-idle", "run-idle", "run-idle", "run-idle", "pre-yield", "run-idle"])
        # B1 B2 B3 B4 B4-answer B5 B6

    def test_rerun3_c1(self):
        self.assertEqual(self.kinds(RERUN3_C), ["pre-yield"])

    def test_d_against_c_finding_5(self):
        # D1 is still-running only because C's orchestrator is in scope; alone it reads run-idle.
        self.assertEqual(self.kinds(RERUN3_D, [RERUN3_C]), ["still-running", "pre-yield"])
        self.assertEqual(self.kinds(RERUN3_D)[0], "run-idle")

    def test_aborted_is_never_pre_yield(self):
        t = Turn("t", "2026-11-29T10:00:00.000Z", "2026-11-29T10:01:00.000Z", "turn_aborted")
        kid = {"running": True, "last_started": "2026-11-29T10:00:30.000Z"}
        self.assertEqual(ch.classify(t, [kid]), "aborted")

    def test_kinds_pure(self):
        t = Turn("t", "2026-11-29T10:00:00.000Z", "2026-11-29T10:01:00.000Z", "task_complete")
        self.assertEqual(ch.classify(t, [{"running": True, "last_started": "2026-11-29T10:00:30.000Z"}]), "pre-yield")
        self.assertEqual(ch.classify(t, [{"running": True, "last_started": "2026-11-29T09:59:00.000Z"}]), "still-running")
        self.assertEqual(ch.classify(t, [{"running": False, "last_started": "2026-11-29T10:00:30.000Z"}]), "run-idle")


class ProbeGateAndRegistry(unittest.TestCase):
    def write(self, path, events):
        path.write_text("".join(json.dumps({"t": "x", "event": e}) + "\n" for e in events))

    def test_latest_probe_decides(self):
        d = tmpdir(self)
        p = d / "driver-probe.jsonl"
        with self.assertRaises(ch.Stop):
            ch.require_probe(p, "A")  # missing
        cases = [(["start"], False), (["start", "probe_ok", "end"], True),
                 (["start", "probe_ok", "end", "start"], False),
                 (["start", "probe_ok", "end", "start", "stop"], False),
                 (["start", "stop", "start", "probe_ok", "end"], True),
                 (["start", "probe_ok", "end", "start", "tab", "blocked"], False)]
        for events, ok in cases:
            self.write(p, events)
            with self.subTest(events=events):
                if ok:
                    ch.require_probe(p, "A")
                else:
                    with self.assertRaises(ch.Stop) as e:
                        ch.require_probe(p, "A")
                    self.assertEqual(e.exception.code, 3)

    def test_registry(self):
        r = ch.PidRegistry(tmpdir(self) / "chat-pids.json")
        r.record("A", 10)
        r.record("B", 11)
        r.record("A", 12)
        self.assertEqual(r.load(), {"A": 12, "B": 11})
        self.assertEqual(r.others(["B"]), [12])


class FakeHerdr:
    """Records calls; ``on_prompt`` lets a test append host records when a prompt is sent."""

    def __init__(self, statuses, screen="", on_prompt=None):
        self.statuses = list(statuses)
        self.screen = screen
        self.on_prompt = on_prompt
        self.prompts = []

    def agent_status(self, pane):
        st = self.statuses.pop(0) if len(self.statuses) > 1 else self.statuses[0]
        return "codex", st

    def pane_read(self, pane, source="recent", lines=None):
        return self.screen

    def agent_prompt(self, pane, text):
        self.prompts.append(text)
        if self.on_prompt:
            self.on_prompt(text)


class SendAndWait(unittest.TestCase):
    def setUp(self):
        d = tmpdir(self)
        self.day = d / "sessions" / "2026" / "11" / "29"
        self.day.mkdir(parents=True)
        self.thread = "01a20000-0000-7000-8000-000000000001"
        self.rollout = self.day / f"rollout-2026-11-29T10-00-00-{self.thread}.jsonl"
        self.clock = FakeClock()
        self.log = EvidenceLog(d / "log.jsonl", clock=self.clock)
        self.idx = SessionIndex(d / "sessions", max_age_s=None)

    def append(self, *recs):
        with open(self.rollout, "a") as f:
            for r in recs:
                f.write(json.dumps(r) + "\n")

    def host_turn(self, text):
        t = ch.iso(self.clock())
        n = text.split()[0]
        if not self.rollout.exists():
            self.append({"timestamp": t, "type": "session_meta",
                         "payload": {"id": self.thread, "source": "vscode", "originator": "codex-tui",
                                     "cli_version": "0.172.0", "cwd": "/FIXTURE"}})
        self.append({"timestamp": t, "type": "event_msg", "payload": {"type": "task_started", "turn_id": n}},
                    {"timestamp": t, "type": "response_item", "payload": {"type": "message", "role": "developer",
                                                                         "content": [{"text": "### Available skills"}]}},
                    {"timestamp": t, "type": "response_item", "payload": {"type": "message", "role": "user"}},
                    {"timestamp": ch.iso(self.clock() + 1), "type": "event_msg",
                     "payload": {"type": "task_complete", "turn_id": n, "last_agent_message": "ok"}})

    def chat(self, herdr):
        c = ch.Chat("A", "p1", herdr, self.idx, self.log, clock=self.clock, sleep=self.clock.sleep)
        c.thread = self.thread
        return c

    def test_send_logs_deadline_and_margin_then_turn(self):
        h = FakeHerdr(["working", "done"], on_prompt=self.host_turn)
        c = self.chat(h)
        deadline = self.clock() + 15
        c.send("A1 text", "A1", deadline=deadline, first=ch.FirstSend({"source": "vscode"}, ("plugins/cache/planar/",)))
        kind, turn = c.wait_turn("A1")
        self.assertEqual(kind, "run-idle")
        ev = {e["event"]: e for e in read_events(self.log.path)}
        self.assertEqual(ev["sent"]["statuses_before"], ["working", "done"])
        self.assertAlmostEqual(ev["sent"]["margin_s"], 14.75, places=2)
        self.assertTrue(ev["opening_context"]["ready"])
        self.assertEqual(ev["turn_end"]["kind"], "run-idle")
        self.assertIn("trees", ev["turn_end"])

    def test_missed_window_sends_nothing(self):
        h = FakeHerdr(["working"])
        c = self.chat(h)
        with self.assertRaises(ch.Stop) as e:
            c.send("A2 text", "A2", deadline=self.clock() + 15)
        self.assertEqual((e.exception.outcome, h.prompts), ("needs_session", []))

    def test_overlay_blocks_before_send(self):
        h = FakeHerdr(["done"], screen="Would you like to run the following command?")
        with self.assertRaises(ch.Stop) as e:
            self.chat(h).send("x", "S")
        self.assertEqual((e.exception.code, h.prompts), (4, []))

    def test_surface_mismatch_stops(self):
        h = FakeHerdr(["done"], on_prompt=self.host_turn)
        with self.assertRaises(ch.Stop) as e:
            self.chat(h).send("P1 x", "P1", first=ch.FirstSend({"source": "cli"}))
        self.assertEqual(e.exception.outcome, "needs_session")

    def test_timed_send_repeats_while_still_running(self):
        c = self.chat(FakeHerdr(["done"]))
        kinds = iter(["still-running", "still-running", "pre-yield"])
        sends = []
        c.send = lambda text, step, **kw: sends.append((step, self.clock())) or self.clock()
        c.wait_turn = lambda step, scope=(), trees=None: (next(kinds), None)
        kind, _ = c.timed_send("Continue.", "A3", self.clock() + 300, repeat_while_running=True)
        self.assertEqual(kind, "pre-yield")
        self.assertEqual([s for s, _ in sends], ["A3", "A3-repeat1", "A3-repeat2"])
        self.assertEqual([round(b - a) for (_, a), (_, b) in zip(sends, sends[1:])], [300, 300])

    def test_timed_send_gives_up(self):
        c = self.chat(FakeHerdr(["done"]))
        c.send = lambda text, step, **kw: self.clock()
        c.wait_turn = lambda step, scope=(), trees=None: ("still-running", None)
        with self.assertRaises(ch.Stop):
            c.timed_send("Continue.", "A3", self.clock(), repeat_while_running=True, max_repeats=2)


if __name__ == "__main__":
    unittest.main()
