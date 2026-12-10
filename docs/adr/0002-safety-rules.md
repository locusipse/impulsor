# ADR 0002 — Safety: never answer an approval, leave chats running, touch only what the run created

**Status** · Accepted by the owner on 2026-12-07, recording decisions
made on or before 2026-11-29 (the date the handoff was written) in
[docs/handoff.md](https://github.com/locusipse/product-workbench/blob/main/records/impulsor/2026-11-30-handoff.md), as decision D3 and the safety rules
(section 3, "Decisions made, and why", and section 9, "Safety rules").

## Context

impulsor types into real agent sessions on the owner's machine. Those
sessions can ask for approval to run commands or edit files, and they read
real projects and real accounts. The T-071 protocol that impulsor was built
to run already had the rule that an approval is never answered. A driver
that answered one, closed a chat a person still needed, or touched a pane
it didn't open would do harm that no test result is worth.

## Decision

- **Never answer an approval** (D3), in code or by hand. Stop with a named
  outcome and leave chats running.
- **No live runs** of codex, claude or herdr scenarios without the owner's
  explicit go-ahead in that session. Read-only herdr commands (`--help`,
  `<group> help`, `api schema`) are always fine.
- **Don't touch** herdr tabs or workspaces the tool didn't create.
- **No credentials:** never read `~/.codex/auth.json` or similar.
- **Fixtures with real content** stay in private repositories and are
  redacted before anything goes public. Quote structure, not text.

These are the rules of handoff section 9 and decision D3 as recorded; the
rule there about Centurion's schema and replay model is the engine's
([ADR 0003](0003-engine-history-is-the-evidence.md)).

## Consequences

- No text or keys are sent to a chat whose state is `blocked`, from any
  code path; every waiting activity watches for `blocked`
  ([spec R7 and R16](../spec.md#safety)).
- Every outcome other than `completed` leaves panes and host processes
  alive, and a stop belongs to one run (spec R8, R9). Chats are closed only
  by a campaign's teardown, which the operator starts.
- The backend's `owned` guard refuses any workspace, tab or pane the run
  didn't create
  ([architecture 3.3](../architecture.md#33-terminal-backend-herdr)).
- Setup and teardown change the machine only through narrow activities
  that refuse anything outside the run's fixture
  ([architecture 3.13](../architecture.md#313-campaign-setup-and-teardown)).
- Account fields are never recorded in the evidence (spec R14).
- The agent guide ([AGENTS.md](../../AGENTS.md#rules)) repeats the rules
  for anyone working in this repository.

## References

- [docs/handoff.md](https://github.com/locusipse/product-workbench/blob/main/records/impulsor/2026-11-30-handoff.md#9-safety-rules), section 9, and
  [section 3](https://github.com/locusipse/product-workbench/blob/main/records/impulsor/2026-11-30-handoff.md#3-decisions-made-and-why), decision D3.
- [docs/spec.md](../spec.md#safety), R7 to R9.
- [src/backend/backend.cppm](../../src/backend/backend.cppm) (`owned`).
