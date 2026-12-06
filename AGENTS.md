# impulsor

Scenario tests of the real interactive apps (Codex, Claude Code) through
[herdr](https://herdr.dev), on [centurion-engine](https://github.com/locusipse/centurion-engine).
C++26 with named modules and `import std`, built with CMake presets, laid out
like centurion-engine.

Scope: interactive apps only. Loops you own and run yourself, and headless
evaluation, belong to Centurion
([direction](https://github.com/locusipse/centurion/blob/main/docs/direction.md)).

## Context routing table

| If the work is about… | Read first |
|---|---|
| History: the original build brief (workstreams, safety rules, early decisions) | [docs/handoff.md](docs/handoff.md) |
| Components, host readers, outcomes, evidence | [docs/design.md](docs/design.md) |
| Requirements R1–R24 and their acceptance tests | [docs/requirements.md](docs/requirements.md) |
| The Lua scenario API | [docs/scenario-api.md](docs/scenario-api.md) |
| The terminal backend: interface, ownership guard, fake, and herdr's socket API | [src/backend/backend.cppm](src/backend/backend.cppm), [src/backend/herdr/herdr.cppm](src/backend/herdr/herdr.cppm), [its schema fixture](src/backend/herdr/testdata/README.md) |
| Packaging: release archives, the C++ runtime, setup | [scripts/release.sh](scripts/release.sh), [design 3.12](docs/design.md#312-packaging) |
| Building and testing on Linux (the Docker image, `scripts/linux/run.sh`) | [scripts/linux/README.md](scripts/linux/README.md) |
| The run viewer (`impulsor view`): overview, lanes, countdown, replay | [src/viewer/viewer.cppm](src/viewer/viewer.cppm), [design 3.10](docs/design.md#310-viewer) |
| The Claude Code reader: hook spool, test settings, transcript turns | [src/host/claude/claude.cppm](src/host/claude/claude.cppm), [design 3.4](docs/design.md#34-host-readers) |
| The activities (launch, send, await_turn, capture): contracts, outcomes, watching, evidence | [src/activities/activities.cppm](src/activities/activities.cppm), [design 3.2](docs/design.md#32-activities) |
| Campaigns: setup and teardown steps (fixture, host_config, release), `impulsor campaign`, and the machine module (process table, agent settings, fixture snapshots) | [design 3.13](docs/design.md#313-campaign-setup-and-teardown), [src/activities/machine.cpp](src/activities/machine.cpp), [src/host/machine/machine.cppm](src/host/machine/machine.cppm) |
| The scenario library and bundle builder; writing scenarios | [lua/impulsor.lua](lua/impulsor.lua), [src/scenario/scenario.cppm](src/scenario/scenario.cppm), [docs/scenario-api.md](docs/scenario-api.md) |
| The `impulsor` commands (run, campaign, doctor, release, note, export, grade), impulsor's own tables, the grader export and the reference grader | [src/cmds/impulsor/application.cppm](src/cmds/impulsor/application.cppm), [src/store/store.cppm](src/store/store.cppm), [src/evidence/evidence.cppm](src/evidence/evidence.cppm), [design 3.6](docs/design.md#36-evidence) and [3.11](docs/design.md#311-cli) |
| The Codex reader's test data and its redaction | [src/host/codex/testdata/README.md](src/host/codex/testdata/README.md) |
| Third-party packages | [vendor/README.md](vendor/README.md) |
| The engine submodule: cloning, updating, how it builds | [docs/engine.md](docs/engine.md) |
| C++ style, modules, naming, Doxygen, CMake, tests | [project-standards/cpp](https://github.com/locusipse/project-standards/tree/main/cpp) |
| Writing scenarios and the library: replay, keys, style | [project-standards/lua](https://github.com/locusipse/project-standards/tree/main/lua), then [docs/scenario-api.md](docs/scenario-api.md) |
| Toolchain | centurion-engine's `docs/toolchain.md`, which this repo follows |
| Raising a need, handing off work, or items addressed to this repository | [Planar's inbox](https://github.com/locusipse/products/tree/main/planar/inbox), per [the inbox pattern](https://github.com/locusipse/project-standards/blob/main/general/inbox.md) |

## Owning product and inbox

Planar owns this repository ([product map](https://github.com/locusipse/products/blob/main/AGENTS.md#product-map)). To raise a need or hand
off work, add a file to [Planar's inbox](https://github.com/locusipse/products/tree/main/planar/inbox) in the products repository.
Before starting work, check that inbox for items addressed to this
repository. How it works: [the inbox pattern](https://github.com/locusipse/project-standards/blob/main/general/inbox.md).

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
  a git submodule until both repositories are public ([docs/engine.md](docs/engine.md)).
- Tests live next to the code as `*.t.cpp` (Catch2).
- **Safety** (handoff section 9): no live codex, claude or herdr runs without
  the owner's go-ahead in that session; never read credentials; never answer
  an approval; fixtures with real content are redacted (quote structure, not
  text).

## Workflow

- Branch by intent (`feat/`, `fix/`, `docs/`, `chore/`); never commit to
  `main`. Open a draft PR with [the template](.github/pull_request_template.md);
  the owner reviews and merges.
- Conventional commit subjects (`feat(host): …`), signed off (`git commit -s`).
- Bug fixes: commit a failing test first with a subject starting
  `Red test:`, then the fix ([git rules](https://github.com/locusipse/project-standards/blob/main/general/git.md)).

Before reporting work done, run `make test-all` (unit tests, test discovery,
format check, documentation lint) and `make test PRESET=asan`. Use `make fmt`
to format. `make cpp-lint` is advisory.
