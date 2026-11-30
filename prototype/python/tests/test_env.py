import os
import shutil
import subprocess
import unittest

from prompter_proto import env
from tests.helpers import FakeClock, tmpdir

CONFIG = """model = "x"

[projects."/tmp/other"]
trust_level = "trusted"

[plugins."planar@planar"]
enabled = true

[plugins."other@other"]
enabled = true
"""


class Toggles(unittest.TestCase):
    def setUp(self):
        d = tmpdir(self)
        self.path = d / "config.toml"
        self.path.write_text(CONFIG)
        self.t = env.TomlToggles(self.path, d / "changes.jsonl")

    def test_set_and_revert_by_table_key_and_value(self):
        ch = self.t.set('plugins."planar@planar"', "enabled", "false")
        self.assertEqual((ch.before, ch.after), ("true", "false"))
        self.assertEqual(self.t.get('plugins."planar@planar"', "enabled"), "false")
        self.assertEqual(self.t.get('plugins."other@other"', "enabled"), "true")
        # Another change inserts lines above the plugin entry (gate 13 F8: 365 -> 368).
        trust = self.t.set('projects."/tmp/fixture"', "trust_level", '"trusted"')
        self.assertTrue(trust.created_table)
        text = self.path.read_text()
        self.path.write_text(text.replace("[projects.\"/tmp/other\"]", "[projects.\"/tmp/fixture2\"]\na = 1\n\n[projects.\"/tmp/other\"]"))
        self.t.revert(ch)
        self.assertEqual(self.t.get('plugins."planar@planar"', "enabled"), "true")
        self.assertEqual(self.t.get('plugins."other@other"', "enabled"), "true")
        self.t.revert(trust)
        self.assertNotIn('[projects."/tmp/fixture"]', self.path.read_text())

    def test_revert_refuses_a_changed_value(self):
        ch = self.t.set('plugins."planar@planar"', "enabled", "false")
        self.path.write_text(self.path.read_text().replace("enabled = false", "enabled = maybe"))
        before = self.path.read_text()
        with self.assertRaises(ValueError):
            self.t.revert(ch)
        self.assertEqual(self.path.read_text(), before)

    def test_revert_all_from_the_log_in_a_new_process(self):
        self.t.set('plugins."planar@planar"', "enabled", "false")
        self.t.set('projects."/tmp/fixture"', "trust_level", '"trusted"')
        later = env.TomlToggles(self.path, self.t.log_path)
        self.assertEqual(len(later.revert_all()), 2)
        self.assertEqual(self.path.read_text().strip(), CONFIG.strip())

    def test_new_key_in_existing_table(self):
        ch = self.t.set('plugins."other@other"', "pinned", "true")
        self.assertIsNone(ch.before)
        self.t.revert(ch)
        self.assertEqual(self.path.read_text(), CONFIG)

    def test_array_lines_are_not_headers(self):
        self.path.write_text('[a]\nlist = [\n  ["git", "status"],\n]\nk = 1\n')
        self.assertEqual(self.t.get("a", "k"), "1")


class Manifest(unittest.TestCase):
    def make(self):
        root = tmpdir(self) / "fix"
        (root / "home" / "projects").mkdir(parents=True)
        (root / "home" / "projects" / "prd.md").write_text("PRD-R1\n")
        (root / "home" / "settings.yaml").write_text("worktree: none\n")
        (root / ".codex").mkdir()
        (root / ".codex" / "config.toml").write_text("x = 1\n")
        return root

    def test_snapshot_write_load_verify(self):
        root = self.make()
        excl = ("*/.git/*", ".codex/config.toml")
        m = env.snapshot(root, excl)
        self.assertEqual(sorted(m), ["home/projects/prd.md", "home/settings.yaml"])
        listing = root.parent / "fixture-listing.txt"
        env.write_manifest(m, listing)
        with open(listing, "a") as f:
            f.write("# a note line the loader ignores\n")
        self.assertEqual(env.load_manifest(listing), m)
        self.assertTrue(env.verify(root, m, excl).ok)
        (root / "home" / "projects" / "prd.md").write_text("changed\n")
        (root / "home" / "settings.yaml").unlink()
        (root / "home" / "stray.md").write_text("x")
        r = env.verify(root, m, excl)
        self.assertEqual((r.changed, r.missing, r.unlisted, r.ok),
                         (["home/projects/prd.md"], ["home/settings.yaml"], ["home/stray.md"], False))

    def test_shasum_compatible(self):
        if not shutil.which("shasum"):
            self.skipTest("no shasum")
        root = self.make()
        listing = root.parent / "l.txt"
        env.write_manifest(env.snapshot(root, (".codex/*",)), listing)
        p = subprocess.run(["shasum", "-a", "256", "-c", "--quiet", str(listing)], cwd=root, capture_output=True)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)

    def test_rebuild(self):
        if not shutil.which("git"):
            self.skipTest("no git")
        src = self.make()
        repo = src / "repos" / "widgets-a"
        repo.mkdir(parents=True)
        g = lambda *a: subprocess.run(["git", "-C", str(repo), *a], check=True, capture_output=True, text=True).stdout
        g("init", "-q")
        g("-c", "user.name=t", "-c", "user.email=test", "commit", "-q", "--allow-empty", "-m", "base")
        base = g("rev-parse", "--short", "HEAD").strip()
        excl = ("*/.git/*", ".codex/config.toml")
        manifest = env.snapshot(src, excl)
        (repo / "junk.txt").write_text("from a chat\n")
        g("-c", "user.name=t", "-c", "user.email=test", "commit", "-q", "--allow-empty", "-m", "chat")
        dest = src.parent / "rebuilt"
        prepared = []
        r = env.rebuild(src, dest, manifest, exclude=excl, prepare=prepared.append,
                        repos=["repos/widgets-a"], base=base)
        self.assertEqual(prepared, [dest])
        self.assertTrue(r.ok, r)
        with self.assertRaises(env.FixtureError):
            env.rebuild(src, dest, manifest)


class Quiesce(unittest.TestCase):
    def test_waits_for_quiet_tree(self):
        d = tmpdir(self)
        f = d / "rollout.jsonl"
        f.write_text("x")
        clock = FakeClock(os.path.getmtime(f))
        tree = [f]

        def sleep(s):
            clock.sleep(s)
            if clock() - os.path.getmtime(f) > 30 and len(tree) == 1:
                late = d / "late-child.jsonl"
                late.write_text("y")
                os.utime(late, (clock(), clock()))
                tree.append(late)  # a child that appears while waiting (finding 28)

        r = env.quiesce(lambda: tree, quiet_s=120, timeout_s=3600, poll_s=5, clock=clock, sleep=sleep)
        self.assertTrue(r.quiet)
        self.assertEqual(len(r.files), 2)
        self.assertGreaterEqual(r.waited_s, 150)

    def test_timeout(self):
        d = tmpdir(self)
        f = d / "r.jsonl"
        f.write_text("x")
        clock = FakeClock(os.path.getmtime(f))

        def sleep(s):
            clock.sleep(s)
            os.utime(f, (clock(), clock()))  # keeps changing

        r = env.quiesce(lambda: [f], quiet_s=60, timeout_s=100, poll_s=10, clock=clock, sleep=sleep)
        self.assertFalse(r.quiet)


class TeardownOrder(unittest.TestCase):
    def test_stops_at_first_failure(self):
        ran = []
        steps = [env.Step("quiet", lambda: ran.append("quiet"), lambda: True),
                 env.Step("archive", lambda: ran.append("archive"), lambda: False),
                 env.Step("quit", lambda: ran.append("quit"))]
        out = env.Teardown(steps).run()
        self.assertEqual(ran, ["quiet", "archive"])
        self.assertEqual([o["ok"] for o in out], [True, False])

    def test_exception_is_recorded(self):
        def boom():
            raise RuntimeError("pgrep found a chat")
        out = env.Teardown([env.Step("quit", boom), env.Step("close", lambda: None)]).run()
        self.assertEqual(len(out), 1)
        self.assertIn("pgrep", out[0]["error"])


if __name__ == "__main__":
    unittest.main()
