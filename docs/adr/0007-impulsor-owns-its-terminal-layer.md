# ADR 0007 — impulsor owns its terminal layer: a pseudo-terminal with libghostty-vt

**Status** · Accepted by the owner on 2026-12-07: the owner's decision in
the session of 2026-12-07, recorded in products
[impulsor/inbox/2026-12-06-impulsor-own-terminal-runner.md](https://github.com/locusipse/products/blob/main/impulsor/inbox/2026-12-06-impulsor-own-terminal-runner.md)
and
[centurion/inbox/2026-12-06-process-execution-through-impulsor.md](https://github.com/locusipse/products/blob/main/centurion/inbox/2026-12-06-process-execution-through-impulsor.md),
and accepted in the products pull request docs/triage-runner-items. It
confirms the owner's decisions of 2026-12-06 on the terminal backend in the
first item. Supersedes [ADR 0001](0001-herdr-terminal-backend.md).

## Context

[ADR 0001](0001-herdr-terminal-backend.md) made herdr the terminal backend,
behind an interface, from the original build brief. impulsor speaks herdr's
socket API directly and pins a herdr protocol, and that protocol changed
from 0.7.x to 0.9.x within months
([architecture 3.3](../architecture.md#33-terminal-backend-herdr)).

On 2026-12-06 the owner decided that impulsor owns its terminal layer
(first inbox item, "The terminal backend"). On 2026-12-07 the owner
confirmed those decisions and made impulsor the library that holds all the
terminal work, which a Centurion capability links
([ADR 0008](0008-library-and-single-session-cli.md)). The terminal layer is
therefore no longer only a test driver's backend: Centurion's headless
Claude Code and Codex calls, and other agent command-line tools, will run
through it.

libghostty-vt reached 1.0 with a stable C interface on 2026-11-06. It is MIT
licensed and ships a CMake package
([announcement](https://mitchellh.com/writing/libghostty-1-0)). It emulates
a terminal and does nothing else: it starts no process and records nothing.

## Decision

- **impulsor owns its terminal layer** and stops depending on herdr's
  socket API.
- **Terminal emulation comes from libghostty-vt.**
- **impulsor stays in C++.** The layer around libghostty-vt is written in
  impulsor: starting the program on a pseudo-terminal, supervising it, the
  event stream, hooks and the recorder.
- **Sessions are recorded and can be replayed.**
- **Hooks and observability are the point.** A session emits events that
  automation can subscribe to.
- **herdr goes in steps.** The libghostty-vt backend is added beside herdr,
  and the scenarios run against both until they agree (refactor step 2 in
  [ADR 0008](0008-library-and-single-session-cli.md)). herdr is removed
  after the engine (step 5).

## Consequences

- The `terminal` interface of
  [architecture 3.3](../architecture.md#33-terminal-backend-herdr) gets a
  second implementation. Until step 5, herdr stays the backend that runs
  today, with its version pin and protocol check.
- Once herdr is removed, its churn stops being a risk; libghostty-vt's C
  interface is the dependency to watch instead. How libghostty-vt is pinned
  and built follows the dependency rules in
  [AGENTS.md](../../AGENTS.md#rules); this ADR settles nothing more about
  it.
- The safety rules of [ADR 0002](0002-safety-rules.md) stand.
- Still open, and not decided here:
  - whether a session may be sent input that answers an approval or
    permission prompt (ADR 0002 says impulsor never answers one);
  - which platforms the pseudo-terminal layer supports first;
  - the technical points the 2026-12-06 item proposed: the shape of the
    session interface, asciicast v3 as the recording format, replay by
    snapshot, the list of events, a thin wrapper of impulsor's own around
    libghostty-vt, and structured output as the main channel for headless
    calls.

## References

- The owner's decision of 2026-12-07 and the decisions of 2026-12-06, in
  the two products inbox items named in the status line.
- [ADR 0001](0001-herdr-terminal-backend.md), which this supersedes;
  [ADR 0008](0008-library-and-single-session-cli.md), the library and the
  refactor steps.
- [docs/architecture.md 3.3](../architecture.md#33-terminal-backend-herdr)
  (today's backend) and
  [the target](../architecture.md#5-target-the-terminal-library).
- [src/backend/backend.cppm](../../src/backend/backend.cppm),
  [src/backend/herdr/herdr.cppm](../../src/backend/herdr/herdr.cppm).
