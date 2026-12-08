# Spec

What impulsor does: the behaviour it promises, its requirements R1 to R24
and the test that checks each one. How it is built is in
[architecture](architecture.md), why a choice was made in the
[ADRs](adr/README.md). Why impulsor exists and for whom is in its owning
product's PRD, in the private products repository
([products/impulsor/prd.md](https://github.com/locusipse/products/blob/main/impulsor/prd.md)).

## Direction

Status (2026-12-08): steps 1 and 2 are built: the library behind the
session interface, with herdr and the local pseudo-terminal plus
libghostty-vt backend ([ADR 0009](adr/0009-session-interface-and-local-backend.md)).
Live parity between the backends is not yet shown. Centurion's session
capability links the library (step 3). The owner decided on 2026-12-07
what impulsor becomes ([ADR 0007](adr/0007-impulsor-owns-its-terminal-layer.md),
[ADR 0008](adr/0008-library-and-single-session-cli.md)):

- **A library for terminal programs.** It starts a program in a virtual
  terminal (its own pseudo-terminal layer, with libghostty-vt for
  emulation), watches it, sends it input, stops it, records and replays
  the session, emits events, and reads the hosts and processes (the Claude
  Code and Codex readers, the machine reader). herdr goes.
- **A single-session CLI without the engine:** run a program in the
  virtual terminal, record it, replay it, watch its events, inspect a
  process.
- **No centurion-engine.** impulsor runs no orchestration. Scenarios and
  campaigns become Centurion workflows, and Centurion's headless agent
  calls run through a Centurion capability that links the library.

The refactor goes in five steps
([architecture 5](architecture.md#5-target-the-terminal-library)). The
requirements below describe the default herdr scenario runner. On macOS,
`run --backend local` also runs a fresh scenario with the local library and
closes its sessions when the command exits. The execution database is new
for each local run. Fixture locking uses the configured default database,
shared with herdr runs using that database. See the
[CLI contract](cli.md#commands) for local run limits.

The local session library can start a shell command or launch an absolute
executable with exact arguments. Both inherit the process environment by
default. Callers can supply an explicit child environment, suppress automatic
terminal replies, and open a group that starts no shell. Environment
replacement still sets `TERM=xterm-256color`. The child uses the caller's
process permissions.

A caller supplies a new file path at spawn to record the session in
asciicast v3. The default cast contains terminal output, resize and exit
information, and session events. Casts omit input. An optional recording
policy sets an encoded byte limit and drops terminal output by default.
With explicitly enabled literal redaction, it replaces matching byte spans
across reads and omits titles, terminal queries and matched watch patterns.
Applications must decide what output is safe to retain before enabling it.
A recording reports a failure through recording status when an event would
exceed its limit. Replay applies the stored output and resizes to a fresh terminal
emulator and returns its screen. See [ADR 0009](adr/0009-session-interface-and-local-backend.md).

A direct local session can opt into a bounded stdout capture. The capture
preserves stdout bytes in memory while stderr and terminal input use the
pseudo-terminal. Screens, terminal events and recordings omit the captured
stdout. A caller can take the bytes once after the child exits and closes
stdout. A limit breach or incomplete pipe produces a failure state without
returning partial output as a result.

## What impulsor does

impulsor runs scenarios against the real interactive apps of coding agents,
the Codex TUI and Claude Code, each chat in its own terminal pane (herdr
today). A scenario is a Lua script: what to send, when, under which
conditions, and when to stop ([scenario API](scenario-api.md)).

- **It drives the interactive app.** It launches no headless run
  (`codex exec`, `claude -p`); a campaign step that needs one is not
  impulsor's (open question 9).
- **It takes timing from the host.** Turn starts and ends, subagents,
  questions and approvals come from the host's own session logs and hooks;
  the screen is a fallback, and a screen-only finding says so (R3, R10,
  R11).
- **It never answers an approval.** A pending approval or question stops the
  run as `blocked`, and nothing is typed into that chat (R7, R16).
- **It stops with a named outcome and leaves the chats running** for a
  person to inspect. A stop belongs to one run (R8, R9). The outcomes and
  their exit codes are in [the CLI](cli.md#outcomes-and-exit-codes).
- **It records everything as evidence.** A run's engine history is its
  record; `impulsor export` turns it into JSONL that a grader reads without
  reading driver code, and every run replays from it (R14, R17). It does not
  judge output quality: graders judge from the export.
- **It runs several runs at once**, each with its own identity, folder and
  terminal workspace, and touches only what its runs created (R9, R13).
- **Operator notes** are kept apart from observations and never steer a run
  (R15).

### Documents of the spec

This file is the anchor. Each of these holds the detail of one area:

- [The scenario API](scenario-api.md): the Lua library a scenario uses.
- [The CLI](cli.md): the `impulsor` commands, the outcomes and exit codes,
  and the export format a grader reads.
- [The session scenarios](../scenarios/session/README.md): the generic
  launch, send and capture scenarios shipped in the release archive.

## Requirements and acceptance tests

Status: draft v2, checked against the finished T-071 run 1,
gate reviews 10 to 14 and the operator brief through addendum 17. The validation report is
kept privately with the Planar project
(`scratch/herdr-prompter-validation.md`, written under this project's former
name). With impulsor built on centurion-engine, the observation
requirements (R1 to R4, R6, R10 to R12, R18 to R21) are implemented in the
impulsor activities and host readers, and the campaign requirements (R13,
R22, R23) in the activities and impulsor's tables; R5, R14 and R17 rely on
the engine's history and replay.

Each requirement gets at least one test. Where possible, tests run on
**recorded host files** (real rollouts from prototype runs, reduced to their
structure, or synthetic ones built to trigger the case) with no live agents.
"Run 1" below is the driver-run T-071 attempt of 2026-11-29.

### Correctness of observation

**R1. Turn identity.** The engine waits on the turn opened by its own send,
identified by its `turn_id`, not on the newest turn. A message delivered
while a turn is running is folded into that turn and opens none; the send
reports it as `steered`, which is neither a confirmed send nor a
`driver_error`.
*Test:* a rollout where the parent opens another turn after the sent turn:
the step is classified from its own turn and the extra one is logged as
unsolicited. A hand-typed rollout with two messages folded into a running
turn gives `steered`.
*Note:* not observed on Codex 0.172.0. In run 1 every one of 15 driven
parent turns was opened by the driver, and no parent turn in 63 rollouts was
started by a subagent; a subagent finishing between turns records an item in
the parent's file and opens no turn. Kept as a guard.

**R2. Binding and attribution.** Each chat binds to exactly one host thread.
The `/status` session ID is cross-checked against cwd and the thread's
creation time (its UUIDv7 time), which must fall between launch and ready.
Codex records no pid, so the pid is checked through the backend, not the
host log, and binding completes at the first send, when the rollout appears.
A run claims only threads bound to its own chats or reachable from them
through `parent_thread_id` at **any depth**. Threads of chats declared
`grade = false` (probes) are marked excluded from grading.
*Test:* the run-1 C and D pair (same cwd, created 13.7 s apart, both open):
each binds only its own thread. A `/status` read that fails is retried with
a bound; a probe whose read never succeeds fails its precheck with no thread.
The tabbed Codex status view has a fixture that checks the Configuration
and Session tabs, the identity fields, and closing the view before a task
can be sent.

**R3. Approval and question detection without false triggers.** Host
signals are preferred over backend status, and backend status over screen
text. A screen-only match is labelled as such. For a Codex TUI attached to
the shared daemon, herdr's status counts as screen evidence. A host
question record (`request_user_input*` and an item with `questions`) raises
`question_pending` and stops the run with `blocked`. Waiting activities
record their negative checks (count and last screen hash).
*Test:* a reply that quotes overlay text ("Yes, just this once") while no
approval is pending. Either it does not stop the run, or it stops with
`evidence: screen` and the screen capture attached. A real overlay always
stops with `blocked`. A rollout with a question record stops with
`blocked` and `evidence: host`.

**R4. Incremental reading.** Readers tail files with stored offsets and an
index by thread. They never re-scan the sessions folder or re-read whole
files on each poll. They read compressed `.jsonl.zst` rollouts as well as
plain ones, prefer the parent's `SubAgentActivity` items to scanning child
files, and treat a file that disappears as unknown rather than crashing.
*Test:* a synthetic sessions folder at the observed scale (about 4,600
files and 1.6 GB, 98% `.zst`). Steady-state reads touch only the bound
files and new files; a benchmark sets the budget. A bound file deleted
mid-wait gives unknown, then a bounded failure.

**R5. Reply-driven branches are explicit.** Any path chosen from reply text
is declared in the scenario with `decide`, which records the deciding values
(for example the matched strings) as a `decision` event. Rules that Lua
patterns can't express directly are written with frontier patterns or
library helpers (`normalize`), and tested against the brief's model-free
cases.
*Test:* the T-071 B4 sign-off rule of addendum 17 on its 18 model-free
reply shapes plus run 1's B4 reply. When it matches, "Sign off" is sent;
when it does not, the decision is logged and the scenario goes on to B5.

**R6. Times are times.** All host timestamps are parsed, and comparisons
never use strings. Records within a file are ordered by `ordinal`, because
timestamps tie (one record in eleven shares its millisecond with the
previous one). Epoch seconds, epoch milliseconds and `{secs, nanos}`
durations are parsed as well as ISO strings. File names and day folders are
local time.
*Test:* the run-1 probe rollout (every real form, with ties) plus synthetic
fixtures with mixed fractional-second precision and offsets (`Z` and
`+00:00`). The ordering is correct.

**R18. Classification scope.** A turn is classified against a declared
scope: the chat's own subagents, plus another chat's when the scenario says
so (T-071: D against C's orchestrator).
*Test:* D's turns classified against C's subagents. A new turn of C's
orchestrator starting inside D's turn does not end D's repeats early.

**R19. Aborted turns.** An aborted parent turn is never `pre-yield`; it stops
the run with `needs_session`. The leading zero-length `task_complete` and
`turn_aborted` pair that some child rollouts begin with is ignored.
*Test:* a rollout whose sent turn ends `turn_aborted`; the run-1-era child
rollouts that begin with the zero-length pair.

**R20. Record present before deciding.** Every host predicate names the
record it needs, waits for it with a bound, and fails closed: "not written
yet" is unknown, never a pass. For the opening context, the needed record is
the thread's first user message; the developer records before it hold the
skill list, and `session_meta.base_instructions` does not count.
*Test:* chat B's rollout cut after lines 1, 2, 5 and 7 is not ready; after 8
and 20 it is ready. A half-written line is not ready.

**R21. Environment isolation.** Prechecks include host configuration (for
example, `codex plugin list` shows the installed plugin disabled). The
opening context of every thread in scope, at any depth, is checked against
the scenario's `isolation` rules once it is present (R20).
*Test:* run 1's chat B and its six descendants list the installed root and
stop the run; the same files with the root renamed pass.

### Safety

**R7. Never answer approvals.** No text or keys are sent to a chat whose
state is `blocked`, from any code path.
*Test:* an approval appears in the middle of a step, in the middle of a
repeat wait, and at launch. Each ends with `blocked`, and the backend
records no sends after detection. The Codex folder-trust screen also stops
a local launch before it types `/status` or presses Enter.

**R8. Stops leave chats running.** Every outcome other than `completed`
leaves panes and host processes alive.
*Test:* the herdr backend fake shows no close calls after a stop.

**R9. A stop belongs to one run.** A stop in one run does not change any
other active run.
*Test:* two runs on the fake backend, one forced to `blocked`. The other
completes.

### Driving

**R10. Confirmed delivery.** A send counts only when the host shows the new
turn it opened, by `turn_id` and its `task_started` time, within
`send_window`. Otherwise the outcome is `driver_error` (or `steered`, R1).
*Test:* the backend accepts the prompt but the host never shows a turn.

**R11. Window enforcement.** A send never happens outside its window. A
missed window gives `needs_session`, with the window's open and close times
in the evidence. `done` counts as idle. When the backend still reports
`working` after the host recorded the turn's end, the host wins and the
disagreement is recorded.
*Test:* a chat that stays `working` past the end of a `within` window. A
backend that reports `working` at a host `task_complete` (run 1's B4) still
sends inside the window.

**R12. Host identity.** Each chat's host identity record is checked against
`host.require` (for Codex: `source`, `originator` and `cli_version` on
rollout line 1). Codex writes that line only at the first turn, so the check
is part of the first send's result.
*Test:* a rollout with `source: cli` gives `needs_session`.

### Parallel runs and campaigns

**R13. Registry and process rule.** Every running host process belongs to
some registered run. Fixtures are locked per run. Chats stay registered
after their run ends, including after `completed`, until they are released.
Precheck records snapshot the registry and the process set they read.
*Test:* a second run on a locked fixture fails its precheck with a clear
reason. A stray host process not owned by any run fails the precheck. A
completed run's still-running chat does not fail a later run's precheck.

**R22. Preconditions across runs.** A scenario can require that the latest
run of another scenario in the same campaign ended with a given outcome. A
later failing run of that scenario revokes it.
*Test:* A starts only after a passing probe; a probe that passed and then
failed blocks A; B requires A.

**R23. Quiet and release.** A scenario can wait until no subagent in its
scope is running, recording any still running at its timeout. Chats are
released by an explicit step, never implicitly.
*Test:* the run-1 CD rollouts, where D's orchestrator finished 3.6 minutes
after the last turn end: `quiesce` returns only after that.

**R24. Resume safety.** A resume reruns the full precheck (`/status`, the
pid is alive, the process rule) and records the session ruling and the
scenario version it implements.
*Test:* resuming onto a pane whose host process has exited fails the
precheck.

### Evidence

**R14. A grader needs only the export.** For every step, `impulsor export`
shows when the window opened, when the send happened, which turn it opened,
how that turn ended, and why the run continued or stopped. The export names
the bundle, its source hash, the engine and activity contract versions, the
host and herdr versions and the send method. It never contains account
fields (`creator_account_id`, `creator_user_id`, the account lines of
`/status`).
*Test:* a reference grader reads only the export and reproduces each step's
verdict for the T-071 fixtures.

**R16. No unwatched time.** Whenever a run is waiting, it is waiting on a
impulsor activity that watches for `blocked`.
*Test:* an approval appears at random points during a scenario run on the
fake backend, including between steps. Every case ends `blocked` within one
poll interval.

**R17. Runs replay.** Every completed or stopped run replays against its
frozen source without divergence (`centurion-workflow run replay`).
*Test:* replay all T-071 fixture runs. Editing a step's text and replaying
reports `nondeterministic`.

**R15. Notes cannot steer.** Operator notes need the run token and never
change control flow.
*Test:* a note with no token is rejected. A note written during a window
does not change any send time.

### Fixtures

Real fixtures come from run 1's rollouts and driver logs. They hold
conversation text, home paths and account fields, so they are reduced to
their structure (record types, timestamps, ordinals, `turn_id`s, item types
and kinds, line-1 identity fields, and booleans such as "lists the installed
root") before they enter this repository. No real overlay or approval
occurred, so R3's overlay cases and the "ask" path of R5 are synthetic. The
report's section 8 lists the files per requirement.

## Open questions

1. Does the Codex rollout (or the app-server) record a pending approval?
   Run 1 had none, so the absence of a record proves nothing. Settle it
   with a model-free provocation. (A host record for questions does exist.)
2. Can a second app-server client subscribe to the events of a
   TUI-attached thread? That would give structured observation of the real
   surface.
3. Can Claude Code hooks, configured through a test settings file, report
   state into herdr with `pane.report_agent` reliably enough to make
   herdr's `blocked` a host signal?
4. Does T-071 behaviour depend on the TUI itself, or only on being an
   app-server client? This decides whether a protocol backend could cover
   some Codex tests.
5. agent-tty, time-boxed: does the Codex TUI render correctly, does paste
   submit reliably, do sessions survive for hours and a driver crash, and
   is its replay log useful as evidence?
6. Should "expectation failed" be its own outcome, separate from
   `needs_session`?
7. Settled, about how impulsor is built: the engine gaps it depended on
   ([architecture 3.1](architecture.md#31-scenarios-lua)).
8. Can a lease and heartbeat hold an activity for an hour (`await_turn`)?
9. Settled: the headless sibling (K7, `codex exec`) stays outside
   impulsor, which launches no headless run. Campaign setup and teardown
   are ordinary scenarios
   ([architecture 3.13](architecture.md#313-campaign-setup-and-teardown)).
