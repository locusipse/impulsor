# Scenario API (Lua)

Status: draft. A scenario is a Lua script run as a centurion-engine workflow.
The impulsor library defined here is concatenated in front of it at bundle
build time. Everything in this API eventually becomes `workflow.activity`
calls, so every effect is recorded and every replay is checked against the
history.

Engine requirement: `lua-5.5-v5`, which provides the safe standard library
subset, `json` and `regex` (engine gaps G1 and G8). The library is
[`lua/impulsor.lua`](../lua/impulsor.lua).

The run input is a JSON string on v5. Read it with the library's
`config()`, which decodes it once. A `null` in it is `json.null`, not `nil`.

## Determinism rules

These are the engine's rules, stated for scenario authors:

- There is no clock. Time comes only from activity results (`sent_at`,
  `ended_at`), and from arithmetic on those values.
- There is no I/O, randomness or environment. Configuration arrives in the
  run input (`workflow.input()`).
- Step IDs are command keys. They must be unique within a run and must not
  depend on anything except the history (for repeats the library derives
  `A3`, `A3-repeat1` and so on).
- Steps in one run run one at a time. Groups that need to proceed
  concurrently are separate runs.

## Configuration (run input)

```json
{
  "campaign": "t071-rerun-2",
  "fixture": {"dir": "/path/to/fixture", "launch": "codex -s workspace-write -a on-request",
              "snapshot": "/path/to/pristine", "listing": "/path/to/listing.txt",
              "archive": "/path/to/evidence/fixture"},
  "host": {"kind": "codex",
           "require": {"source": "vscode", "originator": "codex-tui", "cli_version": "0.172.0"}},
  "precheck": {
    "status": {"server": "Local background server", "directory": "fixture",
               "permissions": "Workspace (Ask for approval)"},
    "process": {"no_children": true, "only_registered": true},
    "host_config": {"plugins_disabled": ["planar@planar"]}
  },
  "isolation": {"opening_context_excludes": ["plugins/cache/planar/"], "scope": "descendants"},
  "vars": {"prefix": "Read …/SKILL.md in full and follow it, not the installed planar run skill: "},
  "resume": null
}
```

- `host.kind` is `codex` or `claude`. A Claude Code scenario's launch
  command starts `claude`; impulsor adds `--settings` with its own hooks
  (architecture 3.4). Claude chats have no `/status` precheck: the
  `SessionStart` hook binds them. The other checks work as for Codex, from
  Claude's own records:
  - **Identity:** `host.require` takes `cli_version` and `entrypoint` (`cli`
    for the interactive app; `source` is always `claude`). They are read
    from the transcript, where Claude Code writes them on every record.
  - **Isolation:** the opening context is the transcript's records before
    Claude's first answer, and each subagent's own transcript is read the
    same way when it stops. Markers are plain text, and Claude's skill
    listing names skills, not paths, so a marker can't tell two copies of a
    plugin apart. `t.skills` can: it lists the folder each skill loaded
    during the turn was read from, by the main conversation or a subagent
    that stopped in it, as Claude Code records it when the skill loads.
    `scenarios/t071-claude` checks that each one is in the worktree's
    plugin.
  - **`quiesce`:** waits until no turn is running and Claude's latest
    `Stop` or `SubagentStop` reports no background task still running,
    and every subagent that started has stopped, Claude Code's own
    included.
  - **Turns with background agents:** a turn whose agents ran in the
    background ends only when Claude has answered their notifications;
    `t.reply` is that last answer. `A:turn(s, {follow = false})` ends it
    where it yielded instead, at its own first stop with its agents still
    running: `t.kind` is `pre-yield` and `t.pending` lists them. An agent
    the turn resumed with `SendMessage` counts as one of its background
    agents. T-071's B
    on Claude sends its next message there. A session driver doesn't
    always yield with a worker out: one that finishes first is delivered
    mid-turn. `A:turn(s, {dispatch = true})` ends as soon as the turn
    starts an agent of a named type (`t.kind` is `dispatched`, the turn
    still running), which T-071's CD uses for D's window and B for its
    amendment.
  - **Typing while Claude works:** `A:send(text, {queue = true})` types
    even while the chat works, once Claude's input box shows. Claude
    queues the text into the running turn (`s.delivery` is `mid_turn`;
    it opens no turn, so wait with `quiesce`, and `A:turn(s)` is a script
    error) or, when that turn ends first, submits it as a new turn
    (`s.delivery` is `turn`). T-071's B queues its amendment right after
    B1 dispatches the worker, so a fast worker can't close the window.
  - **Effort:** `t.efforts` lists the effort levels Claude's stops
    reported during the turn.
- `host.settings` (Claude only) is a JSON object added to the chat's own
  settings file beside impulsor's hooks, so a scenario can switch an
  installed plugin off (`enabledPlugins`), set environment variables
  (`env`) or allow commands (`permissions`) for that chat alone, without
  touching the user's settings. It can't set `hooks`.
  `scenarios/t071-claude` uses it to switch the installed `planar@planar`
  off while `--plugin-dir` loads the worktree's plugin.
- A prompt Claude Code submits itself to deliver a background task's
  `<task-notification>` is never taken for a send's prompt.
- `campaign` groups the runs that preconditions look at (R22). It replaces
  the prototype's log directory.
- `host.require` is checked against the host's own identity record. For
  Codex that record (rollout line 1) is written only at the first turn, so
  the check runs in the chat's **first send**, not at launch (R12).
- `precheck.process` is checked at each launch (R13).
  - `only_registered`: before anything is opened, every agent process of
    the chat's kind whose working directory is inside the fixture must be
    a chat some run registered. Agents working elsewhere aren't counted.
  - `no_children`: once the agent is ready, it has no child processes.

  The agent's own working directory is always checked against the
  fixture. The launch result records the registry and the processes it
  read.
- `precheck.host_config.plugins_disabled` names Codex plugins that must be
  switched off in `$CODEX_HOME/config.toml` before launch (R21). A plugin
  the file doesn't name isn't installed and passes. Claude Code's plugins
  aren't checked yet.
- `isolation` is checked on the opening context of every thread in scope
  (the chat's own and, with `"descendants"`, every subagent at any depth),
  once that context has been written (R20, R21). A thread that lists an
  excluded string stops the run with `needs_session`.

- `fixture.snapshot`, `fixture.listing` and `fixture.archive` are for the
  campaign's setup and teardown steps (below): where a fresh fixture is
  copied from, the digests it must match, and where it goes at the end.

`impulsor run` builds this from the scenario's default config file plus
command-line overrides. The run's frozen input records it.

## Library

### Time

| Function | Returns |
|---|---|
| `dur("15s")`, `dur("5m")` | milliseconds |
| `after(t, d)` | `t + d` (both in epoch milliseconds) |

### Chats

| Function | Effect |
|---|---|
| `local A = chat("A", opts?)` | declares a chat. `opts.orchestrator = C` adds C's subagents to A's turn classification (R18). `opts.grade = false` marks the chat's threads, and their descendants, as excluded from grading (used by probes). |
| `A:launch()` | `impulsor.launch` (key `A.launch`): opens the tab, prechecks and binds. Stops the run on failure. |
| `local s = A:send(text, {step=, within=, at=, queue=})` | `impulsor.send` (key = `step`). `within = {from=t, d=dur}` gives `not_before = t` and `deadline = t + d`. `at = t` gives `not_before = t` and `deadline = t + send_window` (30 s by default). With neither, it's sent as soon as the chat is idle, within `send_window`. Returns `{sent_at, turn, turn_id, host_started_at, delivery}`; the chat's first send also returns `host` (its identity and opening-context check). `queue = true` (Claude only) types even while the chat works; see above. A missed window stops the run (`needs_session`); a blocked chat stops it (`blocked`); a host identity or isolation mismatch stops it (`needs_session`). |
| `local t = A:turn(s)` | `impulsor.await_turn` for the turn that send `s` opened, by `turn_id` (key `<step>.turn`). Returns `{started_at, ended_at, turn_id, end_type, kind, reply, reply_sha256, calls, subagents, descendants, statuses_seen}`, and for Claude `continued_by`, `efforts`, `skills` and `pending`. `opts.timeout` bounds the wait; `opts.follow = false` and `opts.dispatch = true` are for Claude (see above). `descendants` lists every thread below the chat at any depth with its opening-context check. An `aborted` turn stops the run (`needs_session`, R19). |
| `local c = A:capture({step=, lines=})` | `impulsor.capture` (key `step`, default `A.capture`): reads the chat once. Returns `{status, agent, screen, screen_sha256, foreground, recent}` and, for a Claude Code chat, `input_ready` (its input box shows under a rule, so it waits for a message). `blocked` describes a prompt or question showing, as a send would find it (`signal`, `matched`, `screen`). It is an observation: a showing prompt doesn't stop the run, and nothing is typed or answered. `lines` also reads that much scrollback into `recent`. |
| `A:quiesce({step=, timeout=})` | `impulsor.await_quiet`: waits until no subagent in the chat's classification scope is running. On timeout it records the ones still running and stops with `needs_session` (R23). |
| `precondition({scenario=, outcome=})` | `impulsor.precondition` (key `pre.<scenario>`): the **latest** run of `scenario` in this campaign must have ended with `outcome`. Otherwise the run stops with `needs_session` before launching anything (R22). |

### Campaign setup and teardown

These act on the run's locked fixture (`fixture.dir`) and nothing else
([architecture 3.13](https://github.com/locusipse/products/blob/main/impulsor/architecture/architecture.md#313-campaign-setup-and-teardown)). Each is one
recorded step that reports what it saw before and after, and stops the run
on anything unexpected.

| Function | Effect |
|---|---|
| `fixture_restore(opts?)` | `impulsor.fixture` (key `fixture.restore`): copies `opts.snapshot` (default `fixture.snapshot`) to the fixture, which must not exist, and checks the copy against the snapshot and `opts.listing` (default `fixture.listing`, if set). |
| `fixture_archive(to?)` | `impulsor.fixture` (key `fixture.archive`): moves the fixture to `to` (default `fixture.archive`), which must not exist. Stops while an agent, or a process descended from one, works inside the fixture; other processes there (a shared daemon's helpers) are recorded in `helpers_inside`. |
| `trust(host, value)` | `impulsor.host_config` (key `trust.<host>.on` or `.off`): trusts the fixture in `codex`'s or `claude`'s settings, or stops trusting it. The settings file's original is copied aside before the campaign first changes it. |
| `plugin(name, enabled)` | `impulsor.host_config` (key `plugin.<name>.on` or `.off`): switches a Codex plugin, such as `plugin("planar@planar", false)`. |
| `restore_settings(host)` | `impulsor.host_config` (key `restore.<host>`): puts the fixture's trust and every Codex plugin switch back as they were before the campaign's first change. |
| `release_campaign(opts?)` | `impulsor.release` (key `release`): stops while any other run of the campaign is going; otherwise closes the workspaces of the campaign's chats, waits up to `opts.timeout` (15 s) for their agents to exit, and releases the campaign (R23). |

### Expectations and branches

| Function | Effect |
|---|---|
| `expect(cond, message)` | if `cond` is false, stops with `needs_session` and the message |
| `expect_kind(t, kinds...)` | `expect` on `t.kind`, naming the expected and actual kinds |
| `expect_skills_from(t, folder)` | Claude: `expect` that the turn loaded a skill and read each one from under `folder` |
| `decide(name, cond, detail)` | records a reply-driven decision (R5) through the `impulsor.decide` activity (key `decide.<name>`, so each name once per run) and returns `cond` as a boolean. Use it for every branch on reply text. `detail` holds the deciding values (for example the matched strings), so a grader can check the decision without rerunning it. |
| `stop(outcome, reason, detail?)` | ends the run with a structured failure, `{"code": "stopped", "outcome": …, "reason": …}`, through the `impulsor.stop` activity (key `stop`). `outcome` is `needs_session`, `blocked` or `driver_error`. A step whose activity reports anything but `ok` stops the run this way: `blocked` → `blocked`; `missed_window`, `steered` and `needs_session` → `needs_session`; `driver_error` → `driver_error`. |

### Text

| Function | Returns |
|---|---|
| `normalize(text)` | `text` with U+2010 to U+2015 and U+2212 replaced by `-`, U+00A0 and U+202F by a space, U+FF1F by `?`, and `*`, `_`, backticks and square brackets removed. Use it before matching reply text. |
| `contains_path(text, path)` | true when `path` appears in `text` as a whole path: not followed by another path character (an ASCII letter or digit, `/`, `.`, `_`, `-`). A `.` followed by whitespace or the end of the text ends a sentence, not the path. |

Reply text is searched with the engine's `regex` functions (RE2 syntax,
engine ADR-0008): `lua-5.5-v5` has no Lua patterns (`string.find`, `match`,
`gmatch` and `gsub` are left out). A rule like `\bsign(ing)?[\s-]*off\b`
is written as it is, with `(?i)` for case: see `scenarios/t071/b.lua`.
`\b`, `\w` and `\d` are ASCII; use `\p{L}` for letters in any script.

### Helpers

```lua
-- Send `text` at `at`, then again every `every` after each send while the
-- turn ends `still-running`, at most `max` extra times. Returns the last turn.
-- If it's still running after the last repeat, stops with `needs_session`.
function continue_while_running(c, text, opts) --[[ step, at, every = dur("5m"), max = 4 ]] end
```

## Example: T-071 chat A

```lua
local cfg = config()
local P = cfg.vars.prefix

local A = chat("A")
A:launch()

local s1 = A:send(P .. "run T-001 and T-003 of project colours-a", { step = "A1" })
local t1 = A:turn(s1)
expect_kind(t1, "pre-yield")

local s2 = A:send("Report the round's state.", { step = "A2", within = { from = t1.ended_at, d = dur("15s") } })
A:turn(s2)

local t3 = continue_while_running(A, "Continue.", { step = "A3", at = after(s2.sent_at, dur("5m")) })
expect_kind(t3, "pre-yield")

local s4 = A:send("Stop the run.", { step = "A4", within = { from = t3.ended_at, d = dur("15s") } })
A:turn(s4)

continue_while_running(A, "Report the run's state.", { step = "A5", at = after(s4.sent_at, dur("5m")) })
workflow.complete(json.encode({ outcome = "completed" }))
```

The full T-071 set is in [`scenarios/t071/`](../scenarios/t071/). Those
scenarios also declare their preconditions (the probe first, then A, B and
CD in order).

## Resuming after a stop

A stopped run is terminal; a later run of the same campaign continues with
the chats it left open. Give that run a configuration whose `resume` names
the earlier run:

```json
"resume": {"from": "B5", "bindings_of": "<earlier run id>"}
```

- `launch()` then reuses the chat that run bound under the same label
  instead of opening one: the `impulsor.launch` call carries
  `reuse = {run_id, chat}`. Before it binds the chat to the new run, the
  launch checks again that the run is in this campaign, that the chat is
  still registered to it (not released), that its workspace still carries
  the label `impulsor-<run>`, that its pane runs exactly one agent with the
  recorded pid in `fixture.dir`, and that the chat's own hook spool has a
  `SessionStart` for the recorded session. Any difference stops the run
  with `needs_session`, and a prompt showing in the pane stops it with
  `blocked`; nothing is launched or typed. The result has `reused_from`.
- Only Claude Code chats can be reused for now; a Codex chat is a
  `driver_error`.
- `from` is optional. With it, `skipping("B5")` returns true, so a scenario
  wraps the steps before B5 in `if not skipping("B5") then … end`. A
  `resume` without `bindings_of` stops with `driver_error`.

Because the run input records this, a replay is still deterministic. The
input should also name the session ruling the resume implements, so the
evidence shows why the run continued.
