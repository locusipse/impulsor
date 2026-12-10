# ADR 0003 — Build on centurion-engine; the event history is the evidence and the state

**Status** · Superseded by [ADR 0008](0008-library-and-single-session-cli.md) on 2026-12-07.
Accepted by the owner on 2026-12-07, recording decisions
made on or before 2026-11-29 (the date the handoff was written) in
[docs/handoff.md](https://github.com/locusipse/product-workbench/blob/main/records/impulsor/2026-11-30-handoff.md#3-decisions-made-and-why), as decisions D4, D6, D7 and D13.

## Context

A scenario run has to resume after a crash, be graded by someone who
doesn't read the driver's code, show live, and replay. The T-071 prototype
was a one-off Python script with none of that. The owner's C++ project
Centurion already had a durable Lua workflow engine with these properties.

## Decision

- **The event history is the evidence and the state** (D4; the Temporal
  model): scenario code is deterministic, effects are recorded commands,
  and runs are replayed from history. Resume, crash recovery, grading and
  the live view all come from one model, and evidence is complete by
  construction.
- **Build on centurion-engine (C++), extracted from Centurion** (D6),
  rather than a new Python, Go or Rust engine. Centurion already had the
  replay engine, the Lua sandbox, SQLite history, an activity scheduler
  with effect evidence, an extension registry and bundles. Reuse beats a
  second engine. C++ is the owner's deepest language. Python, Rust+mlua and
  Go were all considered and set aside.
- **The engine is the core modules plus a CLI** that runs in-process (no
  daemon) (D7). impulsor reuses and extends the CLI, registers its own
  activities, and ships its own Lua. This keeps the engine small and the
  consumer in charge.
- **Python bindings later** (D13), over the engine's public API, not now:
  no current need.

## Consequences

- Every interaction with an agent is an impulsor activity registered
  through the engine's extension registry, and its result carries the
  host observations ([architecture 3.2](../architecture.md#32-activities)).
- `impulsor export` turns the history into the grader's JSONL, and runs
  replay with `centurion-workflow run replay`
  ([spec R14, R17](../spec.md#evidence)).
- `impulsor` is the engine CLI with impulsor's commands added
  ([architecture 3.11](../architecture.md#311-cli)), and impulsor keeps
  its own tables as a separate migration series in the engine's file.
- impulsor needs engine features first (the "engine first" rule of the
  workspace); its pin is in [docs/engine.md](../engine.md), and how it
  depends on the engine is [ADR 0006](0006-engine-as-a-git-submodule.md).

## References

- [docs/handoff.md](https://github.com/locusipse/product-workbench/blob/main/records/impulsor/2026-11-30-handoff.md#3-decisions-made-and-why), D4, D6, D7,
  D13; section 5 (the Centurion survey).
- [docs/architecture.md 2](../architecture.md#2-how-it-fits-on-the-engine).
