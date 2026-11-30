# Scenario API (Lua)

Status: draft. A scenario is a Lua script run as a centurion-engine workflow.
The prompter library defined here is concatenated in front of it at bundle
build time. Everything in this API eventually becomes `workflow.activity`
calls, so every effect is recorded and every replay is checked against the
history.

Engine requirement: the engine version that provides the safe standard
library subset and `json` (gap G1). The examples assume `string`, `table`
and `json` are available.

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
  "fixture": {"dir": "/path/to/fixture", "launch": "codex -s workspace-write -a on-request"},
  "host": {"kind": "codex", "require": {"source": "vscode", "cli_version": "0.172.0"}},
  "precheck": {
    "status": {"server": "Local background server", "directory": "fixture",
               "permissions": "Workspace (Ask for approval)"},
    "process": {"no_children": true, "cwd": "fixture", "only_registered": true}
  },
  "vars": {"prefix": "Read …/SKILL.md in full and follow it, not the installed planar run skill: "},
  "resume": null
}
```

`prompter run` builds this from the scenario's default config file plus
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
| `local A = chat("A", opts?)` | declares a chat. `opts.orchestrator = C` adds C's subagents to A's turn classification. |
| `A:launch()` | `prompter.launch` (key `A.launch`): opens the tab, prechecks and binds. Stops the run on failure. |
| `local s = A:send(text, {step=, within=, at=})` | `prompter.send` (key = `step`). `within = {from=t, d=dur}` gives `not_before = t` and `deadline = t + d`. `at = t` gives `not_before = t` and `deadline = t + send_window` (30 s by default). With neither, it's sent as soon as the chat is idle, within `send_window`. Returns `{sent_at, turn}`. A missed window stops the run (`needs_session`); a blocked chat stops it (`blocked`). |
| `local t = A:turn(s)` | `prompter.await_turn` for the turn that send `s` opened (key `<step>.turn`). Returns `{ended_at, end_type, kind, reply, calls, subagents}`. An `aborted` turn stops the run (`needs_session`). |

### Expectations and branches

| Function | Effect |
|---|---|
| `expect(cond, message)` | if `cond` is false, stops with `needs_session` and the message |
| `expect_kind(t, kinds...)` | `expect` on `t.kind`, naming the expected and actual kinds |
| `decide(name, cond, detail)` | records a reply-driven decision (R5) and returns `cond`. Use it for every branch on reply text. |
| `stop(outcome, reason)` | ends the run with a structured failure: `{"outcome": …, "reason": …}` |

### Helpers

```lua
-- Send `text` at `at`, then again every `every` after each send while the
-- turn ends `still-running`, at most `max` extra times. Returns the last turn.
-- If it's still running after the last repeat, stops with `needs_session`.
function continue_while_running(c, text, opts) --[[ step, at, every = dur("5m"), max = 4 ]] end
```

## Example: T-071 chat A

```lua
local cfg = workflow.input()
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

The full T-071 set is in [`scenarios/t071/`](../scenarios/t071/).

## Resuming after a stop

When `cfg.resume = {from = "B5", bindings_of = "<run id>"}`:
- `launch()` reuses that run's recorded binding for the chat (through a
  `prompter.launch` call in `reuse` mode that rechecks the pane, pid and
  thread) instead of opening a new tab;
- `skipping("B5")` returns true, so the scenario wraps the steps before B5
  in `if not skipping("B5") then … end`.

Because the run input records this, a replay is still deterministic.
