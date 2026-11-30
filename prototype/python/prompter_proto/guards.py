"""Guards on screen and reply text: approval overlays and expected questions.

Both are text matchers, the weakest evidence the library has (finding 23).
Prefer a host signal where one exists. Codex 0.172.0 records model-initiated
questions (``request_user_input*`` calls; validation report R3) but no
pending approval, and herdr's ``blocked`` status for a daemon-attached Codex
TUI is itself derived from the screen.

Findings folded in:

- 4: :data:`APPROVAL_OVERLAY_STRINGS` are the exact overlay texts from the
  Codex 0.172.0 binary, matched case-sensitively and literally. A loose regex
  matched ordinary replies (gate 11 F1). Untested live: no approval overlay
  appeared in any run.
- 18, 21, 23: :func:`normalize` folds Unicode dashes and spaces and strips
  markdown before matching; every decision returns its deciding values so
  the log can show why it was taken.
- 33: :class:`QuestionMatcher` needs two signals before it answers: the
  request form, and either a question mark or an imperative choice. With the
  request form alone it returns ``ask_human``. In rerun 3 the old one-signal
  rule answered a reply that only *reported* a sign-off.
"""
from __future__ import annotations

import re
from dataclasses import dataclass, field

# Exact overlay texts from the codex 0.172.0 binary (brief addendum 11).
APPROVAL_OVERLAY_STRINGS = (
    "Would you like to run the following command?",
    "Would you like to make the following edits?",
    "Would you like to grant these permissions?",
    "Would you like to send input to",
    "Yes, just this once",
    "Yes, and don't ask again for",
    "No, and tell Codex what to do differently",
)
_APPROVAL_RE = re.compile("|".join(re.escape(t) for t in APPROVAL_OVERLAY_STRINGS))


def approval_overlay(screen: str) -> list[str]:
    """The overlay strings visible on ``screen`` (empty when none).

    Gate 12 F2: a pane narrow enough to wrap an overlay line defeats this
    match; the longest string is 45 characters.
    """
    return _APPROVAL_RE.findall(screen or "")


_DASHES = re.compile(r"[‐-―−]")
_SPACES = {" ": " ", " ": " ", " ": " ", " ": " "}
_MARKUP = re.compile(r"[*_`\[\]]")


def normalize(text: str) -> str:
    """Fold U+2010..U+2015 and U+2212 to ``-``, non-breaking and thin spaces to a
    space, U+FF1F to ``?``, and strip ``*``, ``_``, backticks and square brackets
    (brief addenda 16 and 17)."""
    s = _DASHES.sub("-", text or "")
    for k, v in _SPACES.items():
        s = s.replace(k, v)
    s = s.replace("？", "?")
    return _MARKUP.sub("", s)


# A sign-off *request*: "sign off", "sign-off", "signing off", never "signed off".
SIGNOFF_REQUEST = r"\bsign(?:ing)?[\s-]*off\b"

# An imperative choice: a sentence that starts with a verb of choosing and offers
# alternatives ("Choose: X, or Y.", "Reply 'X' ... or 'Y' ..."), or a cue line
# followed by a list of at least two options.
_CHOICE_VERBS = r"(?:choose|pick|select|reply(?:\s+with)?|respond(?:\s+with)?|answer(?:\s+with)?|say|type|decide)"
_CHOICE_SENTENCE = re.compile(r"(?im)(?:^|(?<=[.!?:]\s))\s*(?:please\s+)?" + _CHOICE_VERBS + r"\b[^\n]*?\bor\b")
_CHOICE_CUE_LIST = re.compile(r"(?im)^\s*(?:please\s+)?" + _CHOICE_VERBS + r"\b[^\n]*:\s*\n(?:\s*(?:[-+•]|\d+[.)])\s+\S.*\n?){2,}")


@dataclass
class Decision:
    """A text decision and the values that decided it.

    ``verdict`` is ``answer`` (both signals), ``ask_human`` (the request form
    but no question or choice) or ``not_asked`` (no request form).
    """
    verdict: str
    values: dict = field(default_factory=dict)

    @property
    def answer(self) -> bool:
        return self.verdict == "answer"


class QuestionMatcher:
    """Decide whether a reply asks the expected question.

    ``request`` is a regex for the request form, matched case-insensitively
    on the normalized text. The second signal is a ``?`` anywhere or an
    imperative choice (see ``_CHOICE_*``). The known false-positive class
    (gate 16 Q2) remains: a reply that mentions the request form in passing
    and asks some other question still gets ``answer``. A reply that offers
    the choice in words this matcher does not know gets ``ask_human`` at
    best, or ``not_asked`` if it never uses the request form (gate 16 F2).
    """

    def __init__(self, name: str, request: str):
        self.name = name
        self.request = re.compile(request, re.I)

    def decide(self, reply: str) -> Decision:
        norm = normalize(reply)
        hits = [m.group(0) for m in self.request.finditer(norm)]
        has_q = "?" in norm
        choice = _CHOICE_SENTENCE.search(norm) or _CHOICE_CUE_LIST.search(norm)
        values = {"matcher": self.name, "request_matches": hits, "has_question": has_q,
                  "question_marks": norm.count("?"),
                  "choice_cue": choice.group(0).strip()[:80] if choice else None}
        if not hits:
            return Decision("not_asked", values)
        if has_q or choice:
            return Decision("answer", values)
        return Decision("ask_human", values)


SIGNOFF = QuestionMatcher("sign-off", SIGNOFF_REQUEST)
