# ADR 0008 — impulsor is a library and a single-session CLI, without centurion-engine

**Status** · Accepted by the owner on 2026-12-07: the owner's decision in
the session of 2026-12-07, recorded in products
[impulsor/inbox/2026-12-06-impulsor-own-terminal-runner.md](https://github.com/locusipse/products/blob/main/impulsor/inbox/2026-12-06-impulsor-own-terminal-runner.md)
and
[centurion/inbox/2026-12-06-process-execution-through-impulsor.md](https://github.com/locusipse/products/blob/main/centurion/inbox/2026-12-06-process-execution-through-impulsor.md),
and accepted in the products pull request docs/triage-runner-items.
Supersedes [ADR 0003](0003-engine-history-is-the-evidence.md),
[ADR 0004](0004-sandboxed-lua-scenarios-in-one-bundle.md) and
[ADR 0006](0006-engine-as-a-git-submodule.md).

## Context

impulsor was built to run full orchestrations of agent sessions (Planar's
T-071 scenarios) inside herdr. It runs them on centurion-engine: scenarios
are sandboxed Lua workflows in one bundle
([ADR 0004](0004-sandboxed-lua-scenarios-in-one-bundle.md)), every
interaction is an engine activity, and the engine's history is the evidence
([ADR 0003](0003-engine-history-is-the-evidence.md)). The engine is a git
submodule ([ADR 0006](0006-engine-as-a-git-submodule.md)).

Planar's execution has since moved to Centurion. The two inbox items of 2026-12-06
asked for one runner for terminal programs that serves both impulsor's tests
and Centurion's headless Claude Code and Codex calls, and left open where it
lives. The owner settled that on 2026-12-07, in substance: impulsor contains
all the terminal work, and a Centurion capability uses impulsor within it.
impulsor no longer needs centurion-engine; full orchestrations can still
happen, but they go through Centurion.

The code measured on 2026-12-07 is about 14,600 lines of C++. `backend/`
(the terminal interface and herdr, 2.2k lines) uses no engine; `host/`
(4.6k) uses only the engine's crypto, in 2 files; `activities/` (6.8k) are
engine activities; `scenario/`, `store/`, `evidence/`, `viewer/` and
`cmds/` (about 6k) are orchestration bound to the engine.

## Decision

1. **impulsor is a library for terminal programs.** It starts a program in
   a virtual terminal (a pseudo-terminal with libghostty-vt,
   [ADR 0007](0007-impulsor-owns-its-terminal-layer.md)), watches it, sends
   it input, stops it, records and replays the session, emits events, and
   reads the hosts and processes (the Claude Code and Codex readers, the
   machine reader).
2. **impulsor stops depending on centurion-engine.** It no longer runs
   orchestrations itself.
3. **Orchestration goes through Centurion.** Multi-step scenarios and
   campaigns, today Lua bundles run as engine workflows, become Centurion
   workflows. Centurion's headless Claude Code and Codex calls, and other
   agent command-line tools, run through a Centurion capability that is
   implemented in centurion and links the impulsor library; Centurion's
   rule that every capability is implemented in centurion (its PRD R53)
   holds. centurion becomes a consumer of impulsor.
4. **The impulsor CLI becomes engine-free and works on one session:** run a
   program in the virtual terminal, record it, replay it, watch its events,
   inspect a process. The current engine-backed CLI stays only until
   Centurion runs the scenarios.
5. **The refactor goes in steps, each keeping the tests green:**
   1. Extract the library behind a clear interface; the CLI stays on the
      engine meanwhile.
   2. Add the libghostty-vt backend beside herdr; the scenarios run against
      both until they agree.
   3. Build the session capability in centurion on the library.
   4. Move scenario running to Centurion workflows.
   5. Remove the engine from impulsor, then herdr.

   The order and status of the steps are tracked in the
   product's PRD
   ([products/impulsor/prd.md](https://github.com/locusipse/products/blob/main/impulsor/prd.md));
   how each is built is in
   [architecture 5](../architecture.md#5-target-the-terminal-library).

This supersedes:

- [ADR 0003](0003-engine-history-is-the-evidence.md): the engine's history
  is no longer impulsor's state, because impulsor no longer runs
  orchestrations; orchestration's history is Centurion's. Whether a
  session's recording becomes the evidence that is graded is not decided.
- [ADR 0004](0004-sandboxed-lua-scenarios-in-one-bundle.md): scenarios
  move to Centurion workflows.
- [ADR 0006](0006-engine-as-a-git-submodule.md): impulsor has no engine to
  pin.

## Consequences

- Until step 4 lands, the spec's requirements, the CLI contract, the
  scenario API and the engine submodule describe today's behaviour, and
  the [spec](../spec.md#direction) says so. They change as the steps land,
  each in the change that lands it.
- `host/`'s use of the engine's crypto, in 2 files, has to go before step 5.
- impulsor's released binary ([ADR 0005](0005-one-binary-released-as-archives.md))
  embeds the engine today; it stops doing so at step 5.
- [ADR 0002](0002-safety-rules.md), the safety rules, stands.
- Still open, and not decided here:
  - how centurion pins impulsor (a submodule like the engine, or a
    package);
  - how a recorded terminal session fits Centurion's effect log and replay
    (centurion's proposed ADR-0060), and the grant for sending input;
  - whether a session may be sent input that answers an approval or
    permission prompt;
  - which platforms the pseudo-terminal layer supports first;
  - the technical points listed as open in
    [ADR 0007](0007-impulsor-owns-its-terminal-layer.md).

## References

- The owner's decision of 2026-12-07, in the two products inbox items named
  in the status line.
- [ADR 0003](0003-engine-history-is-the-evidence.md),
  [ADR 0004](0004-sandboxed-lua-scenarios-in-one-bundle.md) and
  [ADR 0006](0006-engine-as-a-git-submodule.md), which this supersedes;
  [ADR 0007](0007-impulsor-owns-its-terminal-layer.md), the terminal layer.
- [docs/architecture.md 5](../architecture.md#5-target-the-terminal-library),
  the target and the construction plan.
- Centurion's PRD R53 and
  [ADR-0063](https://github.com/locusipse/centurion/blob/main/docs/adr/0063-effects-reach-the-world-through-granted-capabilities.md)
  (effects reach the world through granted capabilities).
