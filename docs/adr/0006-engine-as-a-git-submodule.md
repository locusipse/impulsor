# ADR 0006 — centurion-engine as a git submodule until both repositories are public

**Status** · Superseded by [ADR 0008](0008-library-and-single-session-cli.md) on 2026-12-07.
Accepted by the owner on 2026-12-07, recording a decision
made on 2026-11-30 (the commit that added the submodule) in
[docs/engine.md](../engine.md#the-engine-dependency), in
[cmake/dependencies.cmake](../../cmake/dependencies.cmake) and in the
agent guide's rules ([AGENTS.md](../../AGENTS.md#rules)).

## Context

impulsor follows centurion-engine's dependency policy: packages are pinned
release archives, vendored and never modified; never `find_package`,
submodules or git sources. impulsor is built on the engine
([ADR 0003](0003-engine-history-is-the-evidence.md)), which was still being
extracted from Centurion and published no releases, and impulsor needed
engine changes as they landed.

## Decision

Until both repositories are public, the engine is a **git submodule** at
`extern/centurion-engine`, built from source as a CMake subproject. That is
an exception to the dependency policy, which otherwise allows only pinned
release archives and never submodules. The owner chose it on 2026-11-30 so
the two can change together while the engine is still being extracted.
Once the engine publishes releases, it moves to a pinned release archive
like every other package.

## Consequences

- Clones need `--recurse-submodules` (or `git submodule update --init`).
- The pin is one commit, recorded in [docs/engine.md](../engine.md) and
  bumped in its own change; the workspace's `make pins` checks it.
- The top-level build adds the engine with
  `add_subdirectory(... EXCLUDE_FROM_ALL SYSTEM)`, and packages both
  repositories pin are added once
  ([docs/engine.md](../engine.md#how-it-builds)).

## References

- [docs/engine.md](../engine.md).
- [cmake/dependencies.cmake](../../cmake/dependencies.cmake).
- Commit `8cd79e2` (2026-11-30), "build: add centurion-engine as a git
  submodule".
