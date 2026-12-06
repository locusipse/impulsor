# impulsor

Scenario tests for coding agents and orchestrators: scripted, timed, live chats
with the real interactive apps, recorded as evidence a grader can read.

You write a scenario: what to send, when, under which conditions, and when to
stop. impulsor then:

- drives the real interactive agent apps (Codex, Claude Code) in terminal
  panes, through [herdr](https://herdr.dev) for now;
- times every send from the host's own session logs, not from the screen;
- never answers an approval prompt;
- records everything to an evidence log that a reviewer can grade without
  reading driver code.

**Status:** working. The `impulsor` binary runs scenarios live: Planar's
T-071 campaign (five Codex chats) ran end to end on 2026-12-01, and Claude Code
chats were checked live the same day. The terminal backend is herdr today;
it sits behind a small interface so another can replace it. Start with
[`docs/`](docs/).

Built on [centurion-engine](https://github.com/locumipsum/centurion-engine)
(C++, sandboxed Lua, SQLite event history). Scenarios are Lua scripts, and
every interaction with an agent is a recorded activity, so any run can be
graded and replayed from its history.

**Scope:** interactive apps only. Loops you own and run yourself, and
headless evaluation (`codex exec`, `claude -p`), belong to Centurion
([direction](https://github.com/locumipsum/centurion/blob/main/docs/direction.md)).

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
works, but every test needs its own script. impulsor turns those rules
into scenario files and one hardened runner.

## Install

From a checkout: `make build`, then `build/debug/bin/impulsor`. Running a
scenario needs herdr (0.8.2 or newer) for the agents' panes.

From a release archive (once releases are published): download
`impulsor_<version>_<os>_<arch>.tar.gz` and check it against the
release's `checksums.txt`, unpack it, and run `bin/impulsor setup`, which
links `impulsor` into `~/.local/bin` and creates its data folder. To make an
archive for your own platform, run `make release`.

## Running a campaign

A campaign folder holds `campaign.json`, `config.json` and its scenarios.
For T-071:

```sh
export T071_CAMPAIGN=t071-live-1 T071_FIXTURE=/private/tmp/t071-fixture \
       T071_SNAPSHOT=... T071_LISTING=... T071_ARCHIVE=... PLANAR_WORKTREE=...
impulsor campaign scenarios/t071             # setup, probe, a, b, cd; stops at the first that doesn't complete
impulsor campaign scenarios/t071 --teardown  # when done: close the chats, restore settings, archive the fixture
```

Setup restores the fixture from its snapshot, trusts it in Codex and turns
the installed plugin off; teardown undoes exactly that, back to the
settings file's original bytes. A run that stops leaves its chats open for
you; run the teardown once you've looked.

`scenarios/claude-probe` is a short campaign for Claude Code. It opens one
chat in a small fixture trusted in `~/.claude.json`, and checks the records
impulsor reads for Claude: identity, the opening context of the chat and of
one subagent, and quiet. Its config reads `CLAUDE_PROBE_CAMPAIGN`, `_FIXTURE`,
`_SNAPSHOT`, `_LISTING`, `_ARCHIVE` and `_VERSION` (the expected
`claude --version`). Its chat starts in the `default` permission mode, so
auto mode's own first-use dialog doesn't take over the input box.

`scenarios/t071-claude` runs T-071 on Claude Code: setup, a probe, A
(T-001 and T-003, then T-002), B and CD, with the same variables as T-071
plus `CLAUDE_VERSION`. B types its amendment into the working chat once
B's turn has dispatched the worker, and Claude queues it into that turn;
CD sends D's request once C's turn has dispatched its first agent. Its fixture
snapshot must say `driver: session` in `home/profiles/minimal.yaml`, the
route Planar's run skill allows on Claude Code's interactive CLI. The chat
loads the worktree's plugin with `--plugin-dir`, switches the installed one
off in its own settings, starts on the profile's session-driver model
(`claude-sonnet-5-5`, medium effort: Planar refuses another), and runs in
`bypassPermissions` mode with Claude Code's Bash sandbox on: nothing
prompts, and every shell command can write only in the fixture, temp
folders and Claude's own folders. Edits through Claude's Edit tool aren't
sandboxed in this mode. Two live runs with prompts on stopped at the first
shell lines: Claude Code asks about variable expansions (`H=…; ls $H`,
`echo "rc=$?"`) even inside the sandbox and with an allowlist.

## Features

- **Lua scenarios** declare steps, time windows, repeats, expectations and stops.
- **Host readers** turn Codex rollout logs and Claude Code hooks and
  transcripts into turn and subagent events, each bound to the right chat.
- **A safety supervisor** stops a run with a named outcome. It never answers
  an approval and leaves chats running for a human to inspect.
- **The engine's history is the evidence log.** `impulsor export` turns it
  into JSONL for graders, and the live view and replay read the same data.
- **Operator notes** let the agent or person running a scenario add
  commentary. Notes are kept separate from observed events.
- **Parallel runs** each have their own identity, folder and terminal workspace.
- **A live view** shows each run in its own tab with lanes, countdowns and
  stops, and replays past runs (`impulsor view`).

## Documents

- [`docs/handoff.md`](docs/handoff.md): the original build brief (historical)
- [`docs/design.md`](docs/design.md): architecture and components
- [`docs/scenario-api.md`](docs/scenario-api.md): the Lua scenario API
- [`docs/requirements.md`](docs/requirements.md): requirements and acceptance tests
- [`docs/prior-art.md`](docs/prior-art.md): what exists already and how drivers compare
- [`docs/engine.md`](docs/engine.md): the engine submodule; clone with `--recurse-submodules`
- [`scenarios/t071/`](scenarios/t071/): the Planar T-071 live test as scenarios
- [`scenarios/claude-probe/`](scenarios/claude-probe/): a live check of the Claude Code host
- [`scenarios/t071-claude/`](scenarios/t071-claude/): T-071 on Claude Code, under Planar's session driver
- [`scenarios/session/`](scenarios/session/): generic launch, send and capture scenarios for a tool that
  supervises long sessions; they ship in the release archive

## Name

*Impulsor* is Latin for one who sets something in motion and urges it on,
as this tool does for agents in a Planar test. It was called planar-impulsor
until 2026-12-05. Licence: [MIT](LICENSE).
