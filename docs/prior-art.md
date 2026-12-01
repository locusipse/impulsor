# Prior art

Status: snapshot from November 2026 research. Entries marked *verified*
were checked against the project's own repository or documentation. Others
come from search results and need a closer look.

## Summary

Many tools already drive agent terminals: tmux harnesses, agent-tty and
herdr itself. None of them combines scenario tests with timing windows tied
to host events, approval safety with defined stops, and an evidence log a
grader can check. In the herdr ecosystem, the awesome-herdr catalogue lists
hundreds of orchestrators, queues and dashboards, but has no category for
testing or evals.

## Closest neighbours in herdr

| Project | What it is | Gap for our use |
|---|---|---|
| [aorumbayev/herdr-workflows](https://github.com/aorumbayev/herdr-workflows) (Go, MIT) *verified* | YAML workflows for herdr: `run`, `agent`, `herdr` and `workflow` steps; waits on herdr agent status; JSON run records; retries, timeouts and `expect:` verdict tokens | Sequential; no event-relative windows or repeat-while; when an agent is `blocked` it notifies and keeps waiting; no host log readers |
| [theaileverage/marionette](https://github.com/theaileverage/marionette) *verified (README)* | An evidence-backed workflow runtime on herdr; recorded results and acceptance are separate states, durable in SQLite | Workflow runtime, not tests; worth studying for evidence design |
| [lebryk/herdr-events](https://github.com/lebryk/herdr-events) *verified (README)* | Delivers events through each harness's native channel; each target is bound to one exact session ID, so a reused pane can't receive the previous agent's events | Delivery, not testing; its binding pattern is relevant to R2 |
| [ravikanchikare/herdr-agent-factory](https://github.com/ravikanchikare/herdr-agent-factory) *verified (README)* | Builds and evaluates agents through herdr; agents judge other agents | No scripted scenarios |
| Prompt timers and auto-resume (herdr-nudge, herdr-autocontinue and others) | Send "continue" on a timer or when an agent goes idle | Single rules, no test around them |

## Terminal drivers

| Driver | Waits on | Agent awareness | Evidence | Notes |
|---|---|---|---|---|
| tmux | nothing built in (capture-pane, control mode, silence monitoring) | none | `pipe-pane` byte stream, captures | very stable; every reliability property is ours to build |
| herdr *verified (0.7.5 docs)* | `agent.wait` (pinned to the pane occupant), `events.subscribe` (`agent_status_changed`, `output_matched`) | status `idle/working/blocked/done/unknown` from integrations (`pane.report_agent`) or screen rules; `agent.explain` | pane reads (`visible`, `recent`, `recent-unwrapped`, `detection`) | versioned protocol (`herdr api schema`); 0.7.5 → 0.9.x within a few months |
| [coder/agent-tty](https://github.com/coder/agent-tty) *verified (README)* | text match, screen stability | none | append-only session log you can replay; snapshots, PNG, WebM, asciinema `.cast`; `mark` | Apache-2.0, v0.5.0, Node 24+; built for an agent operating a terminal |
| [microsoft/tui-test](https://github.com/microsoft/tui-test) | text and regex assertions, auto-waits for renders | none | snapshots, recordings | general TUI testing; mid-rewrite (beta) |
| tmux agent skills (agent-tmux, pi-tmux-harness, amux and others) | ready/busy regexes, screen | partial | screen scrapes | per-agent heuristics |

## Vendor surfaces

| Surface | Drives | Approval signal | Surface under test |
|---|---|---|---|
| Codex app-server ([docs](https://developers.openai.com/codex/app-server)) | JSON-RPC: `thread/start`, `turn/start`, lifecycle notifications | approval arrives as a server-to-client request | app-server client (the same kind as VS Code); the TUI attached to the daemon appears to be one too (`source: vscode`), *inferred* |
| Claude Agent SDK, streaming input ([docs](https://code.claude.com/docs/en/agent-sdk/streaming-vs-single-mode)) | a multi-turn session from code; interrupt; change permission mode | `canUseTool` fires wherever a prompt would show (not for auto-approved tools; use the `PreToolUse` hook for those) | SDK/headless, not the TUI |
| Claude Code IDE protocol | not usable: the IDE is the server and exposes editor tools to Claude | — | — |
| ACP adapters (Zed `claude-code-acp`) | the SDK wrapped in ACP | as SDK | as SDK. Note: `claude-code-cli-acp` drives the real CLI through a PTY and reads transcript JSONL, the same pattern as ours |

## Other

- OpenAI's `test-tui` skill in the Codex repository: guidance for
  smoke-testing the Codex TUI (run it with `RUST_LOG=trace`, set `log_dir`,
  send text and Enter as separate writes).
- [paultyng/testagent](https://github.com/paultyng/testagent): a fake
  coding-agent CLI for testing orchestration tooling (Claude-shaped hooks,
  MCP traffic, stream-json). A candidate for deterministic tests of
  planar-impulsor itself.
