# Design

Status: draft v1. herdr-prompter is built on
[centurion-engine](https://github.com/rdrsss/centurion-engine): scenarios are
sandboxed Lua workflows, every interaction with an agent is a recorded
activity, and the engine's event history is the evidence. The engine is being
extracted from Centurion; its plan, including the gaps this design depends on
(G1 to G7), is in `centurion-engine/docs/extraction-plan.md`.

Sources: the T-071 prototype driver (`herdr_driver.py`), the design
discussion, and a survey of Centurion at `b98cb4aa`. The requirements still
have to be checked against the three gate reviews and the finished runs (see
[requirements](requirements.md)).

## 1. Goals and non-goals

Goals:

- Drive the **real interactive surfaces** of coding agents (the Codex TUI and
  Claude Code) through herdr.
- Take **timing from host events**: turn ends, subagent state and approvals
  come from the host's own logs and hooks. The screen is a fallback.
- **Safety first.** Never answer an approval. Stop with a named outcome and
  leave chats running for a human.
- **Replayable, gradeable runs.** A run's history is enough to grade it and to
  replay it.
- **Several runs in parallel** without interference.
- Usable from scripts and CI, and as a herdr plugin.

Non-goals:

- General prompt automation or agent workflows (herdr-workflows, prompt
  queues and orchestrators cover that).
- Judging output quality inside the runner. Graders judge from the evidence.
- Replacing headless evals where the surface does not matter.

## 2. How it fits on the engine

| Concept | In herdr-prompter | In centurion-engine |
|---|---|---|
| Scenario | a Lua script using the prompter library | a workflow bundle (frozen source) |
| One scenario execution | a run (one per chat group, e.g. T-071's A, B, CD) | a workflow run |
| Launch a chat, send a prompt, wait for a turn | prompter activities | activities registered through `extension::registry` |
| Timing windows | absolute deadlines computed in Lua from recorded timestamps | plain activity inputs (no engine timers needed, G4) |
| Stop with an outcome | `stop(outcome, reason)` in the library | a run failure with a structured payload (G7) |
| Evidence | the run's history, plus prompter observations | `workflow_events`, activity rows and results, `activity_effect_records` |
| Replay, recovery, pause, cancel | provided | provided |
| CLI | `prompter` = the engine CLI plus prompter commands | `centurion_engine::cli` |

```
 scenario.lua ─(bundle build: library + scenario)─► bundle ─► centurion-engine run
                                                                 │
                       workflow.activity("A1", "prompter.send", {...})
                                                                 ▼
                                      prompter activity handlers (C++)
                                        │                     │
                               herdr backend           host readers
                          (tabs, prompts, screen)   (Codex rollouts; Claude hooks + transcripts)
                                        │                     │
                                   agent panes ─────► host session files
```

## 3. Components

### 3.1 Scenarios (Lua)

A scenario is a Lua script that uses the prompter library ([API](scenario-api.md)).
At build time the library and the scenario are concatenated into one bundle
entry (gap G2, option a), so the frozen source contains everything that runs.

The engine's replay rules apply as they are:
- every evaluation replays from frozen source, and diverging from the
  history fails the run as `nondeterministic`;
- the sandbox has no clock, I/O or randomness; time comes only from
  recorded activity results;
- a run has **one outstanding activity at a time** (G3), so the steps in one
  run are sequential. Chat groups that must proceed concurrently are separate
  runs.

Scenarios need the safe standard-library subset and JSON from engine gap
**G1** (a new engine version). They target that version.

### 3.2 Activities

Registered through the engine's extension registry. Each one has a
namespaced identity, a contract version, an effect class and a schema.
Command keys are the scenario's step IDs.

| Activity | Input | Does | Result | Effect class |
|---|---|---|---|---|
| `prompter.launch` | chat label, fixture, launch command, prechecks, host requirements | opens a herdr tab in the run's workspace, runs the launch command, waits for ready, runs the prechecks, binds the chat to its host thread, checks host identity | pane, pid, thread, host identity, precheck record | not idempotent |
| `prompter.send` | chat, text, `not_before`, `deadline` | waits until `not_before`, then for the chat to be idle (watching for `blocked`), sends if still before `deadline`, then confirms a **new turn** appeared in the host log | `sent_at`, opened turn index, or `missed_window` / `blocked` | not idempotent |
| `prompter.await_turn` | chat, turn index, orchestrator scope, timeout | waits for **that** turn to end (R1), watching for `blocked`, then classifies it | `ended_at`, `end_type`, `kind`, tool calls, subagents, reply (truncated), unsolicited turns seen | observation (repeatable) |
| `prompter.capture` | chat | captures the screen and process state (used before a stop) | screen text, status | observation |

The effect-class names above are descriptive. Map them to Centurion's
actual classes during implementation.

**Safety invariant.** While a run is waiting, it is always waiting on a
prompter activity, and every such activity watches its chat (and, for
`await_turn`, the orchestrator scope) for `blocked`. The only gaps are Lua
evaluations, which take milliseconds. So nothing goes unwatched, and no
activity ever sends to a blocked chat (R7).

**Crash safety for sends.** The engine records intent before an effect and
classifies a crash in between as `ambiguous_start` (ADR-0045/0046). The
`prompter.send` reconciler settles that by checking the host log: did a turn
open after the recorded intent? If so, the send happened.

### 3.3 Terminal backend (herdr)

A C++ library used by the handlers: create a workspace and tabs, run a
command in a pane, submit a prompt, read the screen (`visible`, `recent`),
read the agent status hint, read process info, subscribe to events. Each run
gets its own **herdr workspace**. Pin and check a minimum herdr version (its
protocol changed from 0.7.x to 0.9.x within months). tmux and agent-tty are
later alternatives behind the same interface.

### 3.4 Host readers

Normalised host events, tagged with run and chat: `session_bound`,
`host_identity`, `turn_started`, `turn_ended` (with `end_type` and `kind`),
`tool_call`, `subagent_spawned`, `subagent_state`, and `approval_pending`
(if the host exposes it).

**Turn kinds**, computed for the turn a send opened:
- `aborted`: the turn ended with `turn_aborted`;
- `pre-yield`: it completed while a subagent that started during this turn
  is still running;
- `still-running`: it completed while a subagent that started earlier is
  still running;
- `run-idle`: it completed with no subagent in scope running.

Scope is the chat's own depth-1 children, plus another chat's children when
the scenario says so (T-071's D watches C's orchestrator).

**Codex reader (v1).** Rollouts at
`~/.codex/sessions/YYYY/MM/DD/rollout-*-<thread>.jsonl`. Line 1 is
`session_meta` (`source`, `cli_version`, `originator`, `cwd`). Turns are
`event_msg` records `task_started` and `task_complete` / `turn_aborted`.
Subagents come from `session_meta.source.subagent.thread_spawn.parent_thread_id`.
- **Tail incrementally** with offsets and an index by thread (R4).
- **Bind strictly**: use the `/status` session ID, cross-checked against cwd,
  start time and pid. Claim only threads bound to this run or reachable
  through `parent_thread_id` (R2).
- **Parse times as times** (R6).
- Version-pinned (the prototype ran on 0.172.0), with contract tests on
  recorded rollouts.

**Claude Code reader (v2).** Hooks (`Stop`, `SubagentStop`,
`PermissionRequest`, `SessionStart`) set up by a test-only settings file,
appending to a per-run spool, optionally reporting to herdr through
`pane.report_agent`, with the transcript JSONL for anything the hooks don't
carry. Not verified yet.

**Approval detection**, in order of preference: a host signal, then herdr's
`blocked` status, then exact overlay strings on the visible screen. A
screen-only match is labelled `evidence: screen` (R3).

### 3.5 Stops and outcomes

The library's `stop(outcome, reason)` fails the run with a structured
payload (G7). The CLI maps outcomes to exit codes (matching the prototype):

| Outcome | Exit | Meaning |
|---|---:|---|
| `completed` | 0 | the scenario finished and every expectation held |
| `driver_error` | 2 | backend or host failure: no confirmation, a timeout, herdr unreachable |
| `needs_session` | 3 | unexpected state, a failed expectation, a missed window, an exhausted repeat, a failed precheck |
| `blocked` | 4 | an approval or question is pending; never answered |
| `crash` | 5 | the runner or the engine failed unexpectedly |
| `nondeterministic` | 6 | the scenario diverged from its own history on replay |

Stops leave chats running (R8). A stop belongs to one run (R9).

### 3.6 Evidence

The engine's history is the record: definition and frozen source, every
command with its input, every activity result (which carry the host
observations above), effect-evidence records, and the terminal payload.
`prompter export <run>` turns it into one JSONL file for graders, with this
envelope:

```json
{"seq": 42, "t": "2026-11-29T19:04:05.123Z", "run": "…", "chat": "A",
 "author": "host:codex", "kind": "turn_ended", "step": "A1", "refs": [38],
 "data": {"turn": 3, "end_type": "task_complete", "kind": "pre-yield"}}
```

- `author`: `engine`, `scenario`, `backend:herdr`, `host:codex`,
  `host:claude`, `operator` or `human`. Observations are kept apart from
  notes.
- Every decision appears: a window's `not_before` and `deadline`, the send,
  the turn it opened, how it ended, every reply-driven branch (R5), and the
  stop with its reason and screen capture.
- Grading needs only the export (R14). Replay needs only the history
  (`centurion-engine run replay`).

### 3.7 Operator notes

`prompter note --run <id> [--ref <seq>] "text"` writes to a prompter-owned
table (G6) that the engine never reads, so notes can't affect control flow
(R15). Writing a note needs the run token, which the operator holds and the
driven panes never see. A `self-report` author is reserved for agents that
narrate themselves later.

### 3.8 Parallel runs

- The engine runs several runs at once (bounded concurrency in its supervisor).
- Prompter tables (G6): chat bindings (run, chat, pane, pid, thread), fixture
  locks, and the herdr workspace per run.
- **Process rule** (replaces the prototype's allow-list): every running host
  process belongs to a registered run, and this run's chats are exactly the
  ones it launched (R13).
- Load is recorded in the evidence, since shared daemons and usage limits
  slow turns down.

### 3.9 Recovery and resume

- **A crash in the middle of a run** is the engine's ordinary recovery: the
  run is suspended and resumed, and replay brings the scenario back to its
  outstanding activity. Ambiguous sends are reconciled (3.2).
- **Continuing after a stop.** Stopped runs are terminal. To continue (as
  the prototype's `B-from-B5` did), start a new run with
  `input.resume = {from = "B5", bindings_of = <run id>}`. The library reuses
  the recorded chat bindings and skips to that step. The new run records
  where it came from.

### 3.10 Viewer

Reads the engine schema and the prompter tables, never drives a run. It has
an overview tab of all runs and one tab per run, with a lane per chat, open
windows with countdowns, repeat counters and notes. It replays finished runs
from the same data. It ships first as `prompter view`, then as a herdr
plugin pane. It can be built in C++ (FTXUI, as Centurion's CLI is) or as a
separate Rust (ratatui) binary, since its only contract is the schema and
its version.

### 3.11 CLI

`prompter` is the engine CLI with prompter's activities, bundles and
commands added:

| Command | Purpose |
|---|---|
| everything in `centurion-engine` | `db`, `bundle`, `script`, `run start/list/show/history/pause/resume/cancel/replay/export` |
| `prompter doctor` | herdr version and socket, Codex and Claude versions, the sessions folder, the toolchain |
| `prompter run <scenario> [--input JSON]` | builds the bundle (library + scenario), installs it, starts it and follows it; exits with the outcome's code |
| `prompter note` | add an operator note |
| `prompter export <run>` | the grader JSONL |
| `prompter view [run]` | live view or replay |

### 3.12 Packaging

One binary with the engine, the prompter activities, the Lua library and the
built-in scenarios embedded. It's released as tarballs for macOS and Linux
(`amd64`/`arm64`) with `checksums.txt`. The herdr plugin manifest's
`[[build]]` step downloads and verifies the archive for the user's platform
(the same approach as herdr-workflows), and a `setup` step links `prompter`
into `~/.local/bin`. The plugin adds a launch action and the viewer pane.
GitHub releases also serve machines without herdr.

## 4. Risks

- **The engine extraction comes first.** herdr-prompter needs engine phases
  P0 to P4 and gap G1 at least. Activities and host readers can be built and
  tested against fakes before then.
- **herdr churn:** pin a minimum version and keep the backend thin.
- **Host log churn:** pin reader versions and keep contract tests on
  recorded files.
- **Screen fragility:** use the screen only for prechecks and the approval
  fallback.
- **Timing under load:** record the load, and keep windows realistic.
- **Fixture privacy:** recorded rollouts contain real conversation content.
  Redact them before the repository goes public.
