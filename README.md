# herdr-prompter

Scenario tests for coding agents and orchestrators running in [herdr](https://herdr.dev).

In a theatre, the prompter sits in the wings with the script, feeds each line
on cue and watches the stage. herdr-prompter does the same for coding agents.
You write a scenario: what to send, when, under which conditions, and when to
stop. herdr-prompter then:

- drives the real interactive agent apps (Codex, Claude Code) in herdr panes;
- times every send from the host's own session logs, not from the screen;
- never answers an approval prompt;
- records everything to an evidence log that a reviewer can grade without
  reading driver code.

**Status:** design. There is no code yet. Start with [`docs/`](docs/).

Built on [centurion-engine](https://github.com/rdrsss/centurion-engine)
(C++, sandboxed Lua, SQLite event history). Scenarios are Lua scripts, and
every interaction with an agent is a recorded activity, so any run can be
graded and replayed from its history.

## Why

Headless launches such as `codex exec` and `claude -p` run on a different
surface from the interactive app. Some behaviour exists only in the
interactive app. For example, a terminal `codex` attached to the shared
app-server daemon logs `source: vscode`, while `codex exec` logs
`source: cli`. To test that behaviour you have to drive the real app,
following scripted conversations with timing rules such as:

- send message 2 within 15 s of the agent yielding while its subagent still runs;
- send "Continue." 5 minutes after the last message, and repeat while the
  orchestrator is still running, at most 4 times;
- stop if an approval prompt appears, and never answer it.

Doing this by hand is slow and error-prone. Doing it with a one-off script
works, but every test needs its own script. herdr-prompter turns those rules
into scenario files and one hardened runner.

## Install

As a herdr plugin, once releases are published:

```sh
herdr plugin install rdrsss/herdr-prompter
```

The plugin's build step downloads the release archive for your platform,
checks it against the release's `checksums.txt`, and runs `prompter setup`.
`setup` links `prompter` into `~/.local/bin` and creates its data folder.
The plugin adds a `doctor` action and a viewer pane. To build from a
checkout instead, run `make build`. To make a release archive for your
platform, run `make release`.

## Planned features

- **Lua scenarios** declare steps, time windows, repeats, expectations and stops.
- **Host readers** turn Codex rollout logs (and later Claude Code hooks and
  transcripts) into turn and subagent events, each bound to the right chat.
- **A safety supervisor** stops a run with a named outcome. It never answers
  an approval and leaves chats running for a human to inspect.
- **The engine's history is the evidence log.** `prompter export` turns it
  into JSONL for graders, and the live view and replay read the same data.
- **Operator notes** let the agent or person running a scenario add
  commentary. Notes are kept separate from observed events.
- **Parallel runs** each have their own identity, folder and herdr workspace.
- **A live view** shows each run in its own tab with lanes, countdowns and
  stops, and replays past runs. It will later ship as a herdr plugin pane.

## Documents

- [`docs/handoff.md`](docs/handoff.md): the full brief for building this and the engine
- [`docs/design.md`](docs/design.md): architecture and components
- [`docs/scenario-api.md`](docs/scenario-api.md): the Lua scenario API
- [`docs/requirements.md`](docs/requirements.md): requirements and acceptance tests
- [`docs/prior-art.md`](docs/prior-art.md): what exists already and how drivers compare
- [`docs/engine.md`](docs/engine.md): the engine submodule; clone with `--recurse-submodules`
- [`scenarios/t071/`](scenarios/t071/): the Planar T-071 live test as scenarios

## Name

The working name follows herdr's naming. Licence: [MIT](LICENSE).
