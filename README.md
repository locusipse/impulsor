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
`claude -p`). Why it exists, for whom and its scope are in its owning
product, Impulsor, in the private products repository
([products/impulsor/prd.md](https://github.com/locusipse/products/blob/main/impulsor/prd.md)).

## Status

Status (2026-12-09): the `impulsor` binary runs scenarios live. Planar's
T-071 campaign (five Codex chats) ran end to end on 2026-12-01, and Claude
Code chats were checked live the same day. The terminal backend is herdr;
it sits behind a small interface so another can replace it. impulsor is
being refactored into a terminal library and a single-session CLI without
the engine ([ADR 0007](https://github.com/locusipse/products/blob/main/impulsor/adrs/impulsor-0007-impulsor-owns-its-terminal-layer.md),
[ADR 0008](https://github.com/locusipse/products/blob/main/impulsor/adrs/impulsor-0008-library-and-single-session-cli.md)): steps 1 and 2
are built (the library behind the session interface, with herdr and a local
pseudo-terminal plus libghostty-vt backend), and live parity between the
backends is not yet shown. The steps and their status are in the
[spec's Direction](https://github.com/locusipse/products/blob/main/impulsor/specs/spec.md#direction).

## Getting started

From a checkout (clone with `--recurse-submodules`; see
[engine](docs/engine.md)):

```sh
make build
build/debug/bin/impulsor doctor   # herdr, Codex and Claude versions, the sessions folder, the toolchain
```

Running a scenario needs herdr (0.8.2 or newer) for the agents' panes.
[Running a campaign](docs/guides/campaigns.md) runs the campaigns in
`scenarios/` live.

From a release archive (once releases are published): download
`impulsor_<version>_<os>_<arch>.tar.gz` and check it against the release's
`checksums.txt`, unpack it, and run `bin/impulsor setup`, which links
`impulsor` into `~/.local/bin` and creates its data folder. To make an
archive for your own platform, run `make release`.

## Documentation

| Document | What it covers |
|---|---|
| [Spec](https://github.com/locusipse/products/blob/main/impulsor/specs/spec.md) | What impulsor does: requirements and acceptance tests, and the direction of the refactor |
| [Architecture](https://github.com/locusipse/products/blob/main/impulsor/architecture/architecture.md) | How it is built: components, host readers, activities, evidence, packaging, campaigns |
| [Decisions](https://github.com/locusipse/products/blob/main/impulsor/adrs/README.md) | Why choices were made |
| [CLI](docs/cli.md) | The commands, outcomes and exit codes, and the export format |
| [Scenario API](docs/scenario-api.md) | The Lua scenario API |
| [Running a campaign](docs/guides/campaigns.md) | The live campaigns in `scenarios/`: T-071, the Claude probe, T-071 on Claude Code, and the session scenarios |
| [Engine](docs/engine.md) | The engine submodule: cloning, updating, how it builds |
| [Toolchain](docs/toolchain.md) | The toolchain and CMake consumption |
| [Agent guide](AGENTS.md) | Contributor and agent rules, and the routing table |

## License

[MIT](LICENSE).
