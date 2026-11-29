# Scenario format (v0)

Status: draft. A scenario is a YAML file. Unknown keys fail at load time.
[`scenarios/t071.yaml`](../scenarios/t071.yaml) is the worked example.

## Document

| Key        | Required | Notes                                                              |
|------------|----------|--------------------------------------------------------------------|
| `version`  | yes      | `v0`                                                               |
| `name`     | yes      | used in run IDs and herdr workspace labels                         |
| `backend`  | yes      | `herdr` (later: `tmux`, `agent-tty`)                               |
| `host`     | yes      | `kind`: `codex` or `claude`; `require`: identity facts to assert   |
| `fixture`  | yes      | `dir` (cwd for every chat, locked per run) and `launch` (command)  |
| `vars`     | no       | strings for templates: `{{vars.name}}`                             |
| `env`      | no       | names of environment variables the scenario reads: `{{env.NAME}}`  |
| `defaults` | no       | `ready_timeout`, `send_window`, `turn_timeout`                     |
| `precheck` | no       | checks run on every chat after launch, before any step             |
| `stops`    | no       | maps stop conditions to outcomes (defaults below)                  |
| `chats`    | yes      | map of chat label → chat                                           |

Defaults: `ready_timeout: 60s`, `send_window: 30s`, `turn_timeout: 60m`.

## Chats

| Key            | Notes                                                                        |
|----------------|------------------------------------------------------------------------------|
| `orchestrator` | another chat whose depth-1 subagents also count when classifying this chat's turns |
| `launch`       | overrides `fixture.launch`                                                   |
| `steps`        | ordered list of steps                                                        |

All chats in a scenario are launched and prechecked before the first step
of any chat runs. `prompter run --chats A,B` runs a subset. A step that
refers to a chat outside the subset fails validation for that subset.

## Steps

Each step has an `id` (unique across the scenario) and exactly one action:
`send` (text, submitted as a prompt) or `keys` (a list of key names).

| Key         | Notes                                                                       |
|-------------|-----------------------------------------------------------------------------|
| `send`      | prompt text; templates allowed                                              |
| `keys`      | key names; not allowed while the chat is `blocked`                          |
| `within`    | the send window: `<dur> after <anchor>`                                     |
| `at`        | not before: `<dur> after <anchor>`                                          |
| `repeat`    | `{ every: <dur> after sent, while: <turn kind>, max: <n> }`                 |
| `expect`    | a turn kind or list of kinds the step's turn must end with                  |
| `expect_reply` | conditions on this step's own reply (`matches`, `contains`); failure gives `needs_session` |
| `when`      | a condition on an earlier step's reply; the step runs only if it holds      |
| `otherwise` | the outcome when `when` is false (default `needs_session`)                  |
| `timeout`   | overrides `turn_timeout` for this step                                      |

### Anchors and timing

An anchor is `<step>.turn_end` or `<step>.sent`. Use `<chat>.<step>.…` to
refer to another chat (step IDs are unique, so the chat prefix is optional
but recommended for readability).

- **`within: D after X`.** The window opens at X and closes at X + D. The
  step is sent as soon as the chat is idle inside the window. If the window
  closes first, the outcome is `needs_session`.
- **`at: D after X`.** Not before X + D. The step is sent as soon as the
  chat is idle after that, and the send must happen within `send_window`
  of X + D.
- **Neither.** The step is sent as soon as the previous step's turn has
  ended and the chat is idle, and within `send_window`.
- Anchor times are **host times** where the host provides them (a turn end
  is the rollout's timestamp) and runner times otherwise (`sent` is when the
  backend accepted the prompt). Both appear in the evidence.
- For a repeating step, its anchors (`.sent`, `.turn_end`) refer to its
  **last** attempt.

A send counts as delivered only when the host shows a **new turn opened by
it** within `send_window`. Otherwise the outcome is `driver_error`.

### Repeats

`repeat: { every: 5m after sent, while: still-running, max: 4 }`: after the
step's turn ends with the `while` kind, the same text is sent again 5
minutes after the previous send, up to `max` extra times. Repeats are logged
as `<id>-repeat<n>`. If the kind still matches after the last repeat, the
outcome is `needs_session`.

### Expectations

`expect: pre-yield` or `expect: [pre-yield, run-idle]`. The turn kinds are
`aborted`, `pre-yield`, `still-running` and `run-idle` (defined in
[design 3.4](design.md#34-host-readers)). An `aborted` turn always stops the
run with `needs_session`, whatever `expect` says.

### Reply conditions

```yaml
when:
  reply:
    of: B4                 # default: the previous step
    matches: '(?i)sign.?off'
    contains: "?"
otherwise: needs_session
```

All the listed conditions must hold. The evaluation and its result are
logged as a `decision` event, so a grader can see that a reply chose the
path.

`expect_reply` uses the same conditions on the step's own reply, without
`of`. It is an expectation, not a branch: if it fails, the run stops with
`needs_session`. It is logged as a `decision` event too.

## Prechecks

```yaml
precheck:
  status:                       # Codex /status screen, read once per chat
    server: "Local background server"
    directory: fixture
    permissions: "Workspace (Ask for approval)"
  process:
    no_children: true           # the host process has no helper children
    cwd: fixture
    only_registered: true       # every host process belongs to a registered run
```

The `/status` read also yields the session ID that binds the chat to its
thread (cross-checked as described in design 3.4).

## Host identity

```yaml
host:
  kind: codex
  require: { source: vscode, cli_version: "0.172.0" }
```

Checked against the first line of the chat's first rollout. A mismatch
gives `needs_session`.

## Stops

```yaml
stops:
  blocked: blocked              # approval or question pending: never answered
  unexpected: needs_session
```

## Validation rules

- Step IDs are unique across the scenario. Anchors must refer to steps that
  run earlier on the shared timeline (no cycles).
- `within` and `at` are mutually exclusive.
- `repeat` needs a `while` kind. `expect` and `when` refer only to known
  kinds and steps.
- `when` on the first step of a chat must name `of:` explicitly.
- Templates must resolve at load time; an unset `env` variable fails.
