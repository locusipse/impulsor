# ADR 0001 — herdr is the terminal backend, behind an interface

**Status** · Superseded by [ADR 0007](0007-impulsor-owns-its-terminal-layer.md) on 2026-12-07.
Accepted by the owner on 2026-12-07, recording a decision
made on or before 2026-11-29 (the date the handoff was written) in
[docs/handoff.md](https://github.com/locusipse/product-workbench/blob/main/records/impulsor/2026-11-30-handoff.md#3-decisions-made-and-why), as decision D1.

## Context

impulsor drives the real interactive apps of coding agents (the Codex TUI
and Claude Code). Something has to hold each chat in a terminal pane, type
into it, read its screen and report what the agent is doing, and a person
must be able to watch a run live. The T-071 prototype driver
(`herdr_driver.py`) already worked on herdr's socket API.

The options considered came from prior-art research in November 2026
(formerly `docs/prior-art.md`). Entries marked *verified* were checked
against the project's own repository or documentation. Others came from
search results and needed a closer look.

### Terminal drivers

| Driver | Waits on | Agent awareness | Evidence | Notes |
|---|---|---|---|---|
| tmux | nothing built in (capture-pane, control mode, silence monitoring) | none | `pipe-pane` byte stream, captures | very stable; every reliability property is ours to build |
| herdr *verified (0.7.5 docs)* | `agent.wait` (pinned to the pane occupant), `events.subscribe` (`agent_status_changed`, `output_matched`) | status `idle/working/blocked/done/unknown` from integrations (`pane.report_agent`) or screen rules; `agent.explain` | pane reads (`visible`, `recent`, `recent-unwrapped`, `detection`) | versioned protocol (`herdr api schema`); 0.7.5 → 0.9.x within a few months |
| [coder/agent-tty](https://github.com/coder/agent-tty) *verified (README)* | text match, screen stability | none | append-only session log you can replay; snapshots, PNG, WebM, asciinema `.cast`; `mark` | Apache-2.0, v0.5.0, Node 24+; built for an agent operating a terminal |
| [microsoft/tui-test](https://github.com/microsoft/tui-test) | text and regex assertions, auto-waits for renders | none | snapshots, recordings | general TUI testing; mid-rewrite (beta) |
| tmux agent skills (agent-tmux, pi-tmux-harness, amux and others) | ready/busy regexes, screen | partial | screen scrapes | per-agent heuristics |

### Vendor surfaces

Driving the agent through a vendor's programmatic surface instead of a
terminal:

| Surface | Drives | Approval signal | Surface under test |
|---|---|---|---|
| Codex app-server ([docs](https://developers.openai.com/codex/app-server)) | JSON-RPC: `thread/start`, `turn/start`, lifecycle notifications | approval arrives as a server-to-client request | app-server client (the same kind as VS Code); the TUI attached to the daemon appears to be one too (`source: vscode`), *inferred* |
| Claude Agent SDK, streaming input ([docs](https://code.claude.com/docs/en/agent-sdk/streaming-vs-single-mode)) | a multi-turn session from code; interrupt; change permission mode | `canUseTool` fires wherever a prompt would show (not for auto-approved tools; use the `PreToolUse` hook for those) | SDK/headless, not the TUI |
| Claude Code IDE protocol | not usable: the IDE is the server and exposes editor tools to Claude | — | — |
| ACP adapters (Zed `claude-code-acp`) | the SDK wrapped in ACP | as SDK | as SDK. Note: `claude-code-cli-acp` drives the real CLI through a PTY and reads transcript JSONL, the same pattern as ours |

### Other references

- OpenAI's `test-tui` skill in the Codex repository: guidance for
  smoke-testing the Codex TUI (run it with `RUST_LOG=trace`, set `log_dir`,
  send text and Enter as separate writes).
- [paultyng/testagent](https://github.com/paultyng/testagent): a fake
  coding-agent CLI for testing orchestration tooling (Claude-shaped hooks,
  MCP traffic, stream-json). A candidate for deterministic tests of
  impulsor itself.

## Decision

**herdr is the terminal driver.** tmux and agent-tty may come later behind
the same interface (handoff D1). The reasons recorded with the decision:
persistent panes, agent status (`idle/working/blocked/done/unknown`), waits
pinned to a pane, `pane.report_agent` for host-reported state, and runs can
be watched live. The prototype already worked on it.

## Consequences

- The backend is a small interface, `impulsor::backend::terminal`, with a
  scripted fake for tests and an `owned` guard
  ([architecture 3.3](../architecture.md#33-terminal-backend-herdr)).
  Another backend can replace herdr without changing scenarios.
- herdr's protocol changed from 0.7.x to 0.9.x within months, so the
  backend pins and checks a minimum version and protocol, and refuses
  another (architecture 3.3, and the herdr churn risk in
  [architecture 4](../architecture.md#4-risks)).
- herdr's status for a Codex TUI attached to the shared daemon is derived
  from the screen, so it counts as screen evidence; timing comes from the
  host instead ([ADR 0003](0003-engine-history-is-the-evidence.md),
  [spec R3](../spec.md#correctness-of-observation)).
- herdr is the terminal backend only; impulsor is not a herdr plugin
  ([ADR 0005](0005-one-binary-released-as-archives.md)).

## References

- [docs/handoff.md](https://github.com/locusipse/product-workbench/blob/main/records/impulsor/2026-11-30-handoff.md#3-decisions-made-and-why), decision D1.
- [docs/architecture.md 3.3](../architecture.md#33-terminal-backend-herdr).
- [src/backend/backend.cppm](../../src/backend/backend.cppm),
  [src/backend/herdr/herdr.cppm](../../src/backend/herdr/herdr.cppm).
