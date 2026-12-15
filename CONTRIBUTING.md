# Contributing to impulsor

The organization's code of conduct and security policy apply; GitHub links
them from this repository.

## Prerequisites

The validated toolchain and its versions are in
[docs/toolchain.md](docs/toolchain.md): CMake 4.5 or newer, LLVM clang 23 or
newer with its own libc++, Ninja, Doxygen and, for the libghostty-vt backend,
Zig 0.17.1 exactly (the pin is `IMPULSOR_ZIG_VERSION` in
[cmake/dependencies.cmake](cmake/dependencies.cmake)). On Linux the backend is
off and Zig is not needed ([scripts/linux/README.md](scripts/linux/README.md)).

Clone with `--recurse-submodules`: centurion-engine is a git submodule at
`extern/centurion-engine` ([docs/engine.md](docs/engine.md)). Run
`make git-setup` once in a fresh clone so Git does not rewrite the line
endings of the vendored sources; never stage a file under `vendor/` that shows
as modified.

Running a scenario against the real apps needs herdr 0.8.2 or newer, Codex and
Claude Code. The unit tests need none of them. Do not start live Codex, Claude
Code or herdr runs for a change without a maintainer's go-ahead; the tests use
fakes and fixtures.

## Build and test

Run the commands under "verify before reporting done" in
[AGENTS.md](AGENTS.md#workflow) before pushing. They are the gate: CI does
not run by itself.

```sh
make test-all             # unit tests, test discovery, format check, documentation lint
make test PRESET=asan     # the same tests under AddressSanitizer
make fmt                  # format first-party sources
```

## Pull requests

- One logical change per pull request, on a branch named by intent
  (`feat/`, `fix/`, `ref/`, `docs/`, `test/`, `build/`).
- Write commit subjects as Conventional Commits (`feat(host): ...`) and sign
  them off (`git commit -s`).
- Fix a bug with a failing test committed first, subject starting
  `Red test:`, then the fix.
- Give the result of the verify commands in the pull request, and use the
  [template](.github/pull_request_template.md).
- Say when a change breaks compatibility: the CLI's exit codes, the evidence
  export or the scenario API ([docs/cli.md](docs/cli.md),
  [docs/scenario-api.md](docs/scenario-api.md)).
- Code follows [project-standards](https://github.com/locusipse/project-standards)
  for C++ and Lua, and the repository's own rules in [AGENTS.md](AGENTS.md#rules).

## Reporting bugs

Open an issue with your versions, your platform and a minimal reproduction.
Report security issues privately, as the security policy says, not in an
issue.
