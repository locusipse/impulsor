# The engine dependency

impulsor runs on [centurion-engine](https://github.com/locusipse/centurion-engine).
Until both repositories are public, the engine is a **git submodule** at
`extern/centurion-engine`, built from source as a CMake subproject. That is
an exception to the dependency policy in
[cmake/dependencies.cmake](../cmake/dependencies.cmake), which otherwise
allows only pinned release archives and never submodules. The owner chose it
on 2026-11-30 so the two can change together while the engine is still being
extracted. Once the engine publishes releases, it moves to a pinned release
archive like every other package.

**Pinned:** `511fb96`, the engine's `master` on 2026-12-07 (the engine's
spec anchor and ADR-0033, the engine boundary, merged as
[PR #102](https://github.com/locusipse/centurion-engine/pull/102)). Newest
surface: `lua-5.5-v11`. The scenarios stay on `lua-5.5-v5`, which the engine
still serves. Bump the pin in its own change.

What the bump from `24a7d9f` brought, as it touches impulsor:

- Engine migrations 0009 to 0012 (Lua modules, the effect log, Lua
  activities, child grants), which apply when impulsor opens its database.
- Two new Lua surfaces: `lua-5.5-v10`, workflows that load Lua modules
  frozen with the definition
  ([ADR-0029](https://github.com/locusipse/products/blob/main/centurion/adrs/centurion-engine-0029-lua-modules-frozen-with-the-run.md)),
  and `lua-5.5-v11`, child runs that name the grants they keep
  ([ADR-0030](https://github.com/locusipse/products/blob/main/centurion/adrs/centurion-engine-0030-capabilities-and-grants-on-the-run.md)
  §2). The scenarios use neither yet.
- Lua activities over capabilities, retried call by call
  ([ADR-0031](https://github.com/locusipse/products/blob/main/centurion/adrs/centurion-engine-0031-lua-activities-over-capabilities.md),
  now built), and the effect log, which records every capability call beside
  the history
  ([ADR-0032](https://github.com/locusipse/products/blob/main/centurion/adrs/centurion-engine-0032-the-effect-log.md)).
  impulsor's activities are native and make no capability calls, so it uses
  neither yet.
- A fix in the engine's async scopes: a scope's joiner is woken under its
  lock, so a joiner can no longer destroy the scope before the wake-up runs.
- Decisions on paper only: ADR-0033, the engine boundary (nothing specific to
  AI in the engine), and ADR-0026, an on-demand daemon that retires when
  idle, proposed.

The bump from `65ba476` (ADR-0030) brought:

- **Capability grants
  ([ADR-0030](https://github.com/locusipse/products/blob/main/centurion/adrs/centurion-engine-0030-capabilities-and-grants-on-the-run.md)).**
  A run must hold a grant for every capability an activity's contract
  requires, or the activity fails with `capability_not_granted` without
  running. impulsor's activities require `impulsor.terminal`,
  `impulsor.host.codex` and `impulsor.machine`, so every run impulsor
  starts requests them (`activities::grants()`). A run started on an older
  engine holds no grants, so resuming one fails its next activity this way.
- Engine migration 0008 (`run_capability_grants`,
  `workflow_bundle_grants`), which applies when impulsor opens its database.
- The shared daemon's transport and client (ADR-0014, ADR-0027), shared
  command families (ADR-0025) and remote workers (ADR-0028). impulsor uses
  none of them yet.

The bump from `cbdf7db` (ADR-0013) brought:

- ADRs 0014 to 0024: the shared daemon, child workflows and fan-out
  (`lua-5.5-v6`), evaluation leases, lanes, call options and failures as
  values (`v7`), durable timers (`v8`), signals (`v9`), deduplicated starts
  and exclusive keys, and proven overruns settling in full.
- Engine migrations 0002 to 0007 in the database file; they apply when
  impulsor opens it. Impulsor's own series (`_impulsor_migrations`) is
  unchanged.
- Three new run statuses (`waiting_children`, `waiting_timer`,
  `waiting_signal`), which the viewer names.
- A worker completion larger than its attempt's result reservation now
  fails the activity with `result_exceeds_reservation` (engine PR #73).
  Before, it committed and left the reservation held. The engine's default
  budget reserves 256 KiB for each attempt and 1 MiB of results for a
  run, less than one scrollback capture, so `impulsor run` now sets the
  byte classes of its budget too ([architecture 3.1](https://github.com/locusipse/products/blob/main/impulsor/architecture/architecture.md#31-scenarios-lua)).

## Cloning and updating

```sh
git clone --recurse-submodules git@github.com:locusipse/impulsor.git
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
