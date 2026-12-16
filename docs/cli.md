# The CLI

The `impulsor` commands, the outcomes a run ends with and their exit codes,
and the evidence export a grader reads. This is the part of impulsor's
behaviour that a script, CI job or grader depends on. The commands are
implemented in
[src/cmds/impulsor/application.cppm](../src/cmds/impulsor/application.cppm).

## Commands

| Command | Purpose |
|---|---|
| `impulsor version [--json]` | the versions this binary was built from, and its capabilities |
| `impulsor run <scenario>` | runs one scenario and exits with its outcome's code |
| `impulsor campaign <folder>` | runs a campaign's scenarios in order, or its teardown |
| `impulsor doctor` | checks the engine database, impulsor's tables, the terminal backend, Codex's sessions folder and the processes left in the runs' fixtures |
| `impulsor release <campaign>` | unregisters a campaign's chats and unlocks its fixtures |
| `impulsor note <run> <text>` | adds an operator note to a run |
| `impulsor export <run>` | writes the grader JSONL |
| `impulsor grade <export>` | checks an export from the file alone |
| `impulsor view [run]` | live view or replay |
| `impulsor setup` | links `impulsor` onto `PATH` and creates its data folder |
| `impulsor claude-settings`, `impulsor claude-hook` | print a test-only Claude Code settings file whose hooks append to a spool; the hook those settings run |

`--database FILE`, before the command, names the engine's database file.

- **`impulsor version [--json]`** prints the release version, the engine's,
  the scenario surface (`lua-5.5-v5`), the Codex version the reader was
  checked against, and the **capabilities**: stable names a tool that
  drives sessions through impulsor checks before it relies on a build
  (`chats-outlive-runs`, `reuse-chat`, `capture-input-ready`,
  `session-scenarios`, `claude-trust-dialog`; each is described in
  `application.cppm`). `--json` prints one object with `impulsor`,
  `engine`, `scenarios`, `capabilities` and, when found, `session_scenarios`:
  the build's `scenarios/session/` folder, beside the binary's real path in
  a release archive (`bin/../scenarios/session`) or in the checkout of a
  build tree (`build/<preset>/bin/../../../scenarios/session`). A release that adds a
  capability raises the minor version (0.2.0 added these five), and a name
  is never reused for another meaning.
- **`impulsor run <scenario.lua> [--config F] [--set NAME=VALUE,...]
  [--name N] [--backend herdr|local] [--attempts 1000] [--deadline-minutes 360]`** runs a
  scenario. It reads `config.json` beside the scenario unless `--config`
  names another, and fills `${NAME}` from `--set`, then the environment.
  It locks the fixture for the campaign: a fixture held by another
  campaign exits 3. It then starts the composed source as a script run
  with that budget, with the activities over herdr and
  Codex's sessions. It records the run in impulsor's tables, waits for it,
  and exits with its outcome's code. It doesn't follow the run live yet,
  and it doesn't install a bundle: the run's frozen source is the composed
  script.
  With `--backend local`, a build with libghostty-vt runs the scenario
  through its own pseudo-terminal. Pass `--database NEW_PATH` before `run`
  to give the isolated run a new database file distinct from the configured
  default database, which holds the fixture lock. For a fixture shared with a
  herdr campaign, set the local run's `IMPULSOR_DATABASE` to the database that
  campaign uses.
  Local sessions close before the fixture unlocks when the command ends. The
  run cannot reuse sessions, resume an earlier run, or perform campaign setup
  or teardown.
  If a crash leaves the fixture locked, a subsequent attempt reports the
  lock owner and registry path. After confirming the previous process is
  gone, use `impulsor --database REGISTRY release OWNER` to clear the lock.
- **`impulsor doctor [--backend herdr|local]`** checks:
  - that the engine's database opens and serves `lua-5.5-v5`;
  - impulsor's tables and the chats still registered;
  - the terminal backend's version and protocol, using herdr by default;
  - that Codex's sessions folder exists;
  - the processes still working in each fixture a run of this database
    used, plus any folders named with `--fixture DIR,DIR`. A registered
    chat's agent is expected there. Anything else is a warning, not a
    failure: an agent no chat registered, or a helper such as the
    `node_repl` processes the shared Codex app-server starts in a chat's
    folder and keeps after the chat exits. impulsor never signals them.

  Claude and the toolchain aren't checked yet.
- **`impulsor campaign <folder> [--from RUN] [--teardown]`** runs the
  folder's `campaign.json` in order through `impulsor run`, with the same
  `--set`, `--attempts` and `--deadline-minutes`, and stops at the first
  run that doesn't complete, with its exit code. `--teardown` runs the
  teardown alone
  ([Running a campaign](guides/campaigns.md)).
  Campaigns use herdr.
- **`impulsor release <campaign>`** unregisters the campaign's chats and
  unlocks its fixtures. It closes no panes; the `impulsor.release`
  activity a teardown runs closes them first.
- **`impulsor note <run> <text> [--ref SEQ] [--author operator|human]`** and
  **`impulsor export`**: operator notes, which a run's evidence records beside the scripted steps, and
  [the evidence export](#the-evidence-export) below.
- **`impulsor view [run] [--once]`** shows the runs, or one run's lanes,
  live (`q` quits); `--once` prints one screen
  ([src/viewer/viewer.cppm](../src/viewer/viewer.cppm)).
- **Not built yet:** the engine's own commands (those of
  `centurion-workflow`, the engine's CLI) under `impulsor`.

## Outcomes and exit codes

A run ends with one outcome. The CLI maps outcomes to exit codes. A scenario stops through the `stop` activity or the run's
own limits ([Scenario API](scenario-api.md)).

| Outcome | Exit | Meaning |
|---|---:|---|
| `completed` | 0 | the scenario finished and every expectation held |
| `driver_error` | 2 | backend or host failure: no confirmation, a timeout, herdr unreachable |
| `needs_session` | 3 | unexpected state, a failed expectation, a missed window, an exhausted repeat, a failed precheck or precondition, an isolation or host identity mismatch, an aborted turn |
| `blocked` | 4 | an approval or question is pending; never answered |
| `crash` | 5 | the runner or the engine failed unexpectedly |
| `nondeterministic` | 6 | the scenario diverged from its own history on replay |

## The evidence export

The engine's history is the record of a run.
`impulsor export <run>` turns a run's history into one JSONL file for
graders, with this envelope:

```json
{"seq": 42, "t": "2026-11-29T19:04:05.123Z", "run": "…", "chat": "A",
 "author": "host:codex", "kind": "turn_ended", "step": "A1", "refs": [38],
 "data": {"turn": 3, "end_type": "task_complete", "kind": "pre-yield"}}
```

- `author`: `engine`, `scenario`, `backend:herdr`, `backend:local`, `host:codex`,
  `host:claude`, `operator` or `human`. Observations are kept apart from
  notes.
- Every decision appears: a window's `not_before` and `deadline`, the send,
  the turn it opened, how it ended, every reply-driven branch, and the
  stop with its reason and screen capture.
- Grading needs only the export. Replay needs only the history
  (`centurion-workflow run replay`).
- The export's header names the bundle and its frozen source hash, the
  engine and activity contract versions, the host and herdr versions and the
  send method, so grading never relies on a version written down by hand.
- Threads of chats declared with `grade = false` (probes), and their
  descendants, are marked as excluded from grading.
- Account fields (`creator_account_id`, `creator_user_id`, the account lines
  of `/status`) are never recorded.

**Format** (`impulsor.evidence`): `impulsor export <run> [--out F]`
writes the JSONL. The header (`"kind": "header"`, format 1) names:
- the scenario, campaign, outcome and engine failure;
- the definition's name, version, source SHA-256 and engine version;
- the library's SHA-256;
- the engine release and the activity contract version;
- the host identity from the first send;
- the backend from the first launch;
- the send method;
- the excluded threads: those of chats launched with `grade = false`, and
  their subagents and descendants as their turns saw them.

Every engine event follows in the envelope. A impulsor activity's
completion or failure becomes one line:

| Activity | `kind` | `author` |
|---|---|---|
| launch | `chat_launched` | `backend:herdr` or `backend:local` |
| send | `sent` | `backend:herdr` or `backend:local` |
| await_turn | `turn_ended` | `host:codex` or `host:claude`, the run's host |
| await_quiet | `quiet` | `host:codex` or `host:claude` |
| capture | `captured` | `backend:herdr` or `backend:local` |
| precondition | `precondition` | `scenario` |
| decide | `decision` | `scenario` |
| stop | `stop` | `scenario` |

Its `data` is the recorded input, result and error, and `refs` holds the
scheduling event's `seq`. Other events are `author: engine` with their
payload. Lines of an ungraded chat carry `"excluded": true`. Notes come
last, with `seq: null`. Turn starts and ends aren't split out of the send
and await results yet.

**Reference grader**: `impulsor grade <export.jsonl> [--verbose]` reads
the export file and nothing else. It checks:
- every send: inside its window, and confirmed by a turn the host started
  no earlier than the send;
- every wait: for the turn its send opened, ending with a known kind (`dispatched` included);
- every repeat: only after a `still-running` turn;
- every decision whose rule it knows, recomputed from the recorded reply.
  It knows the sign-off rule of step B4 in `scenarios/t071/b.lua` and the
  probe's home-path rule, with
  its own copies of the library's `normalize` and `contains_path`;
- the outcome: the history's own (the stop's, or `completed`) must be the
  header's.

It exits 0 when everything agrees, 1 when a check fails, and 2 for a file
that isn't an export. On the live `t071` campaign of 2026-12-01, all four
exports agreed (80 checks).

