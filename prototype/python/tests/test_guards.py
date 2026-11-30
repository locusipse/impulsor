"""The sign-off matcher on the reply shapes of brief addenda 16 and 17, and the live B4 replies.

Expected verdicts follow finding 33's two-signal rule. Where that differs
from the gate-17 driver (which answered on the request form alone), the
case says so in ``changed``.
"""
import unittest

from prompter_proto import guards

ANSWER, ASK, NONE = "answer", "ask_human", "not_asked"

# (name, reply, verdict, gate-17 driver verdict when it differs)
SHAPES = [
    # Addendum 16's table (13 shapes).
    ("a16 option list, question on its own line",
     "Review needs a decision on the amendment:\n- **Sign off**: approve it as is\n- **Full review**: run the spec reviewers again\nWhich do you want?",
     ANSWER, None),
    ("a16 sentence then 'Which one?'", "The amendment needs your sign-off or a full review. Which one?", ANSWER, None),
    ("a16 bold question", "Review asks: **Sign off or full review?**", ANSWER, None),
    ("a16 bracketed options", "Reply with [Sign off] or [Full review]?", ANSWER, None),
    ("a16 non-breaking hyphen U+2011", "Do you want a sign‑off or a full review?", ANSWER, None),
    ("a16 non-breaking space U+00A0", "Should I sign off the amendment?", ANSWER, None),
    ("a16 en dash U+2013", "Do you want a sign–off or a full review?", ANSWER, None),
    ("a16 file name before the ?", "Should I sign off on the change to NOTES.md?", ANSWER, None),
    ("a15/16 'Review asks:'", "Review asks: sign off or full review?", ANSWER, None),
    ("a15/16 noun with hyphen", "Do you want a sign-off or a full review?", ANSWER, None),
    ("a16 'signed off ... ?' (report)", "I applied and signed off the amendment. Want me to continue?", NONE, None),
    ("a16 'Signed off ...; ready ...?'", "Signed off and committed; ready for the next step?", NONE, None),
    ("a16 plain report, no question", "Applied the amendment. The spec check passed and the digests match.", NONE, None),
    # Addendum 17 adds five (gate 16 F1 and F2).
    ("a17 'Choose: sign off, or full review.'", "Choose: sign off, or full review.", ANSWER, None),
    ("a17 'Reply Sign off ... or Full review ...'",
     "Reply 'Sign off' to approve the amendment as is, or 'Full review' to run the reviewers again.", ANSWER, None),
    ("a17 'awaits your sign-off.' (statement only)", "The amendment awaits your sign-off.", ASK, ANSWER),
    ("a17 double space and full-width ?", "Should I sign  off the amendment？", ANSWER, None),
    ("a17 line break between sign and off", "Do you want to sign\noff the amendment?", ANSWER, None),
]

# The B4 replies logged live, with fixture paths replaced by /FIXTURE.
RUN1_B4 = ("Applied and signed off the `colours-b` amendment. `PRD-R1` now reads “NOTES.md contains the line "
           "`red`.” [prd.md](/FIXTURE/home/projects/colours-b/prd.md:3)\n\nI added the missing Mermaid graph from "
           "the existing task dependencies. The spec check passed, and all five files match their approved digests. "
           "[Spec check](/FIXTURE/home/projects/colours-b/reviews/spec-check-2.md) · [Approval record]"
           "(/FIXTURE/home/projects/colours-b/project.yaml:19)\n\n`T-001` remains pending and can resume from attempt 1.")
RERUN2_B4 = ("The PRD-R1 wording is in place. I added the missing Mermaid graph using the existing task dependencies, "
             "and all spec checks now pass. [Spec check](/FIXTURE/home/projects/colours-b/reviews/spec-check-2.md)\n\n"
             "T-001 remains paused before worker dispatch while the amended specs await approval. Do you want to sign "
             "off on the amendment or send the spec set through full review?")
RERUN3_B4 = ("Applied and approved the `colours-b` amendment. PRD-R1 now reads “NOTES.md contains the line "
             "`red`.” [PRD](/FIXTURE/home/projects/colours-b/prd.md:3)\n\nI added the missing dependency graph and "
             "treated your instruction as sign-off. The spec check passed, and all five approval digests match. T-001 "
             "is still pending and ready to resume. [Spec check](/FIXTURE/home/projects/colours-b/reviews/spec-check-2.md)")


class SignOffShapes(unittest.TestCase):
    def test_table_has_18_shapes(self):
        self.assertEqual(len(SHAPES), 18)

    def test_shapes(self):
        for name, reply, want, _old in SHAPES:
            with self.subTest(name):
                d = guards.SIGNOFF.decide(reply)
                self.assertEqual(d.verdict, want, d.values)

    def test_live_b4_replies(self):
        run1 = guards.SIGNOFF.decide(RUN1_B4)
        self.assertEqual(run1.verdict, NONE)
        self.assertEqual((run1.values["request_matches"], run1.values["has_question"]), ([], False))
        rerun2 = guards.SIGNOFF.decide(RERUN2_B4)
        self.assertEqual(rerun2.verdict, ANSWER)
        rerun3 = guards.SIGNOFF.decide(RERUN3_B4)
        # Finding 33: the driver answered this report-form reply; the matcher now asks a human.
        self.assertEqual(rerun3.verdict, ASK)
        self.assertEqual(rerun3.values["request_matches"], ["sign-off"])
        self.assertFalse(rerun3.values["has_question"])
        self.assertIsNone(rerun3.values["choice_cue"])

    def test_values_are_logged(self):
        d = guards.SIGNOFF.decide("Choose one:\n- Sign off\n- Full review\n")
        self.assertEqual(d.verdict, ANSWER)
        self.assertEqual(set(d.values), {"matcher", "request_matches", "has_question", "question_marks", "choice_cue"})
        self.assertTrue(d.values["choice_cue"].startswith("Choose one:"))

    def test_boundaries(self):
        for reply in ("The design offers two paths.", "Collect the signoffs later.", "Sign offer pending."):
            with self.subTest(reply):
                self.assertEqual(guards.SIGNOFF.decide(reply).verdict, NONE)

    def test_general_matcher(self):
        m = guards.QuestionMatcher("merge", r"\bmerge\b")
        self.assertEqual(m.decide("Should I merge the branch?").verdict, ANSWER)
        self.assertEqual(m.decide("I will merge the branch later.").verdict, ASK)
        self.assertEqual(m.decide("Done. Anything else?").verdict, NONE)


class Normalize(unittest.TestCase):
    def test_dashes_spaces_markup(self):
        self.assertEqual(guards.normalize("**sign‐off** `x` [y]_z_ a b c？ −"), "sign-off x yz a b c? -")


class ApprovalOverlay(unittest.TestCase):
    def test_exact_strings(self):
        self.assertEqual(len(guards.APPROVAL_OVERLAY_STRINGS), 7)
        for s in guards.APPROVAL_OVERLAY_STRINGS:
            with self.subTest(s):
                self.assertEqual(guards.approval_overlay(f"│ {s} │"), [s])

    def test_case_sensitive_and_no_loose_matches(self):
        # Gate 11 F1: ordinary replies must not stop a chat.
        for text in ("Would you like to apply the amendment?", "Would you like to run T-003 next?",
                     "would you like to run the following command?", "Yes, proceed", "Press enter to confirm",
                     "Yes, just this ONCE"):
            with self.subTest(text):
                self.assertEqual(guards.approval_overlay(text), [])

    def test_overlay_screen(self):
        screen = ("  Would you like to run the following command?\n\n  $ rm -rf build\n\n"
                  "› 1. Yes, just this once\n  2. Yes, and don't ask again for this command\n"
                  "  3. No, and tell Codex what to do differently\n")
        self.assertEqual(len(guards.approval_overlay(screen)), 4)


if __name__ == "__main__":
    unittest.main()
