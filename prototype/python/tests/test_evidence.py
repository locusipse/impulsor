import json
import unittest
from types import SimpleNamespace

from prompter_proto import evidence as ev
from tests.helpers import FakeClock, tmpdir


class Log(unittest.TestCase):
    def test_stamps_its_own_time(self):
        clock = FakeClock(1795972796.306)
        log = ev.EvidenceLog(tmpdir(self) / "a" / "driver-A.jsonl", clock=clock)
        rec = log.event("sent", chat="A")
        self.assertEqual(rec["t"], "2026-11-29T17:19:56.306Z")
        with self.assertRaises(ValueError):
            log.event("sent", t="2026-11-29T17:00Z")  # finding 22

    def test_start_record_names_the_code(self):
        d = tmpdir(self)
        driver = d / "driver.py"
        driver.write_text("print('x')\n")
        fake = lambda argv: SimpleNamespace(stdout=f"{argv[0]} 9.9.9\n")
        log = ev.EvidenceLog(d / "l.jsonl")
        rec = log.start("A", driver=driver, versions=ev.tool_versions(fake))
        self.assertEqual(rec["driver_sha256"], ev.sha256_file(driver))
        self.assertEqual(len(rec["library_sha256"]), 64)
        self.assertIn("codex_reader.py", rec["library_files"])
        self.assertEqual((rec["codex"], rec["herdr"]), ("codex 9.9.9", "herdr 9.9.9"))
        self.assertTrue(rec["python"])

    def test_missing_tool_reads_none(self):
        def runner(argv):
            raise FileNotFoundError(argv[0])
        self.assertEqual({k: v for k, v in ev.tool_versions(runner).items() if k != "python"},
                         {"codex": None, "herdr": None})


class Resume(unittest.TestCase):
    def log(self, events, tail=""):
        p = tmpdir(self) / "driver-B.jsonl"
        p.write_text("".join(json.dumps(e) + "\n" for e in events) + tail)
        return p

    def test_b_from_b5(self):
        events = [
            {"t": "1", "event": "start", "chat": "B", "driver_sha256": "45ee", "library_sha256": None},
            {"t": "2", "event": "tab", "chat": "B", "tab": "wD:t6", "pane": "wD:p7"},
            {"t": "3", "event": "launch", "chat": "B", "pane": "wD:p7", "command": "codex"},
            {"t": "4", "event": "ready", "chat": "B", "pid": 23204, "argv": [["codex"]]},
            {"t": "5", "event": "precheck", "chat": "B", "thread": "01a22851-e500-7602-b6f6-6daf8829db47"},
            {"t": "6", "event": "sent", "chat": "B", "step": "B4"},
            {"t": "7", "event": "stop", "code": 3, "reason": "B4"},
            {"t": "8", "event": "start", "chat": "B-from-B5", "driver_sha256": "519e", "library_sha256": None},
        ]
        st = ev.resume_state(self.log(events, tail='{"t": "9", "event": "res'), "B")
        self.assertTrue(st.complete)
        self.assertEqual((st.pane, st.tab, st.thread, st.pid, st.last_step),
                         ("wD:p7", "wD:t6", "01a22851-e500-7602-b6f6-6daf8829db47", 23204, "B4"))
        self.assertEqual([w["driver_sha256"] for w in st.writers], ["45ee", "519e"])  # finding 8

    def test_two_chats_in_one_log(self):
        events = [{"t": "1", "event": "tab", "chat": "C", "pane": "p8"},
                  {"t": "2", "event": "ready", "chat": "C", "pid": 1},
                  {"t": "3", "event": "precheck", "chat": "C", "thread": "c"},
                  {"t": "4", "event": "tab", "chat": "D", "pane": "p9"},
                  {"t": "5", "event": "ready", "chat": "D", "pid": 2},
                  {"t": "6", "event": "precheck", "chat": "D", "thread": "d"}]
        p = self.log(events)
        self.assertEqual((ev.resume_state(p, "C").pane, ev.resume_state(p, "C").thread), ("p8", "c"))
        self.assertEqual((ev.resume_state(p, "D").pid, ev.resume_state(p, "D").thread), (2, "d"))
        self.assertFalse(ev.resume_state(p, "E").complete)

    def test_damaged_middle_line_raises(self):
        p = tmpdir(self) / "l.jsonl"
        p.write_text('{"event": "a"}\n{"ev\n{"event": "b"}\n')
        with self.assertRaises(json.JSONDecodeError):
            ev.read_events(p)


if __name__ == "__main__":
    unittest.main()
