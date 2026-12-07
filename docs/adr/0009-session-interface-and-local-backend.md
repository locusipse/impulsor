# ADR 0009 — Step 2: a session interface, a local backend on libghostty-vt, built on macOS first

**Status** · Accepted by the owner on 2026-12-07: the owner's answers in the
session of 2026-12-07 to the points that
[ADR 0007](0007-impulsor-owns-its-terminal-layer.md) and
[ADR 0008](0008-library-and-single-session-cli.md) left open for step 2.
The structural choices under "Decision note" follow from those answers and
are this ADR's own. It settles the points ADR 0007 and ADR 0008 list as open
for platforms, the session interface, the recording format and the build,
and leaves those two ADRs as they are.

## Context

Step 2 of [ADR 0008](0008-library-and-single-session-cli.md) adds the
libghostty-vt backend beside herdr, and the scenarios run against both until
they agree. [ADR 0007](0007-impulsor-owns-its-terminal-layer.md) decided that
impulsor owns its terminal layer but left open which platforms come first,
the shape of the session interface, the recording format, the event list,
replay by snapshot and how libghostty-vt is built.

Today the driver talks to `backend::terminal`, which mirrors herdr's
workspace, tab and pane model and returns text, with no resize, no kill, no
snapshot and no events
([architecture 3.3](../architecture.md#33-terminal-backend-herdr)).
libghostty-vt is a C library that emulates a terminal and nothing else. It
starts no process and records nothing. It is built with Zig; its 1.0.2
release ships a source archive and a dependency archive.

## Decision

1. **macOS first.** impulsor builds and tests the pseudo-terminal layer on
   macOS arm64 now. The code stays POSIX so Linux can follow, but step 2
   neither claims nor tests Linux. The Linux Docker run keeps building what
   it builds today and verifies nothing of step 2.
2. **A new session interface.** It has the operations a terminal program
   needs: spawn, send input, resize, read the screen, take a snapshot,
   subscribe to events and kill. herdr is adapted behind it as the first
   implementation, and a local backend (a pseudo-terminal plus libghostty-vt)
   is the second. The driver moves onto the interface. herdr stays the
   default for the CLI and for the live scenarios until the owner's live
   runs show the two agree.
3. **Recording is asciicast v3.** It holds the raw output bytes with their
   timings and plays in the standard asciinema player. impulsor's own
   events go in the same file, as the format allows. Replay feeds the
   recorded bytes back through libghostty-vt.
4. **libghostty-vt is vendored and built with Zig.** It follows impulsor's
   dependency rule: the pinned 1.0.2 release archive with its SHA256 under
   `vendor/`, declared in `cmake/dependencies.cmake`, never modified. CMake
   builds it with **Zig 0.17.1, exactly**: configure fails on any other Zig
   version, and the toolchain document records the pin. Zig is an accepted
   build-time dependency, for every preset and for distribution builds.
5. **Input that answers an approval stays forbidden.**
   [ADR 0002](0002-safety-rules.md) holds in step 2: impulsor never answers
   an approval or permission prompt. The local backend's automatic replies
   to terminal queries (device attributes, cursor position) are escape
   sequences the emulator owes the program, not answers to an approval.

### Decision note: where the interface lives

The session interface and both backends live in a new domain, `session`, at
`src/session/`, beside `src/backend/`. `backend/` keeps the `terminal`
interface and herdr until step 5, which removes herdr. The session domain
adapts any `backend::terminal` (herdr or the fake) and holds the local
backend, its pseudo-terminal and libghostty-vt layers and the recorder, all
marked `ENGINE_FREE`. This revises
[architecture 5.1](../architecture.md#51-the-split)'s statement that
`backend/` gains the pseudo-terminal implementation: the interface and the
new implementation sit in `session/`, and `backend/` is left alone. The
domain's value types stay in `backend/` and are re-exported by `session`
until step 5 moves them.

## Consequences

- The driver and the CLI depend on the session interface, not on
  `backend::terminal`. One behaviour changes: a Claude launch whose command
  cannot be built no longer opens a tab first. It is tested and recorded in
  the architecture.
- Local sessions do not outlive the impulsor process. Reuse across
  processes, campaigns and engine resume stay on herdr, and the CLI refuses
  them when the local backend is selected.
- The local backend's agent status is derived from quiet output and the
  foreground process. It is advisory and may disagree with herdr's. It
  never reports `blocked`: the driver's own checks for approval overlays
  remain the only detection ([ADR 0002](0002-safety-rules.md)).
- A recording written by impulsor is a standard asciicast file. Output that
  is not valid UTF-8 is not recorded losslessly in that format.
- A build of impulsor on macOS needs Zig 0.17.1, and a Homebrew upgrade of
  Zig breaks configure until the pin is moved in a later change. A cold
  build of libghostty-vt takes about two minutes per preset. The dist binary
  links libghostty-vt and its dependencies, so the archive has to carry
  their licence notices.
- Linux is not built or tested for the new layers, so a regression there
  would not show until Linux follows.
- Still open, and not decided here:
  - whether a session may be sent input that answers an approval or
    permission prompt (ADR 0002 holds until the owner decides);
  - the list of events beyond the one proposed in the 2026-12-06 inbox item,
    including libghostty-vt's OSC 7501 program-status reports as a
    candidate source;
  - replay by snapshot: libghostty-vt's snapshot format is outside its 1.0
    stable interface, so replay feeds recorded bytes until that changes;
  - which platforms follow macOS, and when;
  - how centurion pins impulsor, how a recorded session fits Centurion's
    effect log and replay, and the grant for sending input
    ([ADR 0008](0008-library-and-single-session-cli.md)).

## References

- The owner's answers of 2026-12-07 for step 2, following the products
  inbox item
  [impulsor/inbox/2026-12-06-impulsor-own-terminal-runner.md](https://github.com/locusipse/products/blob/main/impulsor/inbox/2026-12-06-impulsor-own-terminal-runner.md).
- [ADR 0002](0002-safety-rules.md), the safety rules, which stand;
  [ADR 0007](0007-impulsor-owns-its-terminal-layer.md), the terminal layer;
  [ADR 0008](0008-library-and-single-session-cli.md), the refactor steps.
- [docs/architecture.md 5](../architecture.md#5-target-the-terminal-library),
  the target and the construction plan.
- [src/backend/backend.cppm](../../src/backend/backend.cppm), the interface
  the session domain adapts.
- libghostty-vt 1.0.2 and its
  [announcement](https://mitchellh.com/writing/libghostty-1-0).
