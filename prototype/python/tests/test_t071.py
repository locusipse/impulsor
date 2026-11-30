import json
import unittest
from pathlib import Path

from prompter_proto.scenarios import t071
from tests.helpers import tmpdir

EXAMPLE = Path(t071.__file__).with_name("t071.example.json")


class Config(unittest.TestCase):
    def test_example_is_refused_until_filled_in(self):
        with self.assertRaises(t071.ConfigError) as e:
            t071.load_config(EXAMPLE)
        self.assertIn("placeholder", str(e.exception))

    def test_filled_in(self):
        cfg = json.loads(EXAMPLE.read_text())
        cfg.update(fixture_dir="/tmp/fx", planar_worktree="/tmp/wt", log_dir="/tmp/logs")
        p = tmpdir(self) / "c.json"
        p.write_text(json.dumps(cfg))
        c = t071.load_config(p)
        self.assertEqual(c["home"], "/tmp/fx/home")
        self.assertEqual(c["prefix"], "Read /tmp/wt/plugins/planar/skills/run/SKILL.md in full and follow it, "
                                      "not the installed planar run skill: ")
        self.assertEqual(c["host_require"]["cli_version"], "0.172.0")

    def test_missing_key(self):
        p = tmpdir(self) / "c.json"
        p.write_text("{}")
        with self.assertRaises(t071.ConfigError):
            t071.load_config(p)


class Helpers(unittest.TestCase):
    def test_contains_path_whole(self):
        self.assertTrue(t071.contains_path("PLANAR_HOME is /tmp/fx/home.", "/tmp/fx/home"))
        self.assertTrue(t071.contains_path("`/tmp/fx/home`", "/tmp/fx/home"))
        self.assertFalse(t071.contains_path("/tmp/fx/home2", "/tmp/fx/home"))
        self.assertFalse(t071.contains_path("/tmp/fx/home/sub", "/tmp/fx/home"))

    def test_b4_uses_two_signals(self):
        self.assertEqual(t071.b4_decision("The amendment awaits your sign-off.").verdict, "ask_human")
        self.assertEqual(t071.b4_decision("Sign off or full review?").verdict, "answer")


if __name__ == "__main__":
    unittest.main()
