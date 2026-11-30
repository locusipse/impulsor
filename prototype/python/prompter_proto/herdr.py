"""A thin wrapper over the ``herdr`` CLI, and ``/status`` screen parsing.

Every method runs one ``herdr`` subcommand and returns its parsed JSON
(``{"raw": stdout}`` when the output is not JSON). The subcommands and
argument shapes are the ones the T-071 driver used against herdr 0.8.2;
``tab close`` is from ``herdr tab close --help`` and was not used live.

The runner is injectable, so tests use a fake and never start herdr.

Findings folded in:

- 1: chats are launched with :meth:`Herdr.pane_run` (the exact command line),
  never ``herdr agent start``, which may add arguments; the argv is read back
  with :meth:`Herdr.process_info`.
- 2: :func:`parse_status_screen` reads from the last ``OpenAI Codex``
  banner of a long ``recent`` read; callers wait about 3 s first.
- 3: herdr's agent status is advisory. It lagged the rollout once
  (``working`` after ``task_complete``) and reports ``done``, not ``idle``,
  after a turn.
"""
from __future__ import annotations

import json
import re
import subprocess
from dataclasses import dataclass, field

IDLE_STATUSES = ("idle", "done")


class HerdrError(RuntimeError):
    """A herdr command failed (a ``driver_error``)."""


def _default_runner(argv):
    return subprocess.run(argv, capture_output=True, text=True)


class Herdr:
    def __init__(self, runner=_default_runner, binary: str = "herdr"):
        self.runner = runner
        self.binary = binary

    def _run(self, *args, check: bool = True):
        p = self.runner([self.binary, *args])
        if check and p.returncode != 0:
            raise HerdrError(f"herdr {' '.join(args[:2])} failed ({p.returncode}): {p.stdout} {p.stderr}".strip())
        try:
            return json.loads(p.stdout)
        except (json.JSONDecodeError, TypeError):
            return {"raw": p.stdout}

    # tabs and panes
    def tab_create(self, workspace: str, cwd: str, label: str, focus: bool = False) -> dict:
        args = ["tab", "create", "--workspace", workspace, "--cwd", cwd, "--label", label]
        return self._run(*args, *([] if focus else ["--no-focus"]))

    def tab_close(self, tab_id: str) -> dict:
        return self._run("tab", "close", tab_id)

    def pane_run(self, pane: str, command: str) -> dict:
        return self._run("pane", "run", pane, command)

    def pane_read(self, pane: str, source: str = "recent", lines: int | None = None) -> str:
        args = ["pane", "read", pane, "--source", source] + (["--lines", str(lines)] if lines else [])
        r = self._run(*args, check=False)
        return r.get("raw", json.dumps(r))

    def send_text(self, pane: str, text: str) -> dict:
        return self._run("pane", "send-text", pane, text)

    def send_keys(self, pane: str, *keys: str) -> dict:
        return self._run("pane", "send-keys", pane, *keys)

    def process_info(self, pane: str) -> dict:
        return self._run("pane", "process-info", "--pane", pane)["result"]["process_info"]

    # agents
    def agent_prompt(self, pane: str, text: str) -> dict:
        return self._run("agent", "prompt", pane, text)

    def agent_list(self) -> list[dict]:
        return self._run("agent", "list")["result"]["agents"]

    def agent_status(self, pane: str) -> tuple[str | None, str | None]:
        """(agent name, agent status) for the pane, or (None, None) if herdr lists no agent there."""
        for a in self.agent_list():
            if a.get("pane_id") == pane:
                return a.get("agent"), a.get("agent_status")
        return None, None

    def version(self) -> str:
        p = self.runner([self.binary, "--version"])
        return (p.stdout or "").strip()[:80]


# ---------- /status ----------

STATUS_KEYS = ("Server", "Model", "Directory", "Permissions", "Session", "Approval", "Sandbox")
_STATUS_LINE = re.compile(r"^[\s\u2502|]*(" + "|".join(STATUS_KEYS) + r"):\s*(.*?)[\s\u2502|]*$")


@dataclass
class StatusScreen:
    """The non-account lines of Codex's ``/status`` box.

    Only lines whose key is in :data:`STATUS_KEYS` are kept, so account,
    email and usage-limit lines never reach the evidence (validation report
    §7.15). ``found`` is false when no banner was on the screen.
    """
    found: bool
    lines: list[str] = field(default_factory=list)
    fields: dict[str, str] = field(default_factory=dict)

    @property
    def session_id(self) -> str | None:
        m = re.search(r"[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}", self.fields.get("Session", ""))
        return m.group(0) if m else None


def parse_status_screen(raw: str, banner: str = "OpenAI Codex") -> StatusScreen:
    i = (raw or "").rfind(banner)
    if i < 0:
        return StatusScreen(False)
    lines, fields = [], {}
    for line in raw[i:].splitlines():
        m = _STATUS_LINE.match(line)
        if m:
            lines.append(line.rstrip(" \u2502|"))
            fields.setdefault(m.group(1), m.group(2).strip())
    return StatusScreen(True, lines, fields)
