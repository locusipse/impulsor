# ADR 0004 — Scenarios are sandboxed Lua, composed with the library into one bundle

**Status** · Superseded by [ADR 0008](0008-library-and-single-session-cli.md) on 2026-12-07.
Accepted by the owner on 2026-12-07, recording decisions
made on or before 2026-11-29 (the date the handoff was written) in
[docs/handoff.md](https://github.com/locusipse/product-workbench/blob/main/records/impulsor/2026-11-30-handoff.md#3-decisions-made-and-why), as decisions D5 and D14, with the bundle plan of its step C4 (gap
G2, option a).

## Context

T-071's scenarios need branches, loops and waits across chats. Replay
needs a scenario's code to be deterministic, and the engine
([ADR 0003](0003-engine-history-is-the-evidence.md)) runs sandboxed Lua
workflows from frozen bundles, with one outstanding command per run
(gap G3). The engine had no frozen multi-file bundles (gap G2); handoff
open decision 5 offered concatenating at build time, "the plan for now",
or engine support.

## Decision

- **Scenarios are code, specifically sandboxed Lua**, not YAML and not
  Python (D5). T-071 needs branches, loops and cross-chat waits, which YAML
  expresses badly. Lua can be sandboxed, so determinism is enforced rather
  than relied on. Python would be convention only.
- **The library and the scenario are concatenated into one bundle entry at
  build time** (handoff step C4: `lua/impulsor.lua` concatenated in front
  of each scenario, as gap G2 option a), so the frozen source holds
  everything that runs.
- **Scenario steps in one run are sequential**; concurrent groups are
  separate runs (D14). The engine allows one outstanding command per run
  (gap G3). T-071 fits: A, B and CD are separate runs, and CD is sequential
  inside.

## Consequences

- `impulsor.scenario` embeds the library and composes it with a scenario,
  naming the library's SHA-256 in a separator
  ([architecture 3.1](../architecture.md#31-scenarios-lua)). The export
  names the library's hash, so a grader knows which library ran.
- Chat groups that must proceed at once are separate runs, ordered across
  runs by preconditions ([spec R22](../spec.md#parallel-runs-and-campaigns)).
  Since engine ADR-0015 (`lua-5.5-v6`) a run can fan out to child runs;
  scenarios on `lua-5.5-v5` don't.
- Scenarios are written against the [scenario API](../scenario-api.md)
  and the Lua standard in project-standards.

## References

- [docs/handoff.md](https://github.com/locusipse/product-workbench/blob/main/records/impulsor/2026-11-30-handoff.md#3-decisions-made-and-why), D5 and D14;
  [section 6](https://github.com/locusipse/product-workbench/blob/main/records/impulsor/2026-11-30-handoff.md#6-workstreams), step C4; section 8, open
  decision 5.
- [docs/architecture.md 3.1](../architecture.md#31-scenarios-lua).
