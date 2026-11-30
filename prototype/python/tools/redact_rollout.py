#!/usr/bin/env python3
"""Reduce real Codex rollouts to redacted structural fixtures.

The output keeps what the reader's predicates need and nothing else:

- record types, payload types, roles, timestamps, ordinals, turn IDs, thread
  IDs and parent links (``session_meta.source.subagent.thread_spawn``);
- tool-call names and the *keys* of their arguments. Numbers and booleans are
  kept (finding 32 needs ``wait_agent.timeout_ms``); strings are replaced,
  except a short allowlist of enumerations such as ``model`` and
  ``reasoning_effort``;
- the marker lines the isolation predicates read: ``### Available skills``
  and any line naming the installed Planar plugin's skill root
  (``plugins/cache/planar/``), with the home directory replaced by ``/HOME``.
  Other plugins' roots are dropped with the rest of the text.

Everything else is replaced by a placeholder of the same kind
(``[redacted text, N chars]``) or dropped:

- message, reply, reasoning and tool input/output text;
- ``base_instructions`` (only the skill-list heading is kept, because finding
  19 needs a session_meta that carries it);
- account fields (``creator_*``, ``account_scoped``), ``token_count`` and
  ``token_usage_record`` records, and every key not listed below.

Paths: the home directory becomes ``/HOME`` and the fixture directory given
with ``--fixture-dir`` becomes ``/FIXTURE``. Any other ``/Users/<name>`` or
``/home/<name>`` prefix also becomes ``/HOME``.

Usage::

    python3 -I redact_rollout.py --out DIR [--fixture-dir PATH] ROLLOUT...

Each input is written to ``DIR/YYYY/MM/DD/<same file name>.jsonl``, so a
fixture directory can stand in for ``~/.codex/sessions``. The day folders are
taken from the input path. Inputs ending in ``.zst`` are not accepted; expand
them first.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import sys
from pathlib import Path

MARKERS = ("### Available skills", "plugins/cache/planar/")
ARG_STRING_ALLOW = {"model", "reasoning_effort", "fork_turns", "agent_type", "task_name", "target"}
DROP_RECORD_TYPES = {"token_usage_record"}
DROP_EVENT_TYPES = {"token_count"}


class Redactor:
    def __init__(self, home: str, fixture_dir: str | None):
        self.home = home.rstrip("/")
        self.fixture_dir = fixture_dir.rstrip("/") if fixture_dir else None

    # ---- strings ----
    def path(self, s: str) -> str:
        if self.fixture_dir:
            s = s.replace(self.fixture_dir, "/FIXTURE")
            # macOS resolves /tmp to /private/tmp; catch both spellings.
            if self.fixture_dir.startswith("/private/"):
                s = s.replace(self.fixture_dir[len("/private"):], "/FIXTURE")
        s = s.replace(self.home, "/HOME")
        return re.sub(r"/(?:Users|home)/[^/\s\"']+", "/HOME", s)

    @staticmethod
    def placeholder(s: str, what: str = "text") -> str:
        return f"[redacted {what}, {len(s)} chars]"

    def marker_text(self, s: str, what: str = "text") -> str:
        keep = [self.path(line.strip()) for line in s.splitlines() if any(m in line for m in MARKERS)]
        out = self.placeholder(s, what)
        return out + ("\n" + "\n".join(keep) if keep else "")

    def arguments(self, raw):
        try:
            args = json.loads(raw) if isinstance(raw, str) else raw
        except json.JSONDecodeError:
            return self.placeholder(raw, "arguments")
        if not isinstance(args, dict):
            return self.placeholder(json.dumps(args), "arguments")
        out = {}
        for k, v in args.items():
            if isinstance(v, bool) or isinstance(v, (int, float)) or v is None:
                out[k] = v
            elif isinstance(v, str) and k in ARG_STRING_ALLOW and len(v) <= 80:
                out[k] = self.path(v)
            elif isinstance(v, str):
                out[k] = self.placeholder(v)
            else:
                out[k] = self.placeholder(json.dumps(v), "value")
        return json.dumps(out, sort_keys=True)

    # ---- records ----
    def record(self, d: dict) -> dict | None:
        t = d.get("type")
        if t in DROP_RECORD_TYPES:
            return None
        p = d.get("payload") if isinstance(d.get("payload"), dict) else {}
        if t == "event_msg" and p.get("type") in DROP_EVENT_TYPES:
            return None
        out = {k: d[k] for k in ("timestamp", "ordinal", "type") if k in d}
        fn = getattr(self, "p_" + str(t), None)
        out["payload"] = fn(p) if fn else ({"type": p["type"]} if "type" in p else {})
        return out

    def p_session_meta(self, p):
        out = {k: p[k] for k in ("id", "session_id", "timestamp", "originator", "cli_version", "thread_source") if k in p}
        if "cwd" in p:
            out["cwd"] = self.path(p["cwd"])
        src = p.get("source")
        if isinstance(src, dict):
            ts = (src.get("subagent") or {}).get("thread_spawn") or {}
            out["source"] = {"subagent": {"thread_spawn": {k: ts[k] for k in ("parent_thread_id", "depth", "agent_path") if k in ts}}}
        else:
            out["source"] = src
        bi = (p.get("base_instructions") or {}).get("text")
        if isinstance(bi, str):
            # Keep only the heading: it is what made gate 14 F1's wait return early.
            out["base_instructions"] = {"text": self.placeholder(bi, "base_instructions")
                                        + ("\n### Available skills" if "### Available skills" in bi else "")}
        return out

    def p_event_msg(self, p):
        typ = p.get("type")
        out = {"type": typ}
        for k in ("turn_id", "root_turn_id", "started_at", "completed_at", "duration_ms", "reason", "thread_id",
                  "started_at_ms", "completed_at_ms"):
            if k in p:
                out[k] = p[k]
        if "turn_attribution" in p and isinstance(p["turn_attribution"], dict):
            out["turn_attribution"] = {k: p["turn_attribution"].get(k) for k in
                                       ("turn_id", "turn_trigger", "parent_turn_id", "initiating_agent_path", "root_turn_id")}
        if isinstance(p.get("last_agent_message"), str):
            out["last_agent_message"] = self.placeholder(p["last_agent_message"], "reply")
        elif "last_agent_message" in p:
            out["last_agent_message"] = None
        item = p.get("item")
        if isinstance(item, dict):
            it = {"type": item.get("type")}
            if item.get("type") == "SubAgentActivity":
                for k in ("kind", "agent_thread_id", "agent_path"):
                    if k in item:
                        it[k] = item[k]
            out["item"] = it
        return out

    def p_response_item(self, p):
        typ = p.get("type")
        out = {"type": typ}
        for k in ("role", "name", "namespace", "call_id", "status"):
            if k in p:
                out[k] = p[k]
        meta = p.get("internal_chat_message_metadata_passthrough")
        if isinstance(meta, dict) and "turn_id" in meta:
            out["internal_chat_message_metadata_passthrough"] = {"turn_id": meta["turn_id"]}
        if "arguments" in p:
            out["arguments"] = self.arguments(p["arguments"])
        if isinstance(p.get("input"), str):
            out["input"] = self.placeholder(p["input"], "input")
        if isinstance(p.get("output"), str):
            out["output"] = self.placeholder(p["output"], "output")
        if isinstance(p.get("content"), list):
            dev = p.get("role") == "developer"
            out["content"] = [{"type": c.get("type"),
                               "text": (self.marker_text(c["text"]) if dev else self.placeholder(c["text"]))}
                              for c in p["content"] if isinstance(c, dict) and isinstance(c.get("text"), str)]
        return out

    def p_world_state(self, p):
        body = ((p.get("state") or {}).get("host_skills") or {}).get("body")
        out = {"full": p.get("full")}
        if isinstance(body, str):
            out["state"] = {"host_skills": {"body": self.marker_text(body, "host_skills")}}
        return out

    def p_turn_context(self, p):
        out = {k: p[k] for k in ("turn_id", "root_turn_id", "approval_policy", "multi_agent_version") if k in p}
        if "cwd" in p:
            out["cwd"] = self.path(p["cwd"])
        return out

    def p_inter_agent_communication_metadata(self, p):
        return {k: p[k] for k in ("trigger_turn",) if k in p}


def redact_file(src: Path, out_root: Path, r: Redactor) -> Path:
    parts = src.parts
    day = parts[-4:-1] if len(parts) >= 4 else ("0000", "00", "00")
    dest = out_root.joinpath(*day, src.name)
    dest.parent.mkdir(parents=True, exist_ok=True)
    with open(src) as f, open(dest, "w") as g:
        for line in f:
            try:
                d = json.loads(line)
            except json.JSONDecodeError:
                continue  # a half-written last line in the source
            rec = r.record(d)
            if rec is not None:
                g.write(json.dumps(rec, ensure_ascii=False) + "\n")
    return dest


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--out", required=True, type=Path)
    ap.add_argument("--fixture-dir")
    ap.add_argument("rollouts", nargs="+", type=Path)
    a = ap.parse_args(argv)
    r = Redactor(os.path.expanduser("~"), a.fixture_dir)
    for src in a.rollouts:
        if src.suffix == ".zst":
            sys.exit(f"{src}: expand .zst inputs first")
        print(redact_file(src, a.out, r))


if __name__ == "__main__":
    main()
