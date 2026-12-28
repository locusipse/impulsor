# Changelog

impulsor's notable changes, by version. A release that adds a capability
(`impulsor version`) raises the minor version ([CLI](docs/cli.md)).

## 0.2.0 (unreleased)

No release has been published yet. This version covers everything on `main`
so far.

A release archive carries Zig's licence, for what Zig compiles into
libghostty-vt, and on macOS LLVM's, for the runtime libraries in `lib/`. It also
carries RE2's `util/rune.cc`, whose notice RE2's licence file does not hold.

### Added

- Codex rollout reader: tailing, indexing, turn classification and
  compressed `.jsonl.zst` rollouts ([#3](https://github.com/locusipse/impulsor/pull/3), [#4](https://github.com/locusipse/impulsor/pull/4), [#5](https://github.com/locusipse/impulsor/pull/5), [#6](https://github.com/locusipse/impulsor/pull/6)).
- Terminal backend interface with herdr behind it, and the `launch`, `send`,
  `await_turn` and `capture` activities on centurion-engine ([#8](https://github.com/locusipse/impulsor/pull/8), [#9](https://github.com/locusipse/impulsor/pull/9)).
- Lua scenario library and bundle builder; the `run`, `doctor`, `release`,
  `note`, `export`, `grade` and `view` commands ([#11](https://github.com/locusipse/impulsor/pull/11), [#12](https://github.com/locusipse/impulsor/pull/12), [#13](https://github.com/locusipse/impulsor/pull/13), [#16](https://github.com/locusipse/impulsor/pull/16), [#19](https://github.com/locusipse/impulsor/pull/19)).
- Claude Code chats through their hooks: identity, isolation, quiet, background
  agents and queued sends ([#15](https://github.com/locusipse/impulsor/pull/15), [#20](https://github.com/locusipse/impulsor/pull/20), [#27](https://github.com/locusipse/impulsor/pull/27), [#33](https://github.com/locusipse/impulsor/pull/33), [#42](https://github.com/locusipse/impulsor/pull/42)).
- Campaigns: setup and teardown as recorded steps, and `impulsor campaign` ([#25](https://github.com/locusipse/impulsor/pull/25)).
- Release archives and `impulsor setup` ([#17](https://github.com/locusipse/impulsor/pull/17)).
- Reusing a chat an earlier run left open, input-box and prompt capture, the
  generic session scenarios, and named capabilities in `impulsor version` ([#48](https://github.com/locusipse/impulsor/pull/48), [#49](https://github.com/locusipse/impulsor/pull/49), [#50](https://github.com/locusipse/impulsor/pull/50), [#51](https://github.com/locusipse/impulsor/pull/51)).
- The engine-free session library, a local backend on a pseudo-terminal and
  libghostty-vt, session recording, and the consumer build
  (`IMPULSOR_LIBRARY_ONLY`) ([#65](https://github.com/locusipse/impulsor/pull/65), [#66](https://github.com/locusipse/impulsor/pull/66), [#67](https://github.com/locusipse/impulsor/pull/67), [#68](https://github.com/locusipse/impulsor/pull/68), [#69](https://github.com/locusipse/impulsor/pull/69)).

### Changed

- Renamed to impulsor ([#55](https://github.com/locusipse/impulsor/pull/55)).
- Every run requests the engine's capability grants ([#57](https://github.com/locusipse/impulsor/pull/57)).

### Fixed

- Codex records are ordered by ordinal, since their times can tie ([#80](https://github.com/locusipse/impulsor/pull/80)).
- A checkout with a version tag builds libghostty-vt ([#84](https://github.com/locusipse/impulsor/pull/84)).
- Release archives carry the licence notices of every linked third-party package.
