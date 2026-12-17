# Running a campaign

This guide records how the maintainers run the live campaigns `t071`,
`t071-claude` and `claude-probe`; they need fixture projects, with their
snapshots and listings, that are not published, and `t071` and `t071-claude`
also need a Planar skill that Planar has since removed. To try impulsor on
your own machine, start with the [session scenarios](../../scenarios/session/README.md),
which run in any directory you name, or copy `scenarios/claude-probe/` and
point it at a small project of your own (its setup restores the project
from a snapshot you make and checks it against a listing of its digests;
see [fixture](../scenario-api.md#campaign-setup-and-teardown)).

How to run the campaigns in `scenarios/` live. What a campaign does, and how
setup and teardown work, is below and in the
[Scenario API](../scenario-api.md#campaign-setup-and-teardown); the
commands are in the [CLI contract](../cli.md#commands). Running a campaign
needs herdr (0.8.2 or newer) for the agents' panes.

A campaign folder holds `campaign.json`, `config.json` and its scenarios.
For `t071`, a live test of Planar's run skill in five Codex chats (a probe,
A, B, C and D) working in a fixture project:

```sh
export T071_CAMPAIGN=t071-live-1 T071_FIXTURE=/path/to/t071-fixture \
       T071_SNAPSHOT=... T071_LISTING=... T071_ARCHIVE=... PLANAR_WORKTREE=...
impulsor campaign scenarios/t071             # setup, probe, a, b, cd; stops at the first that doesn't complete
impulsor campaign scenarios/t071 --teardown  # when done: close the chats, restore settings, archive the fixture
```

`PLANAR_WORKTREE` is a checkout of [Planar](https://github.com/locusipse/planar)
whose `plugins/planar/skills/run/SKILL.md` the chats follow. Planar has since
removed that skill; its last version is at the tag `planar-plugin-v0.1.0`.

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

`scenarios/t071-claude` runs `t071` on Claude Code: setup, a probe, A
(two of the fixture's tasks, then a third), B and CD, with the same
variables as `t071` plus `CLAUDE_VERSION`. B types its amendment into the working chat once
B's turn has dispatched the worker, and Claude queues it into that turn;
CD sends D's request once C's turn has dispatched its first agent. Its fixture
snapshot must say `driver: session` in `home/profiles/minimal.yaml`: Planar's run skill then
keeps the orchestration in the chat itself (the session driver), the only
route it allows on Claude Code's interactive CLI. The chat
loads the worktree's plugin with `--plugin-dir`, switches the installed one
off in its own settings, starts on the profile's session-driver model
(`claude-sonnet-5-5`, medium effort: Planar refuses another), and runs in
`bypassPermissions` mode with Claude Code's Bash sandbox on: nothing
prompts, and every shell command can write only in the fixture, temp
folders and Claude's own folders. Edits through Claude's Edit tool aren't
sandboxed in this mode. Two live runs with prompts on stopped at the first
shell lines: Claude Code asks about variable expansions (`H=…; ls $H`,
`echo "rc=$?"`) even inside the sandbox and with an allowlist.

## The scenario folders

- [`scenarios/t071/`](../../scenarios/t071/): the Planar `t071` live test as scenarios.
- [`scenarios/claude-probe/`](../../scenarios/claude-probe/): a live check of the Claude Code host.
- [`scenarios/t071-claude/`](../../scenarios/t071-claude/): `t071` on Claude Code, with the orchestration in the chat.
- [`scenarios/session/`](../../scenarios/session/README.md): generic launch, send and capture scenarios for a
  tool that supervises long sessions; they ship in the release archive.
