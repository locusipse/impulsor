# impulsor

Scenario tests of the real interactive apps (Codex, Claude Code) through
[herdr](https://herdr.dev), on [centurion-engine](https://github.com/locusipse/centurion-engine),
until the refactor ([ADR 0008](https://github.com/locusipse/products/blob/main/impulsor/adrs/impulsor-0008-library-and-single-session-cli.md)):
impulsor becomes a terminal library and a single-session CLI without the
engine, with its own terminal layer on libghostty-vt instead of herdr
([ADR 0007](https://github.com/locusipse/products/blob/main/impulsor/adrs/impulsor-0007-impulsor-owns-its-terminal-layer.md)).
C++26 with named modules and `import std`, built with CMake presets, laid out
like centurion-engine.

Scope: interactive apps only; impulsor launches no headless run
([spec](https://github.com/locusipse/products/blob/main/impulsor/specs/spec.md#what-impulsor-does)). Why, for whom and the scope
boundary are the owning product's
([products/impulsor/prd.md](https://github.com/locusipse/products/blob/main/impulsor/prd.md)).

## Context routing table

| If the work is about… | Read first |
|---|---|
| What impulsor does: its behaviour, requirements R1–R24 and their acceptance tests | [the spec](https://github.com/locusipse/products/blob/main/impulsor/specs/spec.md), in products (its's anchor; it links the documents below that hold one area each) |
| The commands, outcomes and exit codes, the export envelope and the reference grader (the CLI contract) | [docs/cli.md](docs/cli.md) |
| The Lua scenario API | [docs/scenario-api.md](docs/scenario-api.md) |
| Running the live campaigns in `scenarios/` (T-071, the Claude probe, T-071 on Claude Code): variables, setup, teardown | [docs/guides/campaigns.md](docs/guides/campaigns.md) |
| The shipped session scenarios (launch, send, capture) | [scenarios/session/README.md](scenarios/session/README.md) |
| How it is built: components, host readers, activities, evidence, packaging, campaigns | [the architecture](https://github.com/locusipse/products/blob/main/impulsor/architecture/architecture.md), in products |
| The target and the refactor: the terminal library, what stays, what is recut, what moves to Centurion, the five steps | [the spec, Direction](https://github.com/locusipse/products/blob/main/impulsor/specs/spec.md#direction), [architecture 5](https://github.com/locusipse/products/blob/main/impulsor/architecture/architecture.md#5-target-the-terminal-library); the steps' order and status in [products/impulsor/prd.md](https://github.com/locusipse/products/blob/main/impulsor/prd.md) |
| Why a choice was made (herdr backend, safety rules, the engine and its history, Lua bundles, distribution, the engine submodule, the own terminal layer on libghostty-vt in ADR 0007, the library and single-session CLI without the engine in ADR 0008, the session interface, local backend and Zig build in ADR 0009); adding a decision | [docs/adr/README.md](https://github.com/locusipse/products/blob/main/impulsor/adrs/README.md) |
| How the product is tested and verified | [impulsor/verification](https://github.com/locusipse/products/tree/main/impulsor/verification) |
| History: the original build brief (workstreams, safety rules, early decisions) | [the build brief](https://github.com/locusipse/product-workbench/blob/main/records/impulsor/2026-11-30-handoff.md), kept in product-workbench's records |
| Why impulsor exists, for whom, its scope, positioning and prior art, open product questions | The owning product in the private products repository: [products/impulsor/](https://github.com/locusipse/products/tree/main/impulsor) (`prd.md`, `positioning.md`, `open-questions.md`) |
| The session interface the driver uses (`host`, `terminal_host` over any terminal backend) | [src/session/session.cppm](src/session/session.cppm), [architecture 3.3](https://github.com/locusipse/products/blob/main/impulsor/architecture/architecture.md#33-terminal-backend-herdr), [ADR 0009](https://github.com/locusipse/products/blob/main/impulsor/adrs/impulsor-0009-session-interface-and-local-backend.md) |
| The libghostty-vt wrapper (the local backend's terminal emulation), its vendoring and Zig build | [src/session/vt/vt.cppm](src/session/vt/vt.cppm), [docs/toolchain.md](docs/toolchain.md), [vendor/README.md](vendor/README.md) |
| The pseudo-terminal layer of the local backend (a program on a pty: spawn, read, write, resize, signal, reap) and the scripted probe its tests start | [src/session/pty/pty.cppm](src/session/pty/pty.cppm), [src/tools/session_probe/main.cpp](src/tools/session_probe/main.cpp), [ADR 0009](https://github.com/locusipse/products/blob/main/impulsor/adrs/impulsor-0009-session-interface-and-local-backend.md) |
| The local host (`session::host` on a pseudo-terminal and libghostty-vt): sessions, the I/O thread, events and subscriptions, derived status, processes, signals | [src/session/local/local.cppm](src/session/local/local.cppm), [ADR 0009](https://github.com/locusipse/products/blob/main/impulsor/adrs/impulsor-0009-session-interface-and-local-backend.md) |
| Recording a local session and replaying an asciicast | [src/session/recording/recording.cppm](src/session/recording/recording.cppm), [architecture 5.2](https://github.com/locusipse/products/blob/main/impulsor/architecture/architecture.md#52-construction-plan) |
| The terminal backend: interface, ownership guard, fake, and herdr's socket API | [src/backend/backend.cppm](src/backend/backend.cppm), [src/backend/herdr/herdr.cppm](src/backend/herdr/herdr.cppm), [its schema fixture](src/backend/herdr/testdata/README.md) |
| Packaging: release archives, the C++ runtime, setup | [scripts/release.sh](scripts/release.sh), [architecture 3.12](https://github.com/locusipse/products/blob/main/impulsor/architecture/architecture.md#312-packaging) |
| Building and testing on Linux (the Docker image, `scripts/linux/run.sh`) | [scripts/linux/README.md](scripts/linux/README.md) |
| The run viewer (`impulsor view`): overview, lanes, countdown, replay | [src/viewer/viewer.cppm](src/viewer/viewer.cppm), [architecture 3.10](https://github.com/locusipse/products/blob/main/impulsor/architecture/architecture.md#310-viewer) |
| The Claude Code reader: hook spool, test settings, transcript turns | [src/host/claude/claude.cppm](src/host/claude/claude.cppm), [architecture 3.4](https://github.com/locusipse/products/blob/main/impulsor/architecture/architecture.md#34-host-readers) |
| The terminal library: its modules, the driver's operations, the engine-free rule | [src/driver/driver.cppm](src/driver/driver.cppm), [cmake/architecture.cmake](cmake/architecture.cmake), [architecture 5](https://github.com/locusipse/products/blob/main/impulsor/architecture/architecture.md#5-target-the-terminal-library) |
| The work of the activities (launch, send, await_turn, capture): outcomes, watching, evidence | [src/driver/driver.cppm](src/driver/driver.cppm), [architecture 3.2](https://github.com/locusipse/products/blob/main/impulsor/architecture/architecture.md#32-activities) |
| The engine wrappers of the activities: registration, contracts, grants, the adapter, `decide`, `stop`, `precondition` | [src/activities/activities.cppm](src/activities/activities.cppm), [architecture 3.2](https://github.com/locusipse/products/blob/main/impulsor/architecture/architecture.md#32-activities) |
| Campaigns: setup and teardown steps (fixture, host_config, release), `impulsor campaign`, and the machine module (process table, agent settings, fixture snapshots) | [architecture 3.13](https://github.com/locusipse/products/blob/main/impulsor/architecture/architecture.md#313-campaign-setup-and-teardown), [src/driver/machine.cpp](src/driver/machine.cpp), [src/host/machine/machine.cppm](src/host/machine/machine.cppm) |
| The scenario library and bundle builder; writing scenarios | [lua/impulsor.lua](lua/impulsor.lua), [src/scenario/scenario.cppm](src/scenario/scenario.cppm), [docs/scenario-api.md](docs/scenario-api.md) |
| The `impulsor` commands (run, campaign, doctor, release, note, export, grade), impulsor's own tables, the grader export and the reference grader | [src/cmds/impulsor/application.cppm](src/cmds/impulsor/application.cppm), [src/store/store.cppm](src/store/store.cppm), [src/evidence/evidence.cppm](src/evidence/evidence.cppm), [docs/cli.md](docs/cli.md), [architecture 3.6](https://github.com/locusipse/products/blob/main/impulsor/architecture/architecture.md#36-evidence) and [3.11](https://github.com/locusipse/products/blob/main/impulsor/architecture/architecture.md#311-cli) |
| The Codex reader's test data and its redaction | [src/host/codex/testdata/README.md](src/host/codex/testdata/README.md) |
| Third-party packages | [vendor/README.md](vendor/README.md) |
| The engine submodule: cloning, updating, how it builds | [docs/engine.md](docs/engine.md) |
| C++ style, modules, naming, Doxygen, CMake, tests | [project-standards/cpp](https://github.com/locusipse/project-standards/tree/main/cpp) |
| Writing scenarios and the library: replay, keys, style | [project-standards/lua](https://github.com/locusipse/project-standards/tree/main/lua), then [docs/scenario-api.md](docs/scenario-api.md) |
| Toolchain and CMake consumption, including the Zig compiler pin, `IMPULSOR_VT` and `IMPULSOR_LIBRARY_ONLY` | [Local toolchain](docs/toolchain.md), [shared Zig toolchain rules](https://github.com/locusipse/project-standards/blob/main/zig/README.md#toolchain-and-builds) |
| Raising a need, handing off work, or items addressed to this repository | [Impulsor's inbox](https://github.com/locusipse/products/tree/main/impulsor/inbox), per [the inbox pattern](https://github.com/locusipse/workspace/blob/main/docs/inbox.md) |

## Owning product and inbox

Impulsor owns this repository ([product map](https://github.com/locusipse/products/blob/main/AGENTS.md#product-map)).
To raise a need or hand off work, add a file to
[Impulsor's inbox](https://github.com/locusipse/products/tree/main/impulsor/inbox) in the products repository.
Before starting work, check that inbox for items addressed to this
repository. How it works: [the inbox pattern](https://github.com/locusipse/workspace/blob/main/docs/inbox.md).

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
  a git submodule until both repositories are public ([docs/engine.md](docs/engine.md),
  [ADR 0006](https://github.com/locusipse/products/blob/main/impulsor/adrs/impulsor-0006-engine-as-a-git-submodule.md)).
- **Engine-free library.** Modules marked `ENGINE_FREE` in
  `impulsor_add_module()` (backend, backend.herdr, session, session.vt, session.pty, session.local, host.*, digest, driver)
  must not link or import centurion-engine, directly or through a module
  that does; configure fails otherwise
  ([architecture 5.2](https://github.com/locusipse/products/blob/main/impulsor/architecture/architecture.md#52-construction-plan)). Engine
  code goes in `src/activities/` and above.
- Tests live next to the code as `*.t.cpp` (Catch2).
- Docs: the [spec](https://github.com/locusipse/products/blob/main/impulsor/specs/spec.md)
  states behaviour, the architecture how it is built, ADRs why. They moved
  to products in change P-53 (2026-12-10); this repository keeps none of its
  own. A change to behaviour, a command or the export updates the spec there,
  as its own pull request with the same change ID, or
  [docs/cli.md](docs/cli.md) here in the same change; a lasting decision gets
  an ADR there.
- **Safety** ([ADR 0002](https://github.com/locusipse/products/blob/main/impulsor/adrs/impulsor-0002-safety-rules.md), from handoff
  section 9): no live codex, claude or herdr runs without
  the owner's go-ahead in that session; never read credentials; never answer
  an approval; fixtures with real content are redacted (quote structure, not
  text).

## Workflow

- Name branches as [git.md](https://github.com/locusipse/project-standards/blob/main/general/git.md#branches) says; never commit to
  `main`. Open a draft PR with [the template](.github/pull_request_template.md);
  the owner reviews and merges.
- Every change starts with a proposal in products: a pull request that adds
  a file under its `proposals/`. That pull request's number is the change ID
  `P-<number>`. Every branch and pull request of the change carries it: the branch
  description starts `p-<number>-` and the PR title starts `P-<number> `
  ([changes](https://github.com/locusipse/workspace/blob/main/docs/changes.md)).
- Conventional commit subjects (`feat(host): …`), signed off (`git commit -s`).
- Bug fixes: commit a failing test first with a subject starting
  `Red test:`, then the fix ([git rules](https://github.com/locusipse/project-standards/blob/main/general/git.md)).

Before reporting work done, run `make test-all` (unit tests, test discovery,
format check, documentation lint) and `make test PRESET=asan`. Use `make fmt`
to format. `make cpp-lint` is advisory.
