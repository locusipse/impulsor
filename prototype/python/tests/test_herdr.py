import json
import unittest
from types import SimpleNamespace

from prompter_proto import herdr as hd

STATUS = """
  >_ OpenAI Codex (v0.172.0)
  old banner, ignored
  >_ OpenAI Codex (v0.172.0)
│  Account:             someone (Plus)                       │
│  Server:              Local background server              │
│  Model:               model-x (reasoning medium)           │
│  Directory:           /FIXTURE                             │
│  Permissions:         Workspace (Ask for approval)         │
│  Session:             01a22951-53d3-7a03-a324-1e56b98ae8ec │
│  Usage limits:        12% used                             │
"""


class Status(unittest.TestCase):
    def test_keeps_only_non_account_lines(self):
        s = hd.parse_status_screen(STATUS)
        self.assertTrue(s.found)
        self.assertEqual(s.fields["Server"], "Local background server")
        self.assertEqual(s.fields["Permissions"], "Workspace (Ask for approval)")
        self.assertEqual(s.fields["Directory"], "/FIXTURE")
        self.assertEqual(s.session_id, "01a22951-53d3-7a03-a324-1e56b98ae8ec")
        joined = "\n".join(s.lines)
        self.assertNotIn("Account", joined)
        self.assertNotIn("Usage", joined)
        self.assertEqual(len(s.lines), 5)

    def test_no_banner(self):
        s = hd.parse_status_screen("Server: x")
        self.assertFalse(s.found)
        self.assertIsNone(s.session_id)


class Wrapper(unittest.TestCase):
    def setUp(self):
        self.calls = []
        self.out = {}

        def runner(argv):
            self.calls.append(argv)
            key = " ".join(argv[1:3])
            return SimpleNamespace(returncode=0, stdout=self.out.get(key, "{}"), stderr="")

        self.h = hd.Herdr(runner)

    def test_argv(self):
        self.h.tab_create("ws", "/FIXTURE", "t071-A")
        self.h.pane_run("p1", "cd /FIXTURE && codex")
        self.h.pane_read("p1", "recent", 200)
        self.h.send_text("p1", "/status")
        self.h.send_keys("p1", "enter")
        self.h.agent_prompt("p1", "Continue.")
        self.h.tab_close("t1")
        self.assertEqual([c[1:] for c in self.calls], [
            ["tab", "create", "--workspace", "ws", "--cwd", "/FIXTURE", "--label", "t071-A", "--no-focus"],
            ["pane", "run", "p1", "cd /FIXTURE && codex"],
            ["pane", "read", "p1", "--source", "recent", "--lines", "200"],
            ["pane", "send-text", "p1", "/status"],
            ["pane", "send-keys", "p1", "enter"],
            ["agent", "prompt", "p1", "Continue."],
            ["tab", "close", "t1"]])

    def test_agent_status_and_process_info(self):
        self.out["agent list"] = json.dumps({"result": {"agents": [{"pane_id": "p1", "agent": "codex", "agent_status": "done"}]}})
        self.out["pane process-info"] = json.dumps({"result": {"process_info": {"foreground_processes": [{"pid": 7, "name": "codex"}]}}})
        self.assertEqual(self.h.agent_status("p1"), ("codex", "done"))
        self.assertEqual(self.h.agent_status("p2"), (None, None))
        self.assertEqual(self.h.process_info("p1")["foreground_processes"][0]["pid"], 7)

    def test_failure_raises(self):
        h = hd.Herdr(lambda argv: SimpleNamespace(returncode=1, stdout="", stderr="no socket"))
        with self.assertRaises(hd.HerdrError):
            h.pane_run("p", "x")

    def test_raw_text(self):
        self.out["pane read"] = "plain screen text"
        self.assertEqual(self.h.pane_read("p1", "visible"), "plain screen text")


if __name__ == "__main__":
    unittest.main()
