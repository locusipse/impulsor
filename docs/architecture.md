# Architecture

How impulsor is built. What it does is in the [spec](spec.md); why a
choice was made is in the [ADRs](adr/README.md).

Status (2026-12-07): draft v1, renamed from `docs/design.md`; the section
numbers are unchanged, so "design 3.4" in older text is section 3.4 here.
impulsor is built on
[centurion-engine](https://github.com/locusipse/centurion-engine): scenarios are
sandboxed Lua workflows, every interaction with an agent is a recorded
activity, and the engine's event history is the evidence. The engine has been
extracted from Centurion; the gaps this design relied on (G1 to G8) are
recorded in `centurion-engine/docs/extraction-plan.md`. Sections 1 to 4
describe impulsor as it is built today; the target, a terminal library
without the engine, and the steps to it are in
[section 5](#5-target-the-terminal-library). Step 1 of those is built: the
terminal and host work is the engine-free `impulsor.driver`, and the
engine activities wrap it ([3.2](#32-activities)).

Sources: the T-071 prototype driver (`herdr_driver.py`), the design
discussion, a survey of Centurion at `b98cb4aa`, and a validation of this
design against the finished T-071 run 1, gate reviews 10 to 14 and the
operator brief through addendum 17 (the report is kept privately with the
Planar project as `scratch/impulsor-validation.md`; its findings are
folded into this document and the [spec](spec.md)).

## 1. Context

What impulsor must do (drive the real interactive apps, time from host
events, never answer an approval, stop with a named outcome, leave
replayable and gradeable evidence, run in parallel) is stated in the
[spec](spec.md#what-impulsor-does). The choices that shape how it is built
are ADRs: herdr as the terminal backend behind an interface
([0001](adr/0001-herdr-terminal-backend.md)), the safety rules
([0002](adr/0002-safety-rules.md)), centurion-engine with its history as
the evidence ([0003](adr/0003-engine-history-is-the-evidence.md)), Lua
scenarios in one bundle ([0004](adr/0004-sandboxed-lua-scenarios-in-one-bundle.md)),
one released binary ([0005](adr/0005-one-binary-released-as-archives.md))
and the engine as a submodule ([0006](adr/0006-engine-as-a-git-submodule.md)).

```mermaid
flowchart LR
    scenario["scenario.lua"] -->|"bundle build: library + scenario"| bundle["bundle (frozen source)"]
    bundle --> run["centurion-workflow run"]
    run -->|"workflow.activity(...)"| handlers["impulsor activity handlers (C++)"]
    handlers --> backend["herdr backend: tabs, prompts, screen"]
    handlers --> readers["host readers: Codex rollouts; Claude hooks and transcripts"]
    backend --> panes["agent panes"]
    panes --> files["host session files"]
    readers --> files
    run --> history[("engine history: the evidence")]
```

One step of a scenario, a send and the wait for its turn, runs like this
(sections 3.2 and 3.4):

```mermaid
sequenceDiagram
    participant S as Scenario (Lua)
    participant E as Engine
    participant A as impulsor activity
    participant B as herdr backend
    participant H as Host reader
    S->>E: activity impulsor.send (text, not_before, deadline)
    E->>A: run the send
    A->>A: wait until not_before
    A->>B: wait for idle or done, watching for blocked
    A->>H: on disagreement (backend working, host turn ended), the host wins
    A->>B: type the text, inside the window
    A->>H: confirm the new turn by its turn_id
    A-->>E: result: sent, or missed_window, blocked, steered, driver_error
    S->>E: activity impulsor.await_turn (turn_id)
    E->>A: run the wait
    A->>H: wait for that turn to end, watching for blocked
    A-->>E: result: end_type, kind, reply, subagents
    S->>E: next step, or impulsor.stop (outcome, reason)
```

## 2. How it fits on the engine

| Concept | In impulsor | In centurion-engine |
|---|---|---|
| Scenario | a Lua script using the impulsor library | a workflow bundle (frozen source) |
| One scenario execution | a run (one per chat group, e.g. T-071's A, B, CD) | a workflow run |
| Launch a chat, send a prompt, wait for a turn | impulsor activities | activities registered through `extension::registry` |
| Timing windows | absolute deadlines computed in Lua from recorded timestamps | plain activity inputs (no engine timers needed, G4) |
| Stop with an outcome | `stop(outcome, reason)` in the library | a run failure with a structured payload (G7) |
| Evidence | the run's history, plus impulsor observations | `workflow_events`, activity rows and results, `activity_effect_records` |
| Replay, recovery, pause, cancel | provided | provided |
| CLI | `impulsor` = the engine CLI plus impulsor commands | `centurion_engine::cli` |

The parts and how they connect are the first diagram in
[section 1](#1-context).

## 3. Components

### 3.1 Scenarios (Lua)

A scenario is a Lua script that uses the impulsor library ([API](scenario-api.md)).
At build time the library and the scenario are concatenated into one bundle
entry (gap G2, option a), so the frozen source contains everything that runs
([ADR 0004](adr/0004-sandboxed-lua-scenarios-in-one-bundle.md)).

The engine's replay rules apply as they are:
- every evaluation replays from frozen source, and diverging from the
  history fails the run as `nondeterministic`;
- the sandbox has no clock, I/O or randomness; time comes only from
  recorded activity results;
- a run has **one outstanding activity at a time** (G3), so the steps in one
  run are sequential. Chat groups that must proceed concurrently are separate
  runs. Since engine ADR-0015 (`lua-5.5-v6`) a run can fan out to child
  runs; scenarios on `lua-5.5-v5` don't.

Scenarios use the safe standard-library subset and JSON from engine gap
**G1**, on `lua-5.5-v5` (engine ADR-0007).

**Engine gaps.** The engine gaps this design depended on (G1 to G7 in
`centurion-engine/docs/extraction-plan.md`) are closed or worked around;
G1 and G8 shipped on `lua-5.5-v5` (engine ADR-0007, ADR-0008). Scenarios
get real regular expressions through engine gap G8 (RE2 host functions on
the next engine version). Until then, frontier patterns stand in, as in
`scenarios/t071/b.lua`.

**As built** (`impulsor.scenario`): the library is
[`lua/impulsor.lua`](../lua/impulsor.lua), compiled into the binary with
`#embed`. `compose` puts it in front of a scenario with a separator naming
the library's SHA-256. `build` and `write` produce the engine's bundle
directory (`bundle.json` and `main.lua`) on `lua-5.5-v5`, with an input
contract for the run configuration. `lua-5.5-v5` has no Lua patterns, so
reply text is matched with `regex` (RE2).

A run needs a larger resource budget than the engine's compiled default of
16 activity attempts, a 30-minute deadline and 1 MiB of each byte class:
T-071's B needs 18 attempts before any repeat, real runs wait on agents for
longer, and one scrollback capture can pass 1 MiB. Since engine ADR-0012,
whoever starts a run can set its budget (`runtime::run_budget`, up to
65,536 attempts, 24 hours and 1 GiB of each byte class). `impulsor run`
(C5) sets one for each scenario run (`scenario_budget`): the attempts and
deadline it is given, 64 MiB of activity input, and 256 MiB of results over
4 live attempts. Each attempt reserves a quarter of the result bytes,
64 MiB, which holds a capture's two herdr answers (each at most 16 MiB) as
JSON. A run that exhausts its budget fails with `resource_exhausted` or
`run_deadline_exceeded`; since the engine at `65ba476`, a result larger
than its attempt's reservation fails that activity with
`result_exceeds_reservation`, which the run reports as a `crash`.

### 3.2 Activities

Registered through the engine's extension registry. Each one has a
namespaced identity, a contract version, an effect class and a schema.
Command keys are the scenario's step IDs.

**Driver and adapter.** The work behind the activities is not engine-bound.
`impulsor.driver` (`src/driver/`) holds the eight operations (`launch`,
`send`, `await_turn`, `capture`, `await_quiet`, `fixture`, `host_config`,
`release`) as state machines. `driver::start(kind, request, services, hooks)`
takes JSON input and returns an `operation` whose `advance` does one short
round of backend and host reads and finishes with a `driver::result` (a
`succeeded` or `failed` status, the result or error JSON, the error class and
message). The module reaches the terminal through `impulsor.session`'s `host`
(see [3.3](#33-terminal-backend-herdr)), and imports the host readers and
`impulsor.digest`, and names no engine type; the build enforces that
([5.2](#52-construction-plan)). `impulsor.activities` (`src/activities/`) is
the engine side: the registration, the frozen contracts (`contract.cpp`), the
capability grants, the adapter that runs an operation on the engine's
executor and sleeps between rounds, and the three activities that touch only
the engine's records (`decide`, `stop`, `precondition`). Its `start` handles
those three and forwards the other kinds to `driver::start`. `to_engine`
maps a `driver::result` one to one onto the engine's `execution_result`
(`succeeded` or `failed`, the same JSON and error fields, no retry delay, no
park), so an activity's behaviour is the driver's. `activities::services`
extends `driver::services` with the engine-side members (the latest-run
lookup, the evidence repository, the identifier source). The driver's JSON
interface is not the final session API; that is
[5.3](#53-open).

| Activity | Input | Does | Result | Effect class |
|---|---|---|---|---|
| `impulsor.precondition` | campaign, scenario, outcome | finds the latest run of that scenario in the campaign | the run found, its outcome, pass or fail | observation |
| `impulsor.launch` | chat label, fixture, launch command, prechecks, host-config checks | opens a herdr tab in the run's workspace, runs the launch command, waits for ready, runs the prechecks (with a bounded retry for the `/status` read), and binds the chat to its host thread | pane, pid, argv, thread, the statuses seen while waiting, precheck record (the `/status` lines and booleans, the process set and a snapshot of the registry), host and herdr versions | not idempotent |
| `impulsor.send` | chat, text, `not_before`, `deadline`, host requirements and isolation (first send only), `queue` (Claude only) | waits until `not_before`, then for the chat to be idle (`idle` or `done`; see R11), or with `queue` for Claude's input box even while it works, watching for `blocked`; sends if still before `deadline`; confirms a **new turn** by its `turn_id` in the host log. On the first send it also checks host identity and waits for the opening context to check isolation | `sent_at`, `turn_id`, `host_started_at`, the statuses seen before sending, the deadline and margin; on the first send, the host identity and the opening-context check; with `queue`, `delivery` (`turn` or `mid_turn`); or `missed_window` / `blocked` / `steered` | not idempotent |
| `impulsor.await_turn` | chat, `turn_id`, classification scope, isolation, timeout | waits for **that** turn to end (R1), watching for `blocked`, then classifies it | `started_at`, `ended_at`, `turn_id`, `end_type`, `kind`, tool calls, subagents (running, last started), descendants at any depth with their opening-context checks, the full reply and its SHA-256, the statuses seen and the status at the end, the number of screen checks and the last screen hash, unsolicited turns seen | observation (repeatable) |
| `impulsor.await_quiet` | chat, scope, timeout | waits until no subagent in scope is running | when it went quiet, or the ones still running | observation |
| `impulsor.capture` | chat | captures the screen and process state (used before a stop) | screen text, status | observation |
| `impulsor.release` | chat | ends a chat's registration after the session has finished with it (the pane is not closed by default) | released at | not idempotent |

The effect-class names above are descriptive. The engine classes
(`store::activity_effect`, set in `src/activities/contract.cpp`): `launch`
and `fixture` are `at_most_once`, `send` is `reconcilable`, `host_config`
and `release` are `idempotent`, and the rest are `pure`.

**Launch order.** A launch opens the run's workspace if it has none, builds
the launch command, and then spawns the chat in a new tab. For a Claude Code
chat the command carries the chat's own hook settings, so it is built, and
its settings file written, before the tab exists: a Claude launch whose command
can't be built (no hook command, unwritable folder, invalid `host.settings`)
ends `driver_error` without opening a tab. Before step 2 the tab was opened
first and left behind. A spawn that fails after the tab opened still records
the workspace, tab and pane IDs in the result, so the tab can be found and
closed.

**Safety invariant.** While a run is waiting, it is always waiting on a
impulsor activity, and every such activity watches its chat (and, for
`await_turn`, the orchestrator scope) for `blocked`. The only gaps are Lua
evaluations, which take milliseconds. So nothing goes unwatched, and no
activity ever sends to a blocked chat (R7).

**Negative checks leave a trace.** A waiting activity records how many
screen and status checks it made and what it saw, not only a positive match,
so the evidence can show that no overlay was present during a wait.

**Crash safety for sends.** The engine records intent before an effect and
classifies a crash in between as `ambiguous_start` (Centurion ADR-0045/0046,
carried into the engine's effect evidence; intent before dispatch is engine
ADR-0019). The
`impulsor.send` reconciler settles that by checking the host log: did a turn
open after the recorded intent? If so, the send happened.

Open: the engine's `docs/use-cases.md` (S16, gap G9) says a crash after the
intent parks the activity in `reconciliation_required` and that settling an
ambiguous effect from outside evidence is missing. Check that against this
reconciler.

**As built** (`impulsor.activities`, contract version 1): `launch`, `send`,
`await_turn` and `capture`, plus two that touch nothing outside the engine:
`decide`, which records a reply-driven decision (R5), and `stop`
(section 3.5). The first four require the capabilities
`impulsor.terminal` (all four) and `impulsor.host.codex` (send and
await_turn). The engine runs an activity only when its run holds a grant
for each capability it requires (engine ADR-0030), so every run impulsor
starts requests `activities::grants()`: those two and `impulsor.machine`. Effect classes: `launch` is `at_most_once`, `send` is
`reconcilable`, `await_turn` and `capture` are `pure`. Each activity is a
state machine that the engine adapter advances on a timer-capable executor,
so a long wait holds no thread. A result always names its `outcome` (`ok`,
`blocked`, `missed_window`, `steered`, `driver_error`, `needs_session`) and
carries its evidence; the scenario library turns that into the run's
outcome. Only malformed input fails the activity itself. Times in inputs
and results are epoch milliseconds.

A send records its intent (operation `send`: pane, thread, the text's
SHA-256 and the time, never the text) before it types, and its outcome
(`send/outcome`) afterwards. `reconcile_send` reads the host log for a turn
that opened after a recorded intent. The engine can't yet accept that
finding for a parked activity: it accepts only terminal evidence published
under a live fence (engine gap G9).

Not built yet: `precondition`, `await_quiet` and `release`; the precheck's
process-set and registry checks (R13) and host-configuration checks (R21,
`codex plugin list`), which need the impulsor tables (C5). Until then each
run's workspace is held in memory, so a restarted process can't drive the
panes an earlier one opened.

### 3.3 Terminal backend (herdr)

Today's backend. [ADR 0007](adr/0007-impulsor-owns-its-terminal-layer.md)
supersedes the choice of herdr: impulsor's own pseudo-terminal layer with
libghostty-vt replaces it, and herdr goes at refactor step 5
([section 5](#5-target-the-terminal-library)). Until then this section
describes what runs.

A C++ library used by the handlers: create a workspace and tabs, run a
command in a pane, submit a prompt, read the screen (`visible`, `recent`),
read the agent status hint, read process info, subscribe to events. Each run
gets its own **herdr workspace**. Pin and check a minimum herdr version (its
protocol changed from 0.7.x to 0.9.x within months). tmux and agent-tty are
later alternatives behind the same interface
([ADR 0001](adr/0001-herdr-terminal-backend.md)).

The driver doesn't call this interface directly. It works through the session
interface, `impulsor.session` (`src/session/`, [ADR 0009](adr/0009-session-interface-and-local-backend.md)):
a `host` with groups (herdr's workspaces), sessions (its panes), `spawn`,
input, reads, `status`, `list_processes`, and for a host that can, `resize`,
snapshots, events, `kill` and the exit status. `terminal_host` adapts any
`backend::terminal` behind it, forwarding one call to one call (`spawn` is
`create_tab` then `run`); what herdr can't do (`resize`, `kill`, the exit
status, a spawn with extra variables or a size) answers `unsupported`, and a
failed `run` after the tab opened returns the IDs it opened in the error.
The CLI wraps the ownership guard in a `terminal_host`; the guard's adopt
hooks stay on the guard. The value types of the backend are re-exported by
the session module until step 5 moves them.

Built as `impulsor.backend` (the `terminal` interface, the `owned` guard that
refuses any workspace, tab or pane the run didn't create, and a scripted
`fake`) and `impulsor.backend.herdr`, which speaks herdr's socket API
directly: one JSON request line per connection on `$HERDR_SOCKET_PATH` or
`~/.config/herdr/herdr.sock`. It is checked against herdr 0.8.2's schema
(protocol 20) and refuses another protocol. A chat is launched with
`pane.send_input` (the command line and Enter), the API form of
`herdr pane run`. Event subscriptions aren't used yet.

**Checked live** on 2026-12-01 (herdr 0.8.2, Codex 0.172.0), in a
throwaway workspace that was closed afterwards. No prompt was sent and
nothing was answered.
- One request per connection works, and `impulsor doctor` passes the
  protocol check.
- `pane.send_input` with `enter` runs a command in the pane.
- `pane.process_info` reports each foreground process's cwd on macOS.
- `pane.get` reports agent `codex`, status `idle`, once the TUI is up.
  No trust dialog appeared for a new directory.
- `agent.prompt` refuses a pane with no agent (`agent_not_found`). herdr's
  help says targets accept "pane ids that currently host agents".
- `/status` shows a `Server`, `Directory`, `Permissions` and `Session`
  row. Codex wraps a long `Directory` value over several indented lines,
  so the parser joins them before comparing paths. The other rows include
  `Account` and `ChatGPT workspace`, which are never kept.

**First live run** (2026-12-01): T-071's probe, run by `impulsor run`
against a rebuilt fixture, completed in 30 s. The evidence is archived in
Planar's `scratch-t071-live/after-probe-shakedown-20261201/`, with the
setup and teardown recorded in its `cleanup.md`. The run showed:
- every launch precheck passing, with the Codex chat ready in 4 s;
- host identity `vscode` / `codex-tui` / `0.172.0`;
- the installed plugin root absent from the chat's and its subagent's
  opening context;
- the probe's two threads excluded in the export;
- R11's host-wins path. herdr still said `working` after P1's turn ended,
  and P2 was sent at once from the rollout's turn end.

### 3.4 Host readers

The readers are part of the engine-free library and use no engine type. The
digests the Claude and machine readers and the driver record (the prompt
digest, the screen, reply, intent and text digests) come from
`impulsor.digest` (`src/libs/digest/`), a local FIPS 180-4 SHA-256
that spells its result like the engine's `sha256_hex`. The activities' tests
check the two agree on every length from 0 to 300 and on a 1 MiB input. The
frozen contract digests of the activities (their input and result schema
digests, [3.2](#32-activities)) stay on the engine's crypto, so a digest bug
cannot change a registered contract.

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
`~/.codex/sessions/YYYY/MM/DD/rollout-*-<thread>.jsonl`, or `.jsonl.zst`
once Codex has compressed them (98.6% of the files on the development
machine). Line 1 is `session_meta` (`source`, `cli_version`, `originator`,
`cwd`, the thread's creation `timestamp`; no pid). Codex writes the file only
at the thread's **first turn**, from the shared app-server daemon. Turns are
`event_msg` records `task_started` and `task_complete` / `turn_aborted`,
paired by `turn_id`. A turn's own records arrive over about a second:
`task_started`, then the developer records (the opening context, including
the skill list), then the user message. Subagents come from
`session_meta.source.subagent.thread_spawn.parent_thread_id`, and the parent's
own file records their lifecycle as `item_completed` items of type
`SubAgentActivity` (`started`, `completed`, `interacted`, `interrupted`).
- **Tail incrementally** with offsets and an index by thread, reading
  `.zst` as well as plain files, and preferring the parent's
  `SubAgentActivity` items to scanning other files (R4). A file that
  disappears is "unknown", not a crash.
- **Bind strictly**: use the `/status` session ID, cross-checked against cwd
  and the thread's creation time (its UUIDv7 time, equal to
  `session_meta.payload.timestamp`), which must fall between launch and
  ready. Binding completes at the first send, when the file appears. Claim
  only threads bound to this run or reachable through `parent_thread_id`
  at any depth (R2).
- **Tabbed `/status`**: when Codex shows the status modal seen in 0.174.0,
  the driver checks the visible tab before each navigation key. It reads
  server, directory and permissions from Configuration and the thread ID
  from Session. It confirms the default composer and its shortcut footer
  after Escape before binding the thread. The precheck keeps only selected
  status rows and omits raw captures after submitting `/status`.
  [Codex status modal tests](https://github.com/openai/codex/blob/rust-v0.174.0/codex-rs/tui/src/chatwidget/tests/status_command_tests.rs)
- **Wait for the record a decision needs** (R20): every predicate names the
  record it reads, waits for it with a bound, and treats "not there yet" as
  unknown. For the opening context, that is the first `response_item`
  message with role `user`; the developer records before it hold the skill
  list. `session_meta.base_instructions` is not the opening context.
- **Order by `ordinal`** within a file: one record in eleven shares its
  millisecond with the one before. **Parse times as times** (R6): ISO strings
  with `Z`, epoch seconds, epoch milliseconds and `{secs, nanos}` durations.
  File names and day folders use local time.
- **Steering**: a message sent while a turn is running is folded into that
  turn and opens none. The reader reports it as `steered`.
- **Child rollouts** may begin with a zero-length `task_complete` and
  `turn_aborted` pair before the real turn; ignore it.
- Version-pinned (the prototype ran on 0.172.0), with contract tests on
  recorded rollouts.

**Claude Code reader (v2).** Hooks (`Stop`, `SubagentStop`,
`PermissionRequest`, `SessionStart`) set up by a test-only settings file,
appending to a per-run spool, optionally reporting to herdr through
`pane.report_agent`, with the transcript JSONL for anything the hooks don't
carry. Not verified yet.

**As built** (`impulsor.host.claude`, C6):
- **Hooking a run.** `impulsor claude-settings --spool F` prints the
  test-only settings file. It registers `impulsor claude-hook --spool F`
  for `SessionStart`, `UserPromptSubmit`, `Stop`, `SubagentStart`,
  `SubagentStop`, `PermissionRequest`, `Notification` and `SessionEnd`. `claude-hook`
  appends each event, stamped with its arrival time, as one spool line. It
  prints nothing and always exits 0, so it never changes what Claude does.
- **Reading the spool.** The reader tails the spool and the transcript by
  offset (R4). `observe_hooks` gives, per session since a time:
  - the first `UserPromptSubmit`, which confirms a send (R10);
  - the `Stop` that ends the turn, with `last_assistant_message`;
  - `SubagentStop` events;
  - `SessionEnd`;
  - a pending approval, from `PermissionRequest` or a `permission_prompt`
    notification not yet followed by a submit or stop. This is the host
    signal of R3, evidence `host`.
- **Reading the transcript.** Turns run from a typed prompt (a `user`
  record with text and no tool result) to an `assistant` record with
  `stop_reason: end_turn`. Sidechain records count toward their turn but
  never split it. `session-owner` records, which carry account IDs, are
  never read.
- **Where the formats come from.** The hook formats come from the hooks
  reference. The transcript's layout comes from a local transcript's
  record types and keys; no text was copied. Nothing was recorded from a
  run yet.
- **Two documented limits.** In an interactive session, hooks wait until
  the folder-trust dialog is accepted, which the driver never does, so a
  fixture must be trusted beforehand. Hooks passed through `--settings`
  are documented only indirectly, so the settings belong in the fixture's
  `.claude/settings.json`.
- **Claude chats in the activities.** A scenario whose `host.kind` is
  `claude` drives Claude Code chats:
  - **`impulsor.launch`** writes the chat's own hook settings file and
    spool. They live in a `claude/` folder beside the database, never in
    the fixture. It starts the launch command with `--settings <file>`, and
    waits for herdr to report agent `claude` ready. It then binds the
    session from the `SessionStart` hook, which must report the fixture as
    its cwd. There is no `/status` step.
  - **`impulsor.send`** keeps the Codex window and idle rules; the host is
    idle once the session's last hook was a `Stop`. A `PermissionRequest`,
    or a `permission_prompt` notification, stops the send as `blocked` with
    host evidence before anything is typed. The send is confirmed by the
    `UserPromptSubmit` carrying the sent text's digest. The turn ID is
    Claude's `prompt_id`, or else the session and the submit time.
  - **`impulsor.await_turn`** ends at the `Stop` after that submit, taking
    the reply from `last_assistant_message`. The turn is `pre-yield` when
    background tasks are still running at the `Stop`, `run-idle`
    otherwise. Tool calls come from the transcript's turn, and subagents
    from `SubagentStop`.
    - **Agents run in the background.** Claude Code 2.1.334 ran the Agent
      tool in the background (its tool result has `isAsync: true` and the
      `agentId`). The turn stopped with "The subagent is still running.",
      then Claude Code submitted a `<task-notification>` naming the agent's
      task itself and answered it in a turn of its own. So a turn that
      started background agents ends at a `Stop` only once each agent's
      notification has come and the turn answering it has stopped; the
      reply is that last `Stop`'s, and `continued_by` lists the tasks. A
      prompt that isn't such a notification ends the following. With
      `follow: false` the turn ends instead at its own first `Stop`, where
      it yielded, as `pre-yield`; `pending` lists the background agents it
      started. Run 4's dispatch stops reported the running worker in
      `background_tasks`, and so did the worker's own `SubagentStop`, with
      its notification under 0.2 s later, so quiet holds until the
      notification turn has stopped. A worker that finishes before the
      turn stops is delivered mid-turn: its notification's submit comes
      with no `Stop` before it (campaign t071-claude-20261202-5, C1), so
      the first `Stop` may come after it. With `dispatch: true` the wait
      ends at the turn's first `SubagentStart` of a named type, as
      `dispatched`, with the skills loaded before it.
    - **Agents resumed with `SendMessage`.** A finished agent that the
      main conversation sends a message to is resumed in the background
      (Claude Code 2.1.335: the tool result has `success: true` and
      `resumedAgentId`), and answers through its own `<task-notification>`,
      as a background agent does. The turn follows it the same way, so
      the reply is the answer the notification turn gave
      (conductor-s2-20261203-2, S2, where it used to end at the main
      session's own `Stop`).
    - **A message typed while Claude works.** By default a send waits for
      an idle chat (R11). That can't time a message to land while a fast
      worker runs: in t071-claude-20261202-7, B1's worker finished in 8 s,
      before B1's turn stopped, and its notification turn began 0.1 s
      after the `Stop`, so B2's 15 s window closed with the chat working.
      A send with `queue: true` (Claude only) types into the input box
      while the chat works, as a person would; the box must still show
      and no approval be pending (R7). Claude Code queues the text and
      hands it to the running turn, recording it in the transcript as an
      `attachment` of type `queued_command` with `commandMode: prompt`
      (seen in 2.1 transcripts), or submits it as a turn of its own when
      the running turn stops first. The send is confirmed by that record
      (`delivery: mid_turn`, no turn ID, so the scenario waits with
      `quiesce`) or by its `UserPromptSubmit` (`delivery: turn`, or
      `mid_turn` when no `Stop` came between).
    - **A late internal agent is a compaction.** About 54 minutes after a
      chat went idle, Claude Code ran an internal subagent and fired
      `SessionStart` with `source: compact` (runs 4 and 5). Quiet can't
      foresee it, and nothing a scenario waits on depends on it.
    - **Effort:** each `Stop` carries `effort.level`, the effort in force;
      the turn lists the distinct levels in `efforts`. A Claude session
      can't see its own effort, so a scenario that needs one states it in
      the request and checks it against `efforts` (t071-claude's A).
    - **Claude Code's own subagents** have an empty `agent_type` and no
      transcript of their own. They are listed in `internal_subagents`,
      not in `subagents`, and the isolation check skips them.
  - **Identity (R12).** Claude Code writes `version` and `entrypoint`
    (`cli` for the interactive app) on every transcript record. The first
    send reads them from the first record once the prompt is confirmed,
    and checks them against `host.require` (`cli_version`, `entrypoint`).
  - **Isolation (R20, R21).** The opening context is the transcript's
    records before Claude's first answer. Until that answer is written,
    nothing counts as found. Each subagent that stops during a turn has its
    own transcript (`SubagentStop`'s `agent_transcript_path`), read the
    same way on its own chain. Markers are plain text: an installed
    plugin shows up as its skills' names in the `skill_listing`
    attachment, so a Claude scenario lists names such as `planar:run`.
    The subagent check is limited: one still running when its turn ends is
    checked only when a later wait sees its `SubagentStop`.
    Names can't tell two copies of one plugin apart, but a skill's load
    can: Claude Code writes a meta `user` record after the `Skill` tool's
    result that opens with `Base directory for this skill: <folder>` (seen
    with 2.1.334). `impulsor.await_turn` returns those folders as `skills`,
    from the main conversation's records in the turn and from the
    transcripts of the subagents that stopped in it.
  - **`impulsor.await_quiet` (R23)** waits until no turn is running, the
    latest `Stop` or `SubagentStop` reports no background task, and every
    subagent that started (`SubagentStart`) has stopped. The background
    task count leaves Claude Code's own subagents out: in the live probe
    one stopped after quiet had been declared. Those still running are
    listed in `running`. Claude Code's own subagents fire no
    `SubagentStart` (2.1.334), and their `SubagentStop` came up to 0.8 s
    after the turn's `Stop`, so the chat's hooks must also have been silent
    for 2 s. One that starts later, such as minutes after the chat went
    idle, can't be foreseen; it is recorded in a later turn's
    `internal_subagents`. A
    Claude Code whose stops don't report background tasks can't be called
    quiet: that is a `driver_error`, not a guess.
  - **The library** carries the chat's spool and transcript from its
    launch to its sends and waits.
- **Not built yet for Claude:** `pane.report_agent`, and checking Claude
  Code's own plugins in its settings (R21's `plugins_disabled` is Codex's).
  The transcript fields above come from a local transcript's keys; a live
  run will confirm them.

- **Checked live** (2026-12-01, Claude Code 2.1.333, owner-approved). A
  throwaway folder was trusted for the check in `~/.claude.json`, and the
  entry was removed afterwards. A one-prompt scenario completed and graded.
  The check showed:
  - hooks given with `--settings` fire in an interactive session;
  - `SessionStart` carries the session, transcript, cwd and model;
  - herdr detects the agent as `claude`, ready 4 s after launch;
  - `UserPromptSubmit` carries Claude's `prompt_id`;
  - the `Stop` came 0.7 s later with the reply.

  The first attempt stopped at the process check. Claude Code titles its
  process with its version, so herdr names the process `2.1.333`, while
  `argv[0]` is `claude`. The launch now matches the agent by process name
  or by `argv[0]`.

**Approval detection**, in order of preference: a host signal, then herdr's
`blocked` status, then exact overlay strings on the visible screen. A
screen-only match is labelled `evidence: screen` (R3). For a Codex TUI
attached to the shared daemon, herdr's hook doesn't run in the daemon, so
its status is itself derived from the screen and counts as screen evidence.
Codex 0.172.0 records model-initiated **questions** in the rollout (a
`request_user_input` or `request_user_input_async` call, then an
`AgentMessage` item with a `questions` field), so the reader raises
`question_pending` from the host. No rollout record for a pending
**approval** has been seen yet (open question 1).

A Claude send also types only while Claude Code's **input box** shows: a
line starting with `❯` right under a rule of `─`. Claude Code can replace
the box with a dialog of its own while the chat is idle; in a live probe
(2026-12-01, 2.1.334) its "Teach auto mode about your environment?" menu
appeared after the first turn, herdr said `done`, and the prompt was typed
into the menu. Now the send waits for the box, and if the window closes
with the chat idle but no box, it stops `blocked` with `evidence: screen`,
`signal: dialog` and the screen. Nothing is typed into a dialog.

**Backend and host disagree.** herdr reports `done`, not `idle`, after a
turn, and once in fourteen turn ends it still reported `working` at the
host's `task_complete`. For timing, the host wins; the disagreement is
recorded (R11).

**Environment isolation** (R21). A host can pick up configuration the test
must not see, such as an installed plugin's skills. The launch precheck
checks host configuration (for example `codex plugin list`), and the
opening context of every thread in scope, at any depth, is checked against
the scenario's `isolation` rules once it is present.

### 3.5 Stops and outcomes

The library's `stop(outcome, reason)` fails the run with a structured
payload (G7). It calls the `impulsor.stop` activity, which always fails with
`{"code": "stopped", "outcome", "reason", "detail"}`, and the engine fails
the run with that error. A Lua `error()` can't do this: the engine replaces
its message with a generic one. The stop is in the history like any other
step, and replays. The CLI maps outcomes to exit codes (matching the
prototype); the table is in [the CLI](cli.md#outcomes-and-exit-codes).

Stops leave chats running (R8). A stop belongs to one run (R9).

### 3.6 Evidence

The engine's history is the record: definition and frozen source, every
command with its input, every activity result (which carry the host
observations above), effect-evidence records, and the terminal payload.
`impulsor export <run>` turns it into one JSONL file for graders, and
`impulsor grade` checks such a file. The export's format and the reference
grader are in [the CLI](cli.md#the-evidence-export): what a grader may
rely on is behaviour. The export is built by `impulsor.evidence` from the
engine's history and impulsor's tables (C5b).

### 3.7 Operator notes

`impulsor note --run <id> [--ref <seq>] "text"` writes to a impulsor-owned
table (G6) that the engine never reads, so notes can't affect control flow
(R15). Writing a note needs the run token, which the operator holds and the
driven panes never see. A `self-report` author is reserved for agents that
narrate themselves later.

**As built:** `impulsor note <run> <text> [--ref SEQ] [--author operator|human]`
writes to `impulsor_notes`. The run token isn't built yet: anyone who can
write the database file can add a note.

### 3.8 Parallel runs

- The engine runs several runs at once (bounded concurrency in its supervisor).
- Impulsor tables (G6): chat bindings (run, chat, pane, pid, thread), fixture
  locks, and the herdr workspace per run.
- **Process rule** (replaces the prototype's allow-list): every running host
  process belongs to a registered run, and this run's chats are exactly the
  ones it launched (R13). Chats stay registered after their run ends,
  including after `completed`, until they are released
  (`impulsor.release` or `impulsor release <campaign>`), because later runs of the
  same campaign expect earlier chats to keep running.
- **Preconditions across runs** (R22): a scenario can require that the
  latest run of another scenario in the same campaign ended with a given
  outcome (T-071: the probe gates A, B and CD, which run in that order).
  The check is a recorded activity, so a replay sees the same answer.
- **Quiet before completing** (R23): work can outlive the last turn (D's
  orchestrator ran 3.6 minutes past it). A scenario that hands the fixture
  to teardown waits for quiet in its scope first.
- Load is recorded in the evidence, since shared daemons and usage limits
  slow turns down.

### 3.9 Recovery and resume

- **A crash in the middle of a run** is the engine's ordinary recovery: the
  run is suspended and resumed, and replay brings the scenario back to its
  outstanding activity. Ambiguous sends are reconciled (3.2).
- **Continuing after a stop.** Stopped runs are terminal. To continue (as
  the prototype's `B-from-B5` did), start a new run with
  `input.resume = {from = "B5", bindings_of = <run id>}`. The library reuses
  the recorded chat bindings and skips to that step. The reuse runs the full
  precheck again (R24). The new run records where it came from and the
  session ruling it implements.
  **As built** (Claude Code chats): the launch's `reuse` mode checks the
  run's campaign, the chat's registration, its workspace label, the pane's
  single agent and its pid, the directory, and the recorded session in the
  chat's own spool, then binds the chat to the new run. The ownership guard
  hands the new run that one pane (`owned::adopt_pane`), not the rest of
  the workspace. Codex chats aren't reused yet.

### 3.10 Viewer

Reads the engine schema and the impulsor tables, never drives a run. It has
an overview tab of all runs and one tab per run, with a lane per chat, open
windows with countdowns, repeat counters and notes. It replays finished runs
from the same data. It ships as `impulsor view`, in C++ with FTXUI. Its only contract is the
schema and its version.

**As built** (`impulsor.viewer`, C7). The owner chose FTXUI in C++ (handoff
open decision 7). FTXUI 7.0.3 is vendored under `vendor/ftxui/`.
- **`impulsor view`** opens the overview of runs, newest first, with
  scenario, campaign, and outcome or engine status. Enter opens a run.
- **A run view** has one lane for the run and one per chat. Each step and
  note sits in its lane, summarized from the same export a grader reads.
  The step the run waits on is shown with its window: "opens in" or
  "closes in".
- **Replay:** Left and Right step through the history, and End returns to
  live. The screen redraws every second and rereads the database, so
  other processes' runs show as they happen.
- **`impulsor view [run] --once [--width W] [--height H]`** prints one
  screen, for scripts and tests.
- **Not built yet:**
  - the herdr viewer pane (C8);
  - repeat counters;
  - the full-screen loop under test (the drawing it uses is tested).

### 3.11 CLI

`impulsor` is the engine CLI with impulsor's activities, bundles and
commands added. The commands and what each does are in [the CLI](cli.md).

**Impulsor's tables** (`impulsor.store`) are their own migration series
in the engine's file (`_impulsor_migrations`, engine ADR-0005). They
hold runs by campaign and scenario with their outcomes, which
`impulsor.precondition` reads (R22). They also hold chat bindings, which
`impulsor.launch` writes, and fixture locks and notes. Each run also
keeps its fixture (migration 0002), so `doctor` knows the fixtures after
their campaign's locks are gone; runs recorded before 0002 have none.

### 3.12 Packaging

One binary, `impulsor`, with the engine, the activities and the Lua library
embedded. It isn't a herdr plugin: herdr is only the terminal backend in
use today (owner decision, 2026-12-01;
[ADR 0005](adr/0005-one-binary-released-as-archives.md)). It's released as tarballs for macOS
and Linux (`amd64`/`arm64`) with `checksums.txt`.

- **`scripts/release.sh [tag]`** (`make release`) builds the `dist` preset
  and writes `dist/impulsor_<version>_<os>_<arch>.tar.gz` and its
  line in `dist/checksums.txt`. The version comes from `project(VERSION)`
  in CMakeLists.txt, and a given tag must be `v<version>`. The archive
  holds `bin/impulsor`, the licence, the README and the generic session
  scenarios (`scenarios/session/`: launch, send and capture, for a tool
  that supervises sessions). Builds with the local backend also carry the
  libghostty-vt notices in `licenses/libghostty-vt/`. The script runs the
  staged binary before it writes the archive.
- **The C++ runtime.** On Linux the `dist` preset links libc++, libc++abi
  and libunwind statically. On macOS that crashes: CoreFoundation loads
  the system's libc++, and two copies free each other's objects. So the
  macOS archive ships LLVM's three dylibs in `lib/`, reached through
  `@executable_path/../lib`, re-signed ad hoc. The binary needs no LLVM
  installed.
- **`impulsor setup`** links `impulsor` into `$XDG_BIN_HOME` or
  `~/.local/bin`, and creates the data folder. It never replaces a file or
  link it didn't make. Every command's default database, when no
  `--database` is given, is `$IMPULSOR_DATABASE`, or else `impulsor.db` in
  `$XDG_DATA_HOME/impulsor` or `~/.local/share/impulsor` once
  setup has made that folder, or else `impulsor.db` in the working
  directory. A data folder made before the rename to impulsor
  (`planar-impulsor`) is still used when it is the only one. A run keeps its chats' settings files and spools in `claude/`
  and the settings backups in `backups/` beside the database, named by
  absolute paths, since each chat starts in its fixture.
- **Not built:** Linux and amd64 archives, which need those machines
  (release CI was removed with GitHub Actions). Publishing releases and
  making the repository public wait on the owner; they are open questions
  of the owning product
  ([products/impulsor/open-questions.md](https://github.com/locusipse/products/blob/main/impulsor/open-questions.md)).

### 3.13 Campaign setup and teardown

A campaign has steps around its chats that change the machine rather than
talk to an agent. In T-071: rebuild the fixture from its snapshot and verify
its digests, add the trust entry and disable the installed plugin; and at
the end, quit the chats and confirm they are gone, close their workspaces,
re-enable the plugin, remove the trust entry and archive the fixture, in
that order.

These are **ordinary scenarios**, not a lifecycle built into the engine or
the library: `t071/setup.lua` runs first, `t071/teardown.lua` last, and the
others reach them through `precondition` like any other run (the probe
requires setup). The reasons:

- teardown belongs to the campaign, after every run has ended, not to one
  run;
- a run that stops must leave its chats for a human (R8), so teardown can
  never be a `finally` that runs on a stop. The operator starts the
  teardown run when ready;
- each change to the host is then a recorded activity with what it saw
  before and after, so setup and teardown get evidence and replay for free.

They use three narrow activities under the `impulsor.machine` capability,
not a general shell command, so a scenario's reach stays reviewable:

| Activity | What it does | What it refuses |
|---|---|---|
| `impulsor.fixture` | `restore`: copies a snapshot to the fixture byte for byte (links and `.git` included), then compares the copy with the snapshot and checks a digest listing (`<sha256>  <path>` lines). `archive`: moves the fixture to a new folder; across file systems it copies, compares, and only then removes. | Any folder but the run's locked fixture (it takes no path for it). An existing fixture or archive folder: nothing is overwritten. Archiving while an agent (`codex` or `claude`) works in the fixture, or a process descended from one. Other processes there are recorded, not waited for: Codex's shared app-server runs tool helpers (`node_repl`) in a chat's folder, and they outlive the chat (seen live, 2026-12-01). Moving the folder keeps their working directory valid. |
| `impulsor.host_config` | Trusts or untrusts the fixture in Codex's `config.toml` or Claude Code's `~/.claude.json`, or switches one Codex plugin. Before the campaign's first change to a file it copies the original to `backups/<campaign>/` in the data folder; `restore` later puts the fixture's trust and every plugin switch back as that copy has them, so a plugin that was off before the campaign stays off. | Trusting another folder. A plugin the config doesn't name. A trust table for the fixture it didn't write. |
| `impulsor.release` | Checks every other run of the campaign has ended, closes each of their workspaces, waits for the agents' processes to exit, then releases the campaign (chats and fixture lock, as `impulsor release` does). | Starting while any run of the campaign is still going. Closing a workspace whose label isn't `impulsor-<run>` any more, because herdr reuses IDs. Signalling a process: if an agent outlives its terminal, the step stops with `needs_session` and the campaign stays registered. |

Codex's config is edited as text, one table at a time, so the rest of the
file stays byte for byte; Claude Code rewrites `~/.claude.json` itself, so
it is parsed and written back whole. Every edit replaces the file
atomically, and only when the text changes.

`impulsor campaign <folder>` runs a campaign folder's `campaign.json`
(`{"runs": ["setup", "probe", "a", "b", "cd"], "teardown": "teardown"}`)
in order and stops at the first run that doesn't complete, leaving its
chats open; `--from b` starts later, after a fix; `--teardown` runs the
teardown alone.

A headless sibling (`codex exec`, T-071's K7) belongs to the same campaign,
but impulsor doesn't drive it: it launches no headless run (see the
[spec](spec.md#open-questions), open question 9).

## 4. Risks

- **herdr churn:** pin a minimum version and keep the backend thin.
- **Host log churn:** pin reader versions and keep contract tests on
  recorded files.
- **Screen fragility:** use the screen only for prechecks and the approval
  fallback.
- **Timing under load:** record the load, and keep windows realistic.
- **Fixture privacy:** recorded rollouts contain real conversation content.
  Redact them before the repository goes public.

## 5. Target: the terminal library

Status (2026-12-07): step 1 is built and step 2 is in progress. The owner decided that impulsor
becomes a library for terminal programs and a single-session CLI, owns its
terminal layer and stops depending on centurion-engine
([ADR 0007](adr/0007-impulsor-owns-its-terminal-layer.md),
[ADR 0008](adr/0008-library-and-single-session-cli.md)). The behaviour it
will have is in the [spec](spec.md#direction). This section is the
construction plan; the order of the steps and where each stands are kept in
the product's PRD
([products/impulsor/prd.md](https://github.com/locusipse/products/blob/main/impulsor/prd.md)).

```mermaid
flowchart LR
    subgraph centurion["centurion"]
        wf["workflows: scenarios, campaigns, headless agent calls"]
        cap["session capability"]
    end
    subgraph impulsor["impulsor"]
        cli["impulsor CLI, one session: run, record, replay, events, inspect"]
        lib["impulsor library: session on a pseudo-terminal, recorder, events, host and process readers"]
    end
    wf --> cap
    cap -->|"links"| lib
    cli --> lib
    lib --> vt["libghostty-vt: emulation"]
    lib --> prog["terminal program: Claude Code, Codex, other CLI tools"]
    lib --> files["host session files and process table"]
```

### 5.1 The split

The five steps and the target are the owner's decision; how each part of
today's code maps onto them below is this document's plan, open to change
as the steps are built. What the code measured on 2026-12-07 (about 14,600
lines of C++) becomes:

| Today | Size | Uses the engine | In the target |
|---|---|---|---|
| `backend/`: the `terminal` interface, the `owned` guard, the fake, herdr ([3.3](#33-terminal-backend-herdr)) | 2.2k lines | no | **In the library (`ENGINE_FREE`).** Stays as it is until step 5, which removes herdr. The pseudo-terminal implementation with libghostty-vt, the recorder and the events (step 2) go in a new `session` domain (`src/session/`) beside it, behind a session interface that also adapts `backend::terminal` ([ADR 0009](adr/0009-session-interface-and-local-backend.md)). |
| `host/`: the Claude Code, Codex and machine readers ([3.4](#34-host-readers)) | 4.6k lines | no (the 2 files that used the engine's crypto use `impulsor.digest`) | **In the library (`ENGINE_FREE`).** |
| `activities/`: launch, send, await_turn, capture, the campaign steps ([3.2](#32-activities)) | 6.8k lines | engine activities | **Recut:** the work is `impulsor.driver`, in the library; the engine activities wrap it and stay with the engine-backed CLI until step 5. |
| `scenario/`, `store/`, `evidence/`, `viewer/`, `cmds/`, with the Lua library and scenarios ([3.1](#31-scenarios-lua), [3.6](#36-evidence), [3.10](#310-viewer), [3.11](#311-cli)) | about 6k lines | orchestration bound to the engine | **Moves to Centurion:** running scenarios and campaigns becomes Centurion workflows (step 4). `cmds/` is **recut** into the single-session CLI. The engine-bound rest goes with the engine (step 5). |

### 5.2 Construction plan

Each step keeps the tests green.

1. **Extract the library behind a clear interface.** Built. The library
   holds `backend/`, `host/` and the work of `activities/`, and uses no
   engine type. The CLI stays on the engine meanwhile, on top of the
   library. The modules are marked `ENGINE_FREE` in CMake. The
   [consumer entry](toolchain.md#building-the-session-library-in-a-consumer)
   exposes the local session modules through `impulsor::session_library`.
   How Centurion pins Impulsor is left to step 3 ([5.3](#53-open)).

   | Module | Directory | Holds |
   |---|---|---|
   | `impulsor.digest` | `src/libs/digest/` | A local SHA-256 ([3.4](#34-host-readers)). |
   | `impulsor.backend` | `src/backend/` | The `terminal` interface, the `owned` guard and the fake ([3.3](#33-terminal-backend-herdr)). |
   | `impulsor.backend.herdr` | `src/backend/herdr/` | The herdr backend. |
   | `impulsor.session` | `src/session/` | The session interface, `host`, and `terminal_host`, which adapts a `backend::terminal` behind it ([3.3](#33-terminal-backend-herdr)). Step 2. |
   | `impulsor.session.vt` | `src/session/vt/` | The libghostty-vt wrapper: a byte stream in, a screen and a cursor out. Step 2, macOS first (`IMPULSOR_VT`). |
   | `impulsor.session.pty` | `src/session/pty/` | The pseudo-terminal layer: a program on a pty, started in its own session, fed, resized, signalled and reaped with its exit status. Step 2, macOS first (`IMPULSOR_VT`). Its tests start `impulsor_session_probe` (`src/tools/session_probe/`), a scripted program that is not installed. |
   | `impulsor.session.local` | `src/session/local/` | The local host: `session::host` over the pty and vt layers. One I/O thread drains every session into its emulation, writes back the terminal's replies, keeps the event log and calls the sinks; a session is `shell -c command` (a group's first one is a plain shell); status is derived from the foreground process and the quiet window and is never `blocked`. Step 2, macOS first (`IMPULSOR_VT`). Its tests start the probe. |
   | `impulsor.session.recording` | `src/session/recording/` | Asciicast v3 writer and replay through libghostty-vt. Step 2, macOS first (`IMPULSOR_VT`). |
   | `impulsor.host.codex`, `.claude`, `.machine` | `src/host/` | The host and machine readers ([3.4](#34-host-readers)). |
   | `impulsor.driver` | `src/driver/` | The eight operations behind `driver::start` ([3.2](#32-activities)). |
   | `impulsor.activities` | `src/activities/` | On top, and engine-bound: the registration, contracts, adapter and the activities that touch only the engine's records. Not in the library. |

   **The `ENGINE_FREE` rule.** `impulsor_add_module(... ENGINE_FREE)` marks a
   module as part of the library. At configure time
   `impulsor_check_architecture()` (`cmake/architecture.cmake`) fails if such
   a module, or its colocated tests, link centurion-engine directly or
   transitively (aliases resolved), if it links a registered module that is
   not `ENGINE_FREE`, or if a `.cppm`, `.cpp` or `.t.cpp` file beside its
   `CMakeLists.txt` imports, includes or names `centurion`. Vendored
   third-party targets (glaze, zstd, Catch2) are not first-party and pass.
   Configure prints `Architecture: N engine-free targets checked`.

   The driver's interface is JSON in and JSON out, as the activities'
   contracts are, and it keeps herdr's wording (`backend_name_` defaults to
   `herdr`, the herdr status spellings). It is not the final session API:
   the typed session interface, the neutral wording and the pseudo-terminal
   session come in steps 2 and 3 ([5.3](#53-open)).
2. **Add the libghostty-vt backend beside herdr.** impulsor's pseudo-terminal
   layer starts and supervises the program, feeds its output to
   libghostty-vt, records the session and emits events. The existing
   scenarios run against both backends until they agree.

   A local caller can provide the command line for the shell or an absolute
   executable with an argument vector. A direct launch passes each argument
   to the executable without shell interpretation. The herdr adapter only
   supports the command-line form.

   An opt-in direct launch redirects stdout to a separate pipe. The I/O
   thread drains it alongside the PTY and buffers it up to the requested
   limit. Stdout bypasses emulation, terminal events and the recorder.
   The caller takes the capture only after the child is reaped and the pipe
   reaches EOF. Overflow or a writer that outlives the drain deadline makes
   the capture unavailable. After reaping the leader, the host closes its
   pipe reader when the deadline expires. A descendant can still be running
   at that point. Terminal output through the PTY is unchanged for sessions
   without this option.

   A local caller opts in to recording by passing a path when it spawns a
   session. The [asciicast v3](https://docs.asciinema.org/manual/asciicast/v3/)
   stream carries timed terminal output, resizes, exit status and Impulsor
   events. The custom `p` event carries Impulsor's event kind and data as JSON
   inside the asciicast string payload. Output preserves valid UTF-8 across
   pseudo-terminal reads and replaces malformed byte sequences. Replay reads
   output and resizes into a fresh emulator and returns its screen at the end
   or at a requested elapsed time.

   Callers can open an empty group and supply the child environment
   explicitly. Impulsor sets `TERM` in both environment modes. Callers can
   switch off the emulator's automatic query replies before the child runs.

   A guarded recording applies its policy before any terminal data is
   encoded or written. It defaults to omitting all terminal output.
   Callers can enable a bounded exact-byte matcher that retains incomplete
   matches across PTY reads and replaces matches and final partial literals
   with `[redacted]`. It handles matching bytes as supplied. Escaped,
   reformatted, or unknown sensitive data requires an appropriate caller
   policy. Guarded casts keep resize, exit, and empty status markers.
   Their byte budget includes the header, the escaped event lines, and
   line endings. A failed budget check writes no part of the next line,
   latches an error, and leaves only the already-filtered prefix. The
   live screen and private captured stdout remain available to the
   caller for its own checks.
3. **Build the session capability in centurion on the library.** It is
   implemented in centurion and links the impulsor library; centurion
   becomes a consumer of impulsor. That change is centurion's.
4. **Move scenario running to Centurion workflows.** Scenarios and
   campaigns run as Centurion workflows over the session capability.
5. **Remove the engine from impulsor, then herdr.** The CLI becomes the
   engine-free single-session CLI; the engine submodule, the engine
   activities and the orchestration code go, then the herdr backend.

### 5.3 Open

[ADR 0009](adr/0009-session-interface-and-local-backend.md) settles, for
step 2, the first platform (macOS), the session interface, asciicast v3 as
the recording format and how libghostty-vt is built (Zig 0.17.1). Not
decided, and not built until it is:

- whether a session may be sent input that answers an approval or
  permission prompt ([ADR 0002](adr/0002-safety-rules.md) says impulsor
  never answers one, and holds);
- which platforms follow macOS;
- how centurion pins impulsor (a submodule like the engine, or a package);
- the list of events beyond the one proposed in the 2026-12-06 inbox item
  (libghostty-vt's OSC 7501 program-status reports are a candidate), replay
  by snapshot (the snapshot format is outside libghostty-vt's 1.0
  interface), and structured output as the main channel for headless calls;
- how a recorded terminal session fits Centurion's effect log and replay
  (centurion's proposed ADR-0060), and the grant for sending input.
