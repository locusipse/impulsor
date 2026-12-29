# impulsor

Scenario tests for coding agents and orchestrators: scripted, timed, live
chats with the real interactive apps (Codex, Claude Code), recorded as
evidence a grader can read. A scenario is a Lua script that says what to
send, when, under which conditions, and when to stop. impulsor drives the
apps in terminal panes (through [herdr](https://herdr.dev) for now), times
every send from the host's own session logs rather than the screen, never
answers an approval prompt, and records everything to an evidence log that
a reviewer can grade without reading driver code. It is built on
[centurion-engine](https://github.com/locusipse/centurion-engine) (C++,
sandboxed Lua, SQLite event history): every interaction with an agent is a
recorded activity, so any run can be graded and replayed from its history.
It drives interactive apps only and launches no headless run (`codex exec`,
`claude -p`): the point is to test the apps as a person meets them.
This repository is public, and its code is under the MIT licence.

## Status

Status (2026-12-16): the `impulsor` binary runs scenarios live. The `t071`
campaign (five Codex chats that run a Planar plan in a fixture project) ran
end to end on 2026-12-01, and Claude Code chats were checked live the same
day.

impulsor is being refactored into a terminal library and a single-session CLI
that no longer needs the engine or herdr.

Done:

- The session library: one interface (`impulsor.session`) over a terminal
  backend, free of the engine, with recording and asciicast replay.
- Two backends behind it: herdr, and a local one that runs the program on a
  pseudo-terminal and emulates the terminal with libghostty-vt (macOS only
  for now). `impulsor run --backend local` uses the local one.
- The consumer build: another CMake project can add this source tree with
  `IMPULSOR_LIBRARY_ONLY=ON` and link `impulsor::session_library`
  ([toolchain](docs/toolchain.md#building-the-session-library-in-a-consumer)).

Left:

- Live parity between the two backends is not yet shown.
- A CLI that runs without the engine.
- Removing herdr and the `extern/centurion-engine` submodule.

## Getting started

From a checkout (clone with `--recurse-submodules`; see
[engine](docs/engine.md)), with the toolchain in
[CONTRIBUTING's prerequisites](CONTRIBUTING.md#prerequisites) installed:

```sh
make build
build/debug/bin/impulsor doctor   # the engine database, herdr, Codex's sessions folder
```

Running a scenario needs herdr (0.8.2 or newer) for the agents' panes.
To try impulsor, use the
[session scenarios](scenarios/session/README.md).
[Running a campaign](docs/guides/campaigns.md) records how the maintainers
run the live campaigns.

From a release archive (once releases are published): download
`impulsor_<version>_<os>_<arch>.tar.gz` and check it against the release's
`checksums.txt`, unpack it, and run `bin/impulsor setup`, which links
`impulsor` into `~/.local/bin` and creates its data folder. To make an
archive for your own platform, run `make release`.

## Documentation

| Document | What it covers |
|---|---|
| [CLI](docs/cli.md) | The commands, outcomes and exit codes, and the export format |
| [Scenario API](docs/scenario-api.md) | The Lua scenario API |
| [Running a campaign](docs/guides/campaigns.md) | The live campaigns in `scenarios/`: `t071`, the Claude probe, `t071` on Claude Code, and the session scenarios |
| [Engine](docs/engine.md) | The engine submodule: cloning, updating, how it builds |
| [Toolchain](docs/toolchain.md) | The toolchain and CMake consumption |
| [Contributing](CONTRIBUTING.md) | Prerequisites, build and test, pull requests |
| [Changelog](CHANGELOG.md) | Notable changes by version |
| [Agent guide](AGENTS.md) | Contributor and agent rules, and the routing table |

## License

[MIT](LICENSE).
