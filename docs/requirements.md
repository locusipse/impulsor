# Requirements and acceptance tests

Status: draft. The sources so far are the T-071 prototype driver and the
design discussion. With herdr-prompter built on centurion-engine, R1 to R4,
R6, R10 and R11 are implemented in the prompter activities and host readers;
R5, R14 and R17 rely on the engine's history and replay. **Still to do:** check this list against the three gate
reviews of the prototype (`gate-t071-live-10`, `-11` and `-12`), which record
its real failure modes. Some known ones: classifying against the wrong
chat's orchestrator, approval regexes matching ordinary reply text, sends
drifting past their windows, and the allow-list of running chats.

Each requirement gets at least one test. Where possible, tests run on
**recorded host files** (real rollouts from prototype runs, or synthetic
ones built to trigger the case) with no live agents.

## Correctness of observation

**R1. Turn identity.** The engine waits on the turn opened by its own send,
not on the newest turn.
*Test:* a rollout where the parent thread opens another turn by itself after
the sent turn (for example, when a subagent finishes). The step is
classified from its own turn, and the extra turn is logged as unsolicited.
*Note:* inferred from the prototype's `wait_turn`, which takes the last
turn. Whether Codex actually opens such turns is still to be confirmed.

**R2. Binding and attribution.** Each chat binds to exactly one host thread.
A run claims only threads bound to its own chats or reachable from them
through `parent_thread_id`.
*Test:* two runs whose sessions folders hold lookalike threads (same cwd,
overlapping times). Each run binds only its own, and the `/status` session
ID is cross-checked against cwd, start time and pid.

**R3. Approval detection without false triggers.** Host signals are
preferred over backend status, and backend status over screen text. A
screen-only match is labelled as such.
*Test:* a reply that quotes overlay text ("Yes, just this once") while no
approval is pending. Either it does not stop the run, or it stops with
`evidence: screen` and the screen capture attached. A real overlay always
stops with `blocked`.

**R4. Incremental reading.** Readers tail files with stored offsets and an
index by thread. They never re-scan the sessions folder or re-read whole
files on each poll.
*Test:* a sessions folder with thousands of rollouts. Steady-state reads
touch only the bound files and new files; a benchmark sets the budget.

**R5. Reply-driven branches are explicit.** Any path chosen from reply text
is declared in the scenario (`when: reply`) and logged as a `decision` event.
*Test:* the T-071 B4 sign-off branch, both ways (it matches, so B4-answer is
sent; it does not match, so `needs_session`).

**R6. Times are times.** All host timestamps are parsed, and comparisons
never use strings.
*Test:* fixtures with mixed fractional-second precision and offsets (`Z`
and `+00:00`). The ordering is correct.

## Safety

**R7. Never answer approvals.** No text or keys are sent to a chat whose
state is `blocked`, from any code path.
*Test:* an approval appears in the middle of a step, in the middle of a
repeat wait, and at launch. Each ends with `blocked`, and the backend
recorded no sends after detection.

**R8. Stops leave chats running.** Every outcome other than `completed`
leaves panes and host processes alive.
*Test:* the herdr backend fake shows no close calls after a stop.

**R9. A stop belongs to one run.** A stop in one run does not change any
other active run.
*Test:* two runs on the fake backend, one forced to `blocked`. The other
completes.

## Driving

**R10. Confirmed delivery.** A send counts only when the host shows the new
turn it opened within `send_window`. Otherwise the outcome is `driver_error`.
*Test:* the backend accepts the prompt but the host never shows a turn.

**R11. Window enforcement.** A send never happens outside its window. A
missed window gives `needs_session`, with the window's open and close times
in the evidence.
*Test:* a chat that stays `working` past the end of a `within` window.

**R12. Host identity.** The first rollout of every chat is checked against
`host.require`.
*Test:* a rollout with `source: cli` gives `needs_session`.

## Parallel runs

**R13. Registry and process rule.** Every running host process belongs to
some registered run. Fixtures are locked per run.
*Test:* a second run on a locked fixture fails its precheck with a clear
reason. A stray host process not owned by any run fails the precheck.

## Evidence

**R14. A grader needs only the export.** For every step, `prompter export`
shows when the window opened, when the send happened, which turn it opened,
how that turn ended, and why the run continued or stopped.
*Test:* a reference grader reads only the export and reproduces each step's
verdict for the T-071 fixtures.

**R16. No unwatched time.** Whenever a run is waiting, it is waiting on a
prompter activity that watches for `blocked`.
*Test:* an approval appears at random points during a scenario run on the
fake backend, including between steps. Every case ends `blocked` within one
poll interval.

**R17. Runs replay.** Every completed or stopped run replays against its
frozen source without divergence (`centurion-engine run replay`).
*Test:* replay all T-071 fixture runs. Editing a step's text and replaying
reports `nondeterministic`.

**R15. Notes cannot steer.** Operator notes need the run token and never
change control flow.
*Test:* a note with no token is rejected. A note written during a window
does not change any send time.

## Open questions

1. Does the Codex rollout (or the app-server) record a pending approval?
   If it does, R3 can rely on a host signal.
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
7. The engine gaps this design depends on (G1 to G7 in
   `centurion-engine/docs/extraction-plan.md`), above all G1: the safe
   standard-library subset and `json` in the sandbox.
8. Can a lease and heartbeat hold an activity for an hour (`await_turn`)?
