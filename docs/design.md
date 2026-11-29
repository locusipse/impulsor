# Design

Status: draft v0. Written from the T-071 prototype driver (`herdr_driver.py`)
and the design discussion that followed it. It still has to be checked against
the three gate reviews of that driver (see [requirements](requirements.md)).

## 1. Goals and non-goals

Goals:

- Drive the **real interactive surfaces** of coding agents (the Codex TUI and
  Claude Code) through a terminal backend, herdr first.
- Take **timing from host events**: turn ends, subagent state and approvals
  come from the host's own logs and hooks. The screen is a fallback.
- **Safety first.** Never answer an approval. Stop with a named outcome and
  leave chats running for a human.
- Produce **evidence a grader can check** without reading driver code.
- Run **several scenarios in parallel** without them interfering.
- Work from scripts and CI. Packaging as a herdr plugin is optional and
  comes later.

Non-goals:

- General prompt automation or agent workflows. herdr-workflows, prompt
  queues and orchestrators already cover that. herdr-prompter *tests* agents.
- Judging output quality inside the runner. The runner observes and
  enforces the script. Graders, human or LLM, judge from the evidence.
- Replacing headless evals. Use `codex exec` or the Agent SDK wherever the
  surface does not matter. herdr-prompter is for behaviour that exists only
  in the interactive app.

## 2. Overview

```
 scenario.yaml ──► validate ──► engine ◄──── supervisor (stop rules, outcomes)
                                  │  ▲
                 send / launch /  │  │ normalised host events
                 read screen      ▼  │
                             backend │            host readers
                             (herdr) │      (Codex rollout; Claude hooks +
                                  │  │       transcript)
                                  ▼  │             ▲
                           agent panes ──── host session files ┘
                                  │
   every component ──────────► evidence log (runs/<run-id>/events.jsonl)
                                  │
                ┌─────────────────┼──────────────────┐
             grader          live view           replay
```

The evidence log is the **one interface** to everything downstream. The
live view, replay and graders read only the log and the run registry. They
never talk to the runner.

## 3. Components

### 3.1 Scenario engine

- Loads and validates a scenario ([format](scenario-format.md)). Unknown keys
  and references to undefined or later steps fail at load time.
- Launches every chat in the scenario and runs the prechecks before any step
  is sent.
- Runs a **state machine per chat on one shared timeline**. Cross-chat
  triggers are first-class: for example, D1's window opens on C1's turn end.
- Supports two time anchors: *after a turn end* (`within: 15s after A1.turn_end`)
  and *after a send* (`at: 5m after A2.sent`).
- Handles repeats (`every 5m after sent, while still-running, max 4`),
  expectations on how a turn ended, and branches on the reply (`when: reply`).
- Records **the turn opened by each send** and waits on that turn, never on
  "whatever turn is newest" (R1).

### 3.2 Supervisor and outcomes

The supervisor watches every chat in the run, all the time, not only while a
step is waiting. It owns the stop rules:

| Outcome         | Exit | Meaning                                                              |
|-----------------|-----:|----------------------------------------------------------------------|
| `completed`     | 0    | every step ran and every expectation held                            |
| `driver_error`  | 2    | backend failure, timeout or no confirmation; the runner could not act |
| `needs_session` | 3    | unexpected state, a failed expectation, a missed window, an exhausted repeat or a failed precheck |
| `blocked`       | 4    | an approval or question is pending on a chat                         |
| `crash`         | 5    | unexpected exception in the runner                                   |

The exit codes match the prototype. Splitting `needs_session` into a
separate "expectation failed" outcome is an open question.

Invariants:

- **Never answer an approval or an unexpected question.** No keys are sent
  to a chat in the `blocked` state, ever.
- **Stops leave chats running.** The run ends and the panes stay for a human.
- **A stop belongs to one run.** Other runs carry on.
- Before stopping, the supervisor captures the screen of the affected chat
  into the evidence log.

### 3.3 Terminal backends

A small interface. Each backend implements it, and nothing above it knows
which one is in use.

- `Launch(chat) -> Handle`: open a pane or tab, run the launch command, wait
  until ready (ready timeout; blocked at launch → `blocked`).
- `Send(handle, text)` and `Keys(handle, keys...)`.
- `ReadScreen(handle, source)`: `visible` or `recent`.
- `Status(handle)`: an optional hint (herdr: `idle|working|blocked|done|unknown`).
  It is never treated as the source of truth.
- `Process(handle)`: foreground pid, child processes, cwd.
- `Events()`: optional subscription; backends without one are polled.

**herdr (v1).** Uses the socket API or CLI: `tab create`, `pane run`,
`agent prompt`, `pane read`, `agent list`, `pane process-info`,
`events.subscribe`. Each run gets its own **herdr workspace**. Pin a minimum
herdr version and check it with `ping` or `herdr status` at start-up.
herdr's protocol is versioned but changes quickly (0.7.5 → 0.9.x within a
few months).

Later backends: tmux (a stable fallback; `pipe-pane` gives the full byte
stream) and agent-tty (to be evaluated; replayable PTY event log, Ghostty VT
renderer).

### 3.4 Host readers

Host readers turn host-specific files and hooks into **normalised host
events**, each tagged with the run and chat it belongs to:

| Event               | Meaning                                                                 |
|---------------------|-------------------------------------------------------------------------|
| `session_bound`     | a chat is bound to a host session or thread ID                          |
| `host_identity`     | facts about the session (source, CLI version, originator, cwd)          |
| `turn_started`      | a turn opened (with its index in the thread)                            |
| `turn_ended`        | a turn closed: `end_type` (complete/aborted) and `kind` (see below)     |
| `tool_call`         | a function or tool call inside a turn (name only)                       |
| `subagent_spawned`  | a child thread appeared (its parent, path, depth)                       |
| `subagent_state`    | a child started or finished a turn                                      |
| `approval_pending`  | the host is waiting on an approval or question, *if the host exposes it* |

**Turn kinds** (computed when the turn opened by a send ends):

- `aborted`: the turn ended with `turn_aborted`.
- `pre-yield`: it completed while a subagent that started **during this
  turn** is still running.
- `still-running`: it completed while a subagent that started **earlier** is
  still running.
- `run-idle`: it completed and no subagent in scope is running.

A chat's subagent scope is its own depth-1 children by default. A chat can
declare `orchestrator: <other chat>` to add that chat's children (T-071's
chat D watches chat C's orchestrator).

**Codex reader (v1).**

- Files: `~/.codex/sessions/YYYY/MM/DD/rollout-*-<thread>.jsonl`. Line 1 is
  `session_meta`, carrying `source`, `cli_version`, `originator` and `cwd`.
- Turns: `event_msg` with `task_started`, and `task_complete` /
  `turn_aborted` (`last_agent_message` on completion). Tool calls are
  `response_item` entries of type `function_call` / `custom_tool_call`.
- Subagents: `session_meta.source.subagent.thread_spawn.parent_thread_id`
  (and `agent_path`).
- **Tail incrementally** and keep a byte offset per file. Index files by
  thread ID, and discover new files by watching the date folders. Never
  re-scan or re-read whole files on each poll (R4). Tolerate a half-written
  last line.
- **Binding** (R2): a chat is bound to exactly one thread. The primary
  source is the session ID on the `/status` screen. Cross-check it against
  the rollout's `cwd`, the start time and the launch pid. A rollout is
  claimed only if it is bound to this run's chats or is reachable from them
  through `parent_thread_id`.
- Timestamps are parsed as times, never compared as strings (R6).
- Verified against Codex 0.172.0 in the prototype. Version-pin the reader
  and keep contract tests on recorded rollouts.

**Claude Code reader (v2).** Hooks (`Stop`, `SubagentStop`,
`PermissionRequest`, `SessionStart`) are configured through a test-only
settings file. They append to a per-run spool that the reader tails, and
can also report state to herdr through `pane.report_agent`. The transcript
JSONL fills in content the hooks do not carry. Not verified yet.

**Approval detection.** In order of preference: a host signal
(`approval_pending`), then backend status `blocked`, then exact overlay
strings on the visible screen. A screen match is labelled `evidence: screen`
in the stop event, so a grader can see how strong the signal was (R3).

### 3.5 Evidence log

One append-only JSONL file per run (`runs/<run-id>/events.jsonl`), plus
`runs/<run-id>/meta.json` (scenario path and hash, start and end, outcome,
herdr and host versions, the number of runs active at start).

Every line uses the same envelope:

```json
{
  "seq": 42,
  "t": "2026-11-29T19:04:05.123Z",
  "run": "t071-20261129-1904-a1b2",
  "chat": "A",
  "author": "host:codex",
  "kind": "turn_ended",
  "step": "A1",
  "refs": [38],
  "data": { "turn": 3, "end_type": "task_complete", "kind": "pre-yield" }
}
```

- `author` is one of `runner`, `supervisor`, `backend:herdr`, `host:codex`,
  `host:claude`, `operator` or `human`. **Observations** (runner, supervisor,
  backend and host authors) are kept apart from **notes** (`operator`,
  `human`). A grader can filter down to observations only.
- `refs` link an event to earlier events: a send to its window, a turn end
  to its send, a note to what it comments on.
- Every decision is an event: a window opening or closing, a send being
  cleared, a repeat firing, a `when: reply` branch taken (R5), and a stop
  with its reason and screen capture.
- Reply text is stored truncated. The full text stays in the host files,
  which the log points to.

Grading test: for every step, a grader can work out from the log alone when
its window opened, when the send happened, which turn it opened, how that
turn ended, and why the run continued or stopped (R12).

### 3.6 Operator notes

`prompter note --run <id> [--ref <seq>] "text"` appends an `operator` event.

- Notes **never affect control flow**. They cannot trigger a step, close a
  window or clear a stop.
- Writing a note needs the run's token, which only the operator holds. The
  token is not exported into the driven panes, so the agents under test
  cannot annotate their own run.
- Reserved for later: a `self-report` author for agents that narrate
  themselves. Graders would compare these claims against observations.

### 3.7 Parallel runs

- **Run ID** and run folder per run. Chats are addressed as `run/chat`.
- **One process per run**, so a crash or stop stays inside its run.
- **A run registry** (a file under a lock) records, for each active run: its
  chats, pids, threads, fixtures and herdr workspace.
- **Process rule** (replaces the prototype's allow-list): every running
  host process belongs to some registered run, and this run's chats are
  exactly the ones it launched.
- **Fixture locks**: two runs cannot use the same fixture folder.
- **Attribution**: host readers claim only rollouts bound to their own run
  (see 3.4).
- The evidence records how many runs were active. Shared daemons and usage
  limits slow turns down under load, which matters for tight windows.

### 3.8 Resume

`prompter run <scenario> --resume <run-id> --from <step>` rebuilds chat
bindings (pane, thread, pid) from the run's evidence log, logs a `resume`
event and continues from the given step. This replaces the prototype's
hand-written `B-from-B5` path.

### 3.9 Viewer

- Reads only the run registry and evidence logs.
- An **overview tab** lists all runs (scenario, status, current step, stop).
  There is **one tab per run** with a lane per chat on the shared timeline,
  open windows with countdowns, repeat counters and notes inline.
- The same view replays finished runs.
- Ships first as `prompter view`, then as a herdr plugin pane
  (`herdr-plugin.toml`, `[[panes]]`).

### 3.10 CLI

| Command                     | Purpose                                                      |
|-----------------------------|--------------------------------------------------------------|
| `prompter validate <file>`  | load and check a scenario                                    |
| `prompter doctor`           | check the environment: herdr version, host versions, socket, paths |
| `prompter run <file>`       | start a run (`--chats A,B` selects chats, `--resume`, `--from`) |
| `prompter runs`             | list runs from the registry                                  |
| `prompter note`             | add an operator note                                         |
| `prompter view [run]`       | live view, or replay of a finished run                       |

## 4. Packaging

A single Go binary. A herdr plugin manifest comes later. It adds a launch
action with herdr context injected, the viewer as a plugin pane, and a
marketplace listing (GitHub topic `herdr-plugin`). It adds no capabilities,
since plugins use the same CLI and socket API.

## 5. Risks

- **herdr churn.** Pin a minimum version, keep the backend thin, and keep a
  tmux fallback.
- **Host log churn.** Rollout and transcript formats change between
  versions. Version-pin the readers, keep contract tests on recorded files,
  and run `doctor` checks.
- **Screen fragility.** Use the screen only for prechecks and the approval
  fallback, never for timing.
- **Timing under load.** Parallel runs share daemons and usage limits.
  Record the load and keep windows realistic.
- **Fixture privacy.** Recorded rollouts contain real conversation content.
  Redact or replace them before the repository goes public.
