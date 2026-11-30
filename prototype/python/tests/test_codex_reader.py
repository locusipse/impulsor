import json
import shutil
import unittest
from unittest import mock

from prompter_proto import codex_reader as cr
from tests.helpers import (FIXTURES, INSTALLED_ROOT, K7, RERUN3_B, RERUN3_B_DESC, RERUN3_C, RUN1_B, RUN1_B_DESC,
                           SESSIONS, fixture_lines, records, tmpdir)


def index(root=SESSIONS):
    return cr.SessionIndex(root, max_age_s=None)


class OpeningContextCuts(unittest.TestCase):
    """Findings 14, 19, 20: the predicate on every cut copy a live poll could see."""

    def setUp(self):
        self.lines = fixture_lines(RUN1_B)
        recs = records(self.lines)
        self.user_line = next(i for i, d in enumerate(recs)
                              if d["type"] == "response_item" and d["payload"].get("role") == "user") + 1
        # Run 1 chat B: session_meta, task_started, developer lines 3 to 7, user message at line 8.
        self.assertEqual(self.user_line, 8)

    def test_cut_after_every_record(self):
        for n in range(1, len(self.lines) + 1):
            text = "".join(self.lines[:n])
            oc = cr.opening_context(cr.Rollout.parse(text).records, [INSTALLED_ROOT])
            with self.subTest(lines=n):
                if n < self.user_line:
                    self.assertFalse(oc.ready)
                    self.assertFalse(oc.lists(INSTALLED_ROOT), "absent so far must not read as a result")
                else:
                    self.assertTrue(oc.ready)
                    self.assertTrue(oc.lists(INSTALLED_ROOT))

    def test_half_written_last_line(self):
        for n in range(1, len(self.lines[:12]) + 1):
            line = self.lines[n - 1]
            for frac in (0.25, 0.5, 0.95):
                text = "".join(self.lines[:n - 1]) + line[: max(1, int(len(line.rstrip()) * frac))]
                r = cr.Rollout.parse(text)
                oc = cr.opening_context(r.records, [INSTALLED_ROOT])
                with self.subTest(line=n, frac=frac):
                    self.assertTrue(r.partial_tail)
                    self.assertEqual(r.bad_lines, 0)
                    self.assertEqual(oc.ready, n - 1 >= self.user_line)

    def test_session_meta_heading_is_not_the_opening_context(self):
        # Gate 14 F1: line 1 carries the skill heading in base_instructions.
        self.assertIn(cr.SKILLS_MARK, self.lines[0])
        oc = cr.opening_context(records(self.lines[:1]) + records(self.lines[7:8]), [INSTALLED_ROOT])
        self.assertFalse(oc.ready)

    def test_missing_skill_list_is_not_ready(self):
        cut = [l for i, l in enumerate(self.lines[:8]) if i not in (3, 4)]  # drop lines 4 and 5
        self.assertFalse(cr.opening_context(records(cut), [INSTALLED_ROOT]).ready)

    def test_negative_control_root_renamed(self):
        renamed = [l.replace(INSTALLED_ROOT, "plugins/cache/renamed/") for l in self.lines[:20]]
        oc = cr.opening_context(records(renamed), [INSTALLED_ROOT])
        self.assertTrue(oc.ready)
        self.assertFalse(oc.lists(INSTALLED_ROOT))

    def test_positive_and_real_negative_controls(self):
        idx = index()
        listed = cr.opening_context(idx.load(RUN1_B).records, [INSTALLED_ROOT])
        clean = cr.opening_context(idx.load(RERUN3_B).records, [INSTALLED_ROOT])
        self.assertTrue(listed.ready and listed.lists(INSTALLED_ROOT))
        self.assertTrue(clean.ready and not clean.lists(INSTALLED_ROOT))


class Descendants(unittest.TestCase):
    """Findings 15, 16, 31: the whole tree, at depths 1 and 2."""

    def test_run1_b_positive_control_all_listed(self):
        ds = index().descendants(RUN1_B, [INSTALLED_ROOT])
        self.assertEqual({d.thread_id: d.depth for d in ds}, RUN1_B_DESC)
        self.assertEqual({d.depth for d in ds}, {1, 2})
        for d in ds:
            self.assertTrue(d.opening.ready and d.opening.lists(INSTALLED_ROOT), d.thread_id)

    def test_rerun3_b_none_listed(self):
        ds = index().descendants(RERUN3_B, [INSTALLED_ROOT])
        self.assertEqual({d.thread_id: d.depth for d in ds}, RERUN3_B_DESC)
        for d in ds:
            self.assertTrue(d.opening.ready, d.thread_id)
            self.assertFalse(d.opening.lists(INSTALLED_ROOT), d.thread_id)

    def test_depth2_parent_links(self):
        ds = index().descendants(RERUN3_C)
        self.assertEqual([(d.depth, d.parent == RERUN3_C) for d in ds if d.depth == 1], [(1, True)])
        depth1 = next(d.thread_id for d in ds if d.depth == 1)
        self.assertTrue(all(d.parent == depth1 for d in ds if d.depth == 2))
        self.assertEqual(len([d for d in ds if d.depth == 2]), 2)

    def test_child_named_by_parent_but_rollout_missing(self):
        root = tmpdir(self) / "s"
        shutil.copytree(SESSIONS, root)
        victim = next(root.glob("*/*/*/rollout-*-01a22854-*.jsonl"))
        victim.unlink()
        ds = cr.SessionIndex(root, max_age_s=None).descendants(RUN1_B, [INSTALLED_ROOT])
        gone = [d for d in ds if d.thread_id.startswith("01a22854")]
        self.assertEqual(len(gone), 1)
        self.assertIsNone(gone[0].path)
        self.assertIsNone(gone[0].opening)


class TurnsAndCalls(unittest.TestCase):
    def test_turns_typed(self):
        ts = cr.turns(index().load(RUN1_B).records)
        self.assertEqual(len(ts), 6)  # B1 to B6 (run 1 had no B4-answer)
        self.assertTrue(all(t.end_type == "task_complete" for t in ts))
        self.assertTrue(all(t.turn_id and t.started < t.ended for t in ts))
        self.assertTrue(all(t.last_message.startswith("[redacted reply") for t in ts))

    def test_call_arguments_finding_32(self):
        ts = cr.turns(index().load(RUN1_B).records)
        waits = [c for t in ts for c in t.calls_named("wait_agent")]
        self.assertTrue(waits)
        self.assertEqual({c.arguments["timeout_ms"] for c in waits}, {60000, 15000, 10000})
        spawn = next(c for t in ts for c in t.calls_named("spawn_agent"))
        self.assertEqual(set(spawn.arguments), {"fork_turns", "message", "model", "reasoning_effort", "task_name"})
        self.assertEqual(spawn.kind, "function_call")
        execs = [c for t in ts for c in t.calls_named("exec")]
        self.assertTrue(execs and all(c.kind == "custom_tool_call" and "input" in c.arguments for c in execs))

    def test_orphan_end_ignored(self):
        recs = [{"type": "session_meta", "payload": {"id": "x"}},
                {"timestamp": "2026-11-28T10:00:00.000Z", "type": "event_msg", "payload": {"type": "task_complete", "turn_id": "z"}},
                {"timestamp": "2026-11-28T10:00:00.000Z", "type": "event_msg", "payload": {"type": "turn_aborted", "turn_id": "z"}},
                {"timestamp": "2026-11-28T10:00:01.000Z", "type": "event_msg", "payload": {"type": "task_started", "turn_id": "t1"}}]
        ts = cr.turns(recs)
        self.assertEqual(len(ts), 1)
        self.assertTrue(ts[0].running)

    def test_until_cuts_by_time(self):
        recs = index().load(RUN1_B).records
        ts = cr.turns(recs)
        cut = cr.turns(recs, until=ts[0].ended)
        self.assertEqual(len(cut), 1)
        self.assertFalse(cut[0].running)


class SurfaceAndFiles(unittest.TestCase):
    def test_version_constant_matches_fixtures(self):
        self.assertEqual(cr.CODEX_VERSION_CHECKED, "0.172.0")
        idx = index()
        for t in idx.scan():
            self.assertEqual(t.surface.cli_version, cr.CODEX_VERSION_CHECKED, t.thread_id)

    def test_tui_and_exec_surfaces_finding_29(self):
        idx = index()
        tui = cr.surface(idx.load(RUN1_B).records)
        self.assertEqual((tui.source, tui.originator, tui.cwd), ("vscode", "codex-tui", "/FIXTURE"))
        for tid, listed in K7.items():
            r = idx.load(tid)
            sf = cr.surface(r.records)
            self.assertEqual(sf.source, "exec")
            self.assertTrue(sf.cwd.startswith("/FIXTURE"))
            oc = cr.opening_context(r.records, [INSTALLED_ROOT])
            self.assertTrue(oc.ready)
            self.assertEqual(oc.lists(INSTALLED_ROOT), listed, tid)

    def test_subagent_surface(self):
        sf = cr.surface(index().load("01a22860-6dc8-7992-b56e-c451df19b581").records)
        self.assertEqual(sf.source, "subagent")
        self.assertEqual(sf.depth, 2)
        self.assertEqual(sf.parent_thread_id, "01a2285d-43c8-7cb0-bfac-eba0074f78b0")

    def test_parse_time(self):
        a = cr.parse_time("2026-11-29T17:19:56.306Z")
        self.assertEqual(cr.parse_time("2026-11-29T12:19:56.306-05:00"), a)
        self.assertEqual(cr.parse_time(1795972796).replace(microsecond=0), a.replace(microsecond=0))
        self.assertEqual(cr.parse_time(1795972796306), a)
        with self.assertRaises(ValueError):
            cr.parse_time("2026-11-29T17:19:56")

    def test_zst_rollout(self):
        tid = "01a22937-aa12-7a00-97f7-20fdc1e60641"
        idx = cr.SessionIndex(FIXTURES / "zst", max_age_s=None)
        path = idx.find(tid)
        self.assertTrue(path.name.endswith(".jsonl.zst"))
        if cr.zstd_support() is None:
            with self.assertRaises(cr.ZstdUnavailable):
                idx.load(tid)
            self.skipTest("no zstd here; checked the error instead")
        plain = index().load(tid).records
        self.assertEqual(idx.load(tid).records, plain)

    def test_zst_unavailable_message(self):
        with mock.patch.object(cr, "zstd_support", return_value=None):
            with self.assertRaises(cr.ZstdUnavailable) as e:
                cr.Rollout.load(next((FIXTURES / "zst").glob("*/*/*/*.zst")))
        self.assertIn("compression.zstd", str(e.exception))
        self.assertIn("zstd tool", str(e.exception))

    def test_zst_via_tool(self):
        if not shutil.which("zstd"):
            self.skipTest("no zstd tool")
        with mock.patch.object(cr, "zstd_support", return_value="tool"):
            r = cr.Rollout.load(next((FIXTURES / "zst").glob("*/*/*/*.zst")))
        self.assertEqual(r.records[0]["type"], "session_meta")

    def test_subagent_activity_in_parent(self):
        acts = cr.subagent_activity(index().load(RUN1_B).records)
        started = {a["agent_thread_id"] for a in acts if a["kind"] == "started"}
        self.assertEqual(started, {t for t, d in RUN1_B_DESC.items() if d == 1})


if __name__ == "__main__":
    unittest.main()
