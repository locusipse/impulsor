# Architecture decision records

Use an ADR for a decision that changes ownership, a public contract (the
CLI, the export format, the scenario API), the safety rules, dependency
direction, platform support or distribution, or another lasting
constraint. Start from [template.md](template.md) and take the next
number. An accepted ADR is not edited; a later ADR supersedes it.

impulsor started this directory on 2026-12-07. ADRs 0001 to 0006 record
decisions the owner had already made, as written down at the time in
[docs/handoff.md](https://github.com/locusipse/product-workbench/blob/main/records/impulsor/2026-11-30-handoff.md) (its section 3, "Decisions made, and why",
and section 9, "Safety rules"), in [docs/engine.md](../engine.md) and in
the design document (now [docs/architecture.md](../architecture.md)). Each
names its source. Engine ADRs are centurion-engine's own
([index](https://github.com/locusipse/centurion-engine/blob/main/docs/adr/README.md))
and are cited as `engine ADR-NNNN`.

## Index

| ADR | Title | Status |
|---|---|---|
| [0001](0001-herdr-terminal-backend.md) | herdr is the terminal backend, behind an interface | Superseded by 0007 |
| [0002](0002-safety-rules.md) | Safety: never answer an approval, leave chats running, touch only what the run created | Accepted |
| [0003](0003-engine-history-is-the-evidence.md) | Build on centurion-engine; the event history is the evidence and the state | Superseded by 0008 |
| [0004](0004-sandboxed-lua-scenarios-in-one-bundle.md) | Scenarios are sandboxed Lua, composed with the library into one bundle | Superseded by 0008 |
| [0005](0005-one-binary-released-as-archives.md) | One binary, released as archives, not a herdr plugin | Accepted |
| [0006](0006-engine-as-a-git-submodule.md) | centurion-engine as a git submodule until both repositories are public | Superseded by 0008 |
| [0007](0007-impulsor-owns-its-terminal-layer.md) | impulsor owns its terminal layer: a pseudo-terminal with libghostty-vt | Accepted |
| [0008](0008-library-and-single-session-cli.md) | impulsor is a library and a single-session CLI, without centurion-engine | Accepted |
| [0009](0009-session-interface-and-local-backend.md) | Step 2: a session interface, a local backend on libghostty-vt, built on macOS first | Accepted |
