# impulsor

This repository is public (MIT). Contributions follow
[CONTRIBUTING.md](CONTRIBUTING.md); the code of conduct and security policy
are the organization's, in its public `.github` repository. This guide routes
only to documents in this repository or public ones.

Scenario tests of the real interactive apps (Codex, Claude Code) through
[herdr](https://herdr.dev), on [centurion-engine](https://github.com/locusipse/centurion-engine),
until the refactor under way: impulsor becomes a terminal library and a
single-session CLI without the engine, with its own terminal layer on
libghostty-vt instead of herdr. Done: the engine-free session library, its
herdr and local (pty and libghostty-vt) backends, and the consumer build
(`IMPULSOR_LIBRARY_ONLY`, `impulsor::session_library`). Left: a CLI without
the engine, then removing herdr and `extern/centurion-engine`
([README status](README.md#status)).
C++26 with named modules and `import std`, built with CMake presets, laid out
like centurion-engine.

Scope: interactive apps only; impulsor launches no headless run (`codex exec`,
`claude -p`). It watches and records the apps as a person meets them, and
never answers an approval.

Code comments, help texts and test names state the reason in words. They
cite no decision record, requirement or design-note section by number: the
maintainers keep those documents outside this repository, so a reader could
not resolve the citation. The behaviour
that scripts and graders depend on is in [docs/cli.md](docs/cli.md) and
[docs/scenario-api.md](docs/scenario-api.md); the code's contracts are the
`///` comments of each `.cppm`.

## Context routing table

| If the work is about… | Read first |
|---|---|
| The commands, outcomes and exit codes, the export envelope and the reference grader (the CLI contract) | [docs/cli.md](docs/cli.md) |
| The Lua scenario API | [docs/scenario-api.md](docs/scenario-api.md) |
| Running the live campaigns in `scenarios/` (`t071`, the Claude probe, `t071` on Claude Code; maintainer records): variables, setup, teardown | [docs/guides/campaigns.md](docs/guides/campaigns.md) |
| The shipped session scenarios (launch, send, capture) | [scenarios/session/README.md](scenarios/session/README.md) |
| The session interface the driver uses (`host`, `terminal_host` over any terminal backend) | [src/session/session.cppm](src/session/session.cppm) |
| The libghostty-vt wrapper (the local backend's terminal emulation), its vendoring and Zig build | [src/session/vt/vt.cppm](src/session/vt/vt.cppm), [docs/toolchain.md](docs/toolchain.md), [vendor/README.md](vendor/README.md) |
| The pseudo-terminal layer of the local backend (a program on a pty: spawn, read, write, resize, signal, reap) and the scripted probe its tests start | [src/session/pty/pty.cppm](src/session/pty/pty.cppm), [src/tools/session_probe/main.cpp](src/tools/session_probe/main.cpp) |
| The local host (`session::host` on a pseudo-terminal and libghostty-vt): sessions, the I/O thread, events and subscriptions, derived status, processes, signals | [src/session/local/local.cppm](src/session/local/local.cppm) |
| Recording a local session and replaying an asciicast | [src/session/recording/recording.cppm](src/session/recording/recording.cppm) |
| The terminal backend: interface, ownership guard, fake, and herdr's socket API | [src/backend/backend.cppm](src/backend/backend.cppm), [src/backend/herdr/herdr.cppm](src/backend/herdr/herdr.cppm), [its schema fixture](src/backend/herdr/testdata/README.md) |
| Packaging: release archives, the C++ runtime, setup | [scripts/release.sh](scripts/release.sh) |
| Building and testing on Linux (the Docker image, `scripts/linux/run.sh`) | [scripts/linux/README.md](scripts/linux/README.md) |
| The run viewer (`impulsor view`): overview, lanes, countdown, replay | [src/viewer/viewer.cppm](src/viewer/viewer.cppm) |
| The Claude Code reader: hook spool, test settings, transcript turns | [src/host/claude/claude.cppm](src/host/claude/claude.cppm) |
| The terminal library: its modules, the driver's operations, the engine-free rule | [src/driver/driver.cppm](src/driver/driver.cppm), [cmake/architecture.cmake](cmake/architecture.cmake) |
| The work of the activities (launch, send, await_turn, capture): outcomes, watching, evidence | [src/driver/driver.cppm](src/driver/driver.cppm) |
| The engine wrappers of the activities: registration, contracts, grants, the adapter, `decide`, `stop`, `precondition` | [src/activities/activities.cppm](src/activities/activities.cppm) |
| Campaigns: setup and teardown steps (fixture, host_config, release), `impulsor campaign`, and the machine module (process table, agent settings, fixture snapshots) | [docs/guides/campaigns.md](docs/guides/campaigns.md), [src/driver/machine.cpp](src/driver/machine.cpp), [src/host/machine/machine.cppm](src/host/machine/machine.cppm) |
| The scenario library and bundle builder; writing scenarios | [lua/impulsor.lua](lua/impulsor.lua), [src/scenario/scenario.cppm](src/scenario/scenario.cppm), [docs/scenario-api.md](docs/scenario-api.md) |
| The `impulsor` commands (run, campaign, doctor, release, note, export, grade), impulsor's own tables, the grader export and the reference grader | [src/cmds/impulsor/application.cppm](src/cmds/impulsor/application.cppm), [src/store/store.cppm](src/store/store.cppm), [src/evidence/evidence.cppm](src/evidence/evidence.cppm), [docs/cli.md](docs/cli.md) |
| The Codex reader's test data and its redaction | [src/host/codex/testdata/README.md](src/host/codex/testdata/README.md) |
| Contributing: prerequisites, build and test, pull requests, reporting bugs | [CONTRIBUTING.md](CONTRIBUTING.md) |
| Notable changes by version; a change that adds a capability or changes behaviour adds a line under the unreleased version | [CHANGELOG.md](CHANGELOG.md) |
| Third-party packages and the licence notices a release carries | [vendor/README.md](vendor/README.md), [cmake/licenses.cmake](cmake/licenses.cmake) |
| The engine submodule: cloning, updating, how it builds | [docs/engine.md](docs/engine.md) |
| C++ style, modules, naming, Doxygen, CMake, tests | [project-standards/cpp](https://github.com/locusipse/project-standards/tree/main/cpp) |
| Writing scenarios and the library: replay, keys, style | [project-standards/lua](https://github.com/locusipse/project-standards/tree/main/lua), then [docs/scenario-api.md](docs/scenario-api.md) |
| Toolchain and CMake consumption, including the Zig compiler pin, `IMPULSOR_VT` and `IMPULSOR_LIBRARY_ONLY` | [Local toolchain](docs/toolchain.md), [shared Zig toolchain rules](https://github.com/locusipse/project-standards/blob/main/zig/README.md#toolchain-and-builds) |

## Raising a need

Open an issue or a pull request in this repository
([CONTRIBUTING.md](CONTRIBUTING.md)). Maintainers who track a change in their
own planning give it a change ID, `P-<number>`; a contributor needs none.

## Rules

- Named modules and `import std;`. Modules are `impulsor.<domain>[.<name>]`,
  namespaces `impulsor::<domain>[::<name>]`.
- `snake_case` everywhere; private and protected members take a leading
  underscore; data members of plain structs a trailing one.
- Every `.cppm` starts with `@file`/`@brief`, and every exported declaration
  has a `///` contract. `make doc-lint` must pass.
- Create targets only through `impulsor_add_module()` /
  `impulsor_add_executable()` ([cmake/targets.cmake](cmake/targets.cmake)).
  Declare packages only in [cmake/dependencies.cmake](cmake/dependencies.cmake),
  pinned by release archive and SHA256, committed under `vendor/` with
  `git add -f`, and never modified. The one exception is centurion-engine,
  a git submodule until it publishes releases ([docs/engine.md](docs/engine.md)).
- **Engine-free library.** Modules marked `ENGINE_FREE` in
  `impulsor_add_module()` (backend, backend.herdr, session, session.vt, session.pty, session.local, session.recording, host.*, digest, driver)
  must not link or import centurion-engine, directly or through a module
  that does; configure fails otherwise
  ([cmake/architecture.cmake](cmake/architecture.cmake)). Engine
  code goes in `src/activities/` and above.
- Tests live next to the code as `*.t.cpp` (Catch2).
- Docs: a change to a command, an outcome or the export updates
  [docs/cli.md](docs/cli.md) in the same change; a change to the scenario
  library updates [docs/scenario-api.md](docs/scenario-api.md). A lasting
  decision is described in the pull request, and the maintainers record it as
  an ADR. This repository keeps no spec, architecture document or ADR of its
  own.
- **Safety**: no live codex, claude or herdr runs without
  the maintainer's go-ahead in that session; never read credentials; never answer
  an approval; fixtures with real content are redacted (quote structure, not
  text).

## Workflow

- Name branches as [git.md](https://github.com/locusipse/project-standards/blob/main/general/git.md#branches) says; never commit to
  `main`. Open a draft PR with [the template](.github/pull_request_template.md);
  a maintainer reviews and merges.
- A change the maintainers track carries its change ID `P-<number>` in the
  branch description (`p-<number>-`) and the PR title (`P-<number> `). A
  contributor's change needs no ID.
- Conventional commit subjects (`feat(host): …`), signed off (`git commit -s`).
- Bug fixes: commit a failing test first with a subject starting
  `Red test:`, then the fix ([git rules](https://github.com/locusipse/project-standards/blob/main/general/git.md)).

Before reporting work done, run `make test-all` (unit tests, test discovery,
format check, documentation lint) and `make test PRESET=asan`. Use `make fmt`
to format. `make cpp-lint` is advisory.
