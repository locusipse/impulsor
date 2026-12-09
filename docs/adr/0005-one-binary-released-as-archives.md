# ADR 0005 — One binary, released as archives, not a herdr plugin

**Status** · Accepted by the owner on 2026-12-07, recording a decision
made on 2026-12-01 in [docs/handoff.md](https://github.com/locusipse/product-workbench/blob/main/records/impulsor/2026-11-30-handoff.md#3-decisions-made-and-why), as decision D12, "Superseded 2026-12-01", and
in the design document's packaging section as "owner decision,
2026-12-01" (now [architecture 3.12](../architecture.md#312-packaging)).
Supersedes the original D12 (a herdr plugin and GitHub releases).

## Context

Users of impulsor should need no toolchain, and the same binary should
serve CI (the reason recorded with D12). The original plan distributed
impulsor as a herdr plugin as well as GitHub releases: a `[[build]]` step
downloading and verifying the release tarball, and `setup` linking it onto
PATH. herdr is only the terminal backend in use today
([ADR 0001](0001-herdr-terminal-backend.md)), and another backend may
replace it.

## Decision

GitHub releases only, not a herdr plugin; herdr is just the current
terminal backend (D12 as superseded on 2026-12-01). One binary, `impulsor`,
with the engine, the activities and the Lua library embedded, released as
tarballs for macOS and Linux (`amd64`/`arm64`) with `checksums.txt`.

## Consequences

- `scripts/release.sh` (`make release`) builds the `dist` preset and writes
  the archive and its checksum line; `impulsor setup` links the binary
  onto PATH and creates the data folder
  ([architecture 3.12](../architecture.md#312-packaging)).
- The viewer is `impulsor view`, not a herdr plugin pane (D8 as superseded
  on 2026-12-01).
- The herdr plugin manifest and its CI check were dropped (commit
  `d459f6c`, 2026-12-01). Release CI was removed with GitHub Actions, so
  archives are built on each platform's machine.
- When releases are published is the owner's call, not this ADR's.

## References

- [docs/handoff.md](https://github.com/locusipse/product-workbench/blob/main/records/impulsor/2026-11-30-handoff.md#3-decisions-made-and-why), D8 and D12;
  [section 10](https://github.com/locusipse/product-workbench/blob/main/records/impulsor/2026-11-30-handoff.md#10-definition-of-done-for-v1), item 4.
- [docs/architecture.md 3.12](../architecture.md#312-packaging).
- [scripts/release.sh](../../scripts/release.sh).
