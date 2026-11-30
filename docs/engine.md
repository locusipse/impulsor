# The engine dependency

herdr-prompter runs on [centurion-engine](https://github.com/rdrsss/centurion-engine).
Until both repositories are public, the engine is a **git submodule** at
`extern/centurion-engine`, built from source as a CMake subproject. That is
an exception to the dependency policy in
[cmake/dependencies.cmake](../cmake/dependencies.cmake), which otherwise
allows only pinned release archives and never submodules. The owner chose it
on 2026-11-30 so the two can change together while the engine is still being
extracted. Once the engine publishes releases, it moves to a pinned release
archive like every other package.

## Cloning and updating

```sh
git clone --recurse-submodules git@github.com:rdrsss/herdr-prompter.git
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

Pin a commit that is on the engine's `master`, or on an open engine PR that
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
- `CENTURION_ENGINE_SANITIZER` follows `HERDR_PROMPTER_SANITIZER`, so the
  ASan and TSan presets instrument the engine too.

Targets link the engine through its aliases, such as
`centurion_engine::runtime`. The architecture check treats them as third
party. The `prompter` binary's tests check that the linked engine serves
the Lua surface scenarios are written for (`lua-5.5-v5`).

## CI

The engine repository is private, so CI checks the submodule out with a
token: a fine-grained personal access token with read access to the
contents of both repositories, stored in this repository as the Actions
secret `CENTURION_ENGINE_TOKEN`. Without it, checkout fails at the
submodule.
