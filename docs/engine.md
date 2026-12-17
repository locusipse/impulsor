# The engine dependency

impulsor runs on [centurion-engine](https://github.com/locusipse/centurion-engine).
Until the engine publishes releases, it is a **git submodule** at
`extern/centurion-engine`, built from source as a CMake subproject. That is
an exception to the dependency policy in
[cmake/dependencies.cmake](../cmake/dependencies.cmake), which otherwise
allows only pinned release archives and never submodules. The maintainers chose
it on 2026-11-30 so the two can change together while the engine is still being
extracted. Once the engine publishes releases, it moves to a pinned release
archive like every other package.

**Pinned:** `511fb96`, the engine's `main` on 2026-12-07 (the merge of
[PR #102](https://github.com/locusipse/centurion-engine/pull/102), which
documents the engine boundary: nothing specific to AI goes in the engine).
Newest surface: `lua-5.5-v11`. The scenarios stay on `lua-5.5-v5`, which the
engine still serves. Bump the pin in its own change.

What the bump from `24a7d9f` brought, as it touches impulsor:

- Engine migrations 0009 to 0012 (Lua modules, the effect log, Lua
  activities, child grants), which apply when impulsor opens its database.
- Two new Lua surfaces: `lua-5.5-v10`, workflows that load Lua modules
  frozen with the definition, and `lua-5.5-v11`, child runs that name the
  grants they keep. The scenarios use neither yet.
- Lua activities over capabilities, retried call by call, and the effect
  log, which records every capability call beside the history. impulsor's
  activities are native and make no capability calls, so it uses neither
  yet.
- A fix in the engine's async scopes: a scope's joiner is woken under its
  lock, so a joiner can no longer destroy the scope before the wake-up runs.
- Decisions on paper only: the engine boundary (nothing specific to AI in
  the engine), and a proposed on-demand daemon that retires when idle.

The bump from `65ba476` brought:

- **Capability grants.**
  A run must hold a grant for every capability an activity's contract
  requires, or the activity fails with `capability_not_granted` without
  running. impulsor's activities require `impulsor.terminal`,
  `impulsor.host.codex` and `impulsor.machine`, so every run impulsor
  starts requests them (`activities::grants()`). A run started on an older
  engine holds no grants, so resuming one fails its next activity this way.
- Engine migration 0008 (`run_capability_grants`,
  `workflow_bundle_grants`), which applies when impulsor opens its database.
- The shared daemon's transport and client, shared command families and
  remote workers. impulsor uses none of them yet.

The bump from `cbdf7db` brought:

- The shared daemon, child workflows and fan-out (`lua-5.5-v6`), evaluation
  leases, lanes, call options and failures as values (`v7`), durable timers
  (`v8`), signals (`v9`), deduplicated starts and exclusive keys, and proven
  overruns settling in full.
- Engine migrations 0002 to 0007 in the database file; they apply when
  impulsor opens it. Impulsor's own series (`_impulsor_migrations`) is
  unchanged.
- Three new run statuses (`waiting_children`, `waiting_timer`,
  `waiting_signal`), which the viewer names.
- A worker completion larger than its attempt's result reservation now
  fails the activity with `result_exceeds_reservation`
  ([engine PR #73](https://github.com/locusipse/centurion-engine/pull/73)).
  Before, it committed and left the reservation held. The engine's default
  budget reserves 256 KiB for each attempt and 1 MiB of results for a
  run, less than one scrollback capture, so `impulsor run` now sets the
  byte classes of its budget too.

## Cloning and updating

```sh
git clone --recurse-submodules https://github.com/locusipse/impulsor.git
# or, in an existing clone:
git submodule update --init
```

The submodule's URL is relative (`../centurion-engine.git`), so it uses the
same host and protocol as this clone's `origin`.

To move to a newer engine, check out the commit in the submodule and commit
the new pointer here, in its own change:

```sh
git -C extern/centurion-engine fetch origin
git -C extern/centurion-engine checkout <commit>
git add extern/centurion-engine
```

Pin a commit that is on the engine's `main`, or on an open engine PR that
this change depends on; say which in the PR.

## How it builds

The top-level [CMakeLists.txt](../CMakeLists.txt) adds the engine with
`add_subdirectory(... EXCLUDE_FROM_ALL SYSTEM)` after this repository's own
packages, so:

- only the engine libraries a target links are built;
- the engine's tests, lint targets and toolchain checks are skipped (it is
  not the top-level project);
- the engine's packages come from its own `vendor/`, not this one's;
- Glaze and Catch2, which both repositories pin at the same versions, are
  added once, from this repository's `vendor/`. Keep the two pins equal;
- `CENTURION_ENGINE_SANITIZER` follows `IMPULSOR_SANITIZER`, so the
  ASan and TSan presets instrument the engine too.

Targets link the engine through its aliases, such as
`centurion_engine::runtime`. The architecture check treats them as third
party. The `impulsor` binary's tests check that the linked engine serves
the Lua surface scenarios are written for (`lua-5.5-v5`).
