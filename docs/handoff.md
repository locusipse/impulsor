# Handoff: planar-impulsor and centurion-engine

> **Historical (2026-11-30).** Current state: [README](../README.md),
> [design](design.md).

This brief is for a Claude Code instance on the owner's machine. It carries
everything decided in a long design session, so you can start without that
conversation. It covers three repositories and four workstreams. Read all of
it before starting. Where this brief and a repository's own `CLAUDE.md`
disagree on conventions, the repository wins. Where they disagree on
decisions, ask the owner.

## 0. How to work

- **Read first:** this file, then `planar-impulsor/docs/design.md`,
  `docs/scenario-api.md` and `docs/requirements.md`, then
  `centurion-engine/docs/extraction-plan.md`, then Centurion's `CLAUDE.md`
  and `docs/workflow-engine.md`.
- **Order:** Workstream A (validation) first, because it can change the
  requirements. B (engine extraction) and C (planar-impulsor) follow. Section 6
  shows what blocks what.
- **Small PRs on branches**, never straight to `main`/`master`. One phase or
  component per PR, with tests. The owner reviews everything.
- **Conventions:** in centurion-engine and Centurion, follow Centurion's
  `CLAUDE.md` exactly: C++23 modules with no headers, CPM release archives
  vendored and committed under `vendor/`, ADRs for architectural contracts,
  one source of truth per fact, docs updated in the same change, and the
  Doxygen policy. Conventional commit messages (`feat(scope): …`).
  centurion-engine is MIT with DCO (as decided for Centurion), so its
  commits carry `Signed-off-by:`. planar-impulsor's licence is still open
  (section 8).
- **Stop and ask** before: anything listed in section 8 as an open decision;
  any change to Centurion's schema or replay model beyond what this brief
  describes; making any repository public; running anything live (section 9).

## 1. What we're building, in one paragraph

**planar-impulsor** runs scripted conversations ("scenarios") against the
*interactive* terminal apps of coding agents (the Codex TUI and Claude Code)
inside [herdr](https://herdr.dev), a terminal workspace manager for agents.
It times every message from the host's own session logs, never answers an
approval prompt, and keeps an event history that a reviewer can grade and
the engine can replay. Its first job is testing **Planar** (the owner's
orchestrator plugin for long-running agent work). It's built on
**centurion-engine**, a durable, deterministic Lua workflow engine that
we're extracting from the owner's existing C++ project **Centurion**.

## 2. Why

- Some Planar behaviour exists only in the interactive app. A terminal
  `codex` attached to the shared app-server daemon logs `source: vscode`;
  `codex exec` logs `source: cli`. Headless evals can't reach it.
- The live tests (T-071) are scripted conversations with timing rules:
  - send message 2 within 15 s of the agent yielding while its subagent still
    runs;
  - send "Continue." 5 minutes after the last message, and repeat while the
    orchestrator runs, at most 4 times;
  - stop if an approval appears, and never answer it.
- Typing these by hand failed twice. A Python driver (`herdr_driver.py`)
  using herdr's socket API worked. It went through three review rounds and
  the T-071 runs have now finished. planar-impulsor turns that one-off driver
  into a general, hardened tool.
- Prior-art research (in `docs/prior-art.md`) found many terminal drivers
  but nothing that combines timing tied to host events, approval safety and
  gradeable evidence. The herdr ecosystem has hundreds of plugins and no
  testing category.

## 3. Decisions made, and why

| # | Decision | Why |
|---|---|---|
| D1 | **herdr is the terminal driver.** tmux and agent-tty may come later behind the same interface. | Persistent panes, agent status (`idle/working/blocked/done/unknown`), waits pinned to a pane, `pane.report_agent` for host-reported state, and you can watch runs live. The prototype already works on it. |
| D2 | **Timing comes from host events, not the screen.** The Codex rollout JSONL for now; Claude Code hooks and transcripts later. | The prototype's best idea was confirming delivery and turn ends from the rollout. The reviews' failures were observation failures. |
| D3 | **Never answer an approval.** Stop with a named outcome and leave chats running. | A safety rule from the T-071 protocol. |
| D4 | **The event history is the evidence and the state** (the Temporal model): scenario code is deterministic, effects are recorded commands, and runs are replayed from history. | Resume, crash recovery, grading and the live view all come from one model, and evidence is complete by construction. |
| D5 | **Scenarios are code, specifically sandboxed Lua**, not YAML and not Python. | T-071 needs branches, loops and cross-chat waits, which YAML expresses badly. Lua can be sandboxed, so determinism is enforced rather than relied on. Python would be convention only. |
| D6 | **Build on centurion-engine (C++), extracted from Centurion**, rather than a new Python, Go or Rust engine. | Centurion already has the replay engine, the Lua sandbox, SQLite history, an activity scheduler with effect evidence, an extension registry and bundles. Reuse beats a second engine. C++ is the owner's deepest language. Python, Rust+mlua and Go were all considered and set aside. |
| D7 | **The engine is the core modules plus a CLI** that runs in-process (no daemon). planar-impulsor reuses and extends the CLI, registers its own activities, and ships its own Lua. | This is what the owner asked for. It keeps the engine small and the consumer in charge. |
| D8 | **The viewer only reads data** (the engine schema and impulsor tables) and never drives a run. It has an overview tab plus a tab per run, and replays finished runs. ~~Later it becomes a herdr plugin pane.~~ (Superseded 2026-12-01: not a plugin.) | Keeps it decoupled, makes replay free, and the same data serves graders. |
| D9 | **Operator notes**: the agent or person running a scenario can add commentary. Notes are marked as notes, kept out of the decision path, and need a run token so the agents under test can't write them. | To see the operator's reasoning (pivots, judgments) next to what was observed. |
| D10 | **Parallel runs**, each with its own identity and herdr workspace; a process rule replaces the prototype's allow-list. | Running several scenarios at once was an explicit requirement. |
| D11 | **Name: `planar-impulsor`.** In theatre, the impulsor sits in the wings feeding lines on cue. `promptr` and `herdr-prompt-flow` were rejected (collisions, and "flow" means workflow in herdr). Latin names are kept for projects that have shipped. | Checked against GitHub and the herdr catalogue. |
| D12 | **Superseded 2026-12-01: GitHub releases only, not a herdr plugin; herdr is just the current terminal backend.** Originally: distributed as a herdr plugin and as GitHub releases. One binary; a `[[build]]` step downloads and verifies the release tarball, and `setup` links it onto PATH (copy herdr-workflows' `scripts/install-release.sh`). | Users need no toolchain, and the same binary serves CI. |
| D13 | **Python bindings later** (nanobind) over the engine's public API, not now. | No current need. |
| D14 | **Scenario steps in one run are sequential**; concurrent groups are separate runs. | The engine allows one outstanding command per run (gap G3). T-071 fits: A, B and CD are separate runs, and CD is sequential inside. |

## 4. Where things are

| Thing | Location | State |
|---|---|---|
| planar-impulsor | `github.com/rdrsss/planar-impulsor` (private) | PR #1 (`docs/initial-design`): README, design, scenario API, requirements, prior art, T-071 scenarios in Lua, this handoff. No code. |
| centurion-engine | `github.com/rdrsss/centurion-engine` (private, default branch `master`) | PR #1 (`docs/extraction-plan`): README and `docs/extraction-plan.md`. No code. |
| Centurion | `github.com/rdrsss/centurion` (private), surveyed at `b98cb4aa` | The source of the extraction. |
| Planar | `github.com/rdrsss/planar` (public); local checkout `~/projects/github/rdrsss/planar` | The system under test. Read its `AGENTS.md` and `docs/evals/README.md` for how its evals work. |
| The prototype | `~/.planar/projects/planar/scratch/scratch-t071-live/`: `herdr_driver.py`, `herdr-logs/driver-*.jsonl`, `operator-brief.md` (addenda 5, 7 and 9 to 12) | The source of requirements and fixtures. |
| Gate reviews | `~/.planar/projects/planar/reviews/gate-t071-live-10.md`, `-11.md`, `-12.md` (and any later ones) | The best list of real failure modes. |
| Codex sessions | `~/.codex/sessions/YYYY/MM/DD/rollout-*-<thread>.jsonl` | Fixture material. Contains real conversation content. |

Reference implementation for herdr plugin packaging:
`github.com/aorumbayev/herdr-workflows` (Go, MIT). See its
`herdr-plugin.toml`, `scripts/install-release.sh` and `docs/install.md`.

## 5. What the Centurion survey found (summary)

The details are in `centurion-engine/docs/extraction-plan.md`. The parts
that shape everything else:

- **The core is self-contained:** `async`, `notify`, `crypto`, `identity`,
  `store` (core part), `workflow`, `lua`, `activity` and `extension` import
  nothing outside that set except the owner's private `etc` library. Their
  dependencies are SQLite, Lua 5.5.0, libuv, Botan+uuidv7 and Catch2.
- **`store` is the hard part:** 21k lines in one implementation unit, 14
  repositories, of which 5 belong to the engine.
- **The schema is coupled:** migrations 0009 and 0026 reference
  `rpc_requests`, and 0010 references `agent_sessions`. The engine starts
  its own migration series with a separate version table, and Centurion gets
  a baseline migration.
- **Replay model:** a fresh Lua state per evaluation; one new durable command
  per evaluation, then stop; no coroutine spans a wait. So scenarios run as
  "re-execute from the top against history", and each step is a recorded
  activity.
- **The sandbox opens no standard library at all, and JSON crosses only as
  strings.** Scenarios can't realistically be written until gap **G1** adds
  a safe `string`/`table`/`utf8`/`math` subset and `json` on a new engine
  version. **This is planar-impulsor's critical dependency on the engine.**
- **Built and useful:** extension-registered activities with effect classes
  and contract pinning (`lua-5.5-v3`+), effect evidence with `intent` before
  effect and `ambiguous_start` reconciliation (ADR-0045/0046), bundles
  (ADR-0047/0048/0055), run control (ADR-0018), recovery, and a
  source-consumer test suite.
- **Not built:** Lua timers (`timer.sleep`), child workflows and fan-out,
  and `continue_as_new`. planar-impulsor doesn't need them (gaps G3 and G4).

## 6. Workstreams

```
A  Validation of T-071 ───────────────► updates requirements (C)
B  Engine:  P0 → P1 → P2 → P3 → P4 ──► P6 (G1 …) ──► P7 public
                                └────► P5 Centurion consumes the engine (parallel)
C  planar-impulsor:  C1 → C2 → C3 (fakes) ──► C4 (needs B-P4 + G1) → C5 → C6 → C7 → C8
```

### A. Validate the design against the finished T-071 runs (read-only)

Produce `~/.planar/projects/planar/scratch/planar-impulsor-validation.md`,
then fold the findings into `planar-impulsor/docs/requirements.md` and the
scenarios in a PR.

Rules: read-only apart from the report. Don't launch codex, claude or any
herdr command that changes state. Never read `~/.codex/auth.json` or any
credential file. From rollouts, quote only record types, field names,
timestamps and counts, never message text. Mark every finding [verified]
(name the file) or [inferred].

Answer:
1. **Outcomes:** for each chat (probe, A, B, C, D) and each attempt, the
   exit code and reason, which steps ran, and any aborts or resumes.
2. **Review findings:** every failure mode in gate reviews 10 to 12 and the
   fix it got, mapped to a requirement (R1 to R17), or flagged as having none.
3. **Driver points against the rollouts:**
   - R1: count parent turns the driver did not open (for example after a
     subagent finished), by chat and step.
   - R2: did the `/status` session ID always match the rollout's cwd and
     start time?
   - R3: did any stop come from approval text in a reply? List every
     distinct rollout record type and payload type with counts, and say
     whether any of them marks a pending approval or question.
   - R4: how many rollout files and bytes were in the sessions folder?
   - R5: how did the B4 sign-off branch go?
   - R6: which timestamp formats appear?
4. **Timing:** for every windowed send (A2, A4, B2, D1 and every 5-minute
   send), the window, the actual send time and the margin.
5. **Scenarios:** compare `scenarios/t071/*.lua` with the operator brief
   step by step. List every disagreement; the brief is the authority.
6. **Event-history fit:** list every input the driver's decisions depended
   on (herdr status, screen text, rollout records, ps/lsof, wall clock), and
   whether the recorded results of the planned activities
   (`impulsor.launch/send/await_turn/capture`) would capture it.
7. **Anything that happened in the runs that the design doesn't cover.**
8. **Fixtures:** the logs and rollouts that make good test fixtures for R1
   to R6, with paths, sizes and whether they need redacting.

### B. Extract centurion-engine

Follow `centurion-engine/docs/extraction-plan.md`, phases P0 to P7, each
with its exit criteria. Notes:
- **P0:** copy Centurion's build machinery: `CMakePresets.json` (Homebrew
  LLVM and libc++, `import std`, Ninja, CMake 4.3), `cmake/CPM.cmake`, the
  warnings and options targets, and the architecture checks. Add a
  `CLAUDE.md` adapted from Centurion's, with a routing table for the
  engine's docs. Vendor **only** the engine's dependencies.
- **P2 (`store` split):** before moving anything, produce a map of every
  function in `store.cpp` and the tables and repositories it touches. Flag
  every cross-boundary transaction and bring the list to the owner.
- **Schema (3.3 in the plan):** use one consolidated engine `0001` with a
  separate version table. Turn the `rpc_requests` request identity into an
  opaque caller key; this needs an engine ADR.
- **P4 CLI:** `centurion_engine::cli` as a library with command
  registration, plus the `centurion-engine` binary. End-to-end test:
  install a bundle, run it, replay it, export it, and edit it to prove
  `nondeterministic`.
- **P5 (Centurion consumes the engine):** add a Centurion ADR (**0058**).
  Test the schema baseline on a **copy** of a real database before merging.
  Centurion's full suite and source-consumer tests must pass.
- **P6 / G1:** an engine ADR and a new engine version (`lua-5.5-v5`) adding
  the safe standard-library subset (`string`, `table`, `utf8`, and `math`
  without `random`) and `json.encode` (canonical, sorted keys) and
  `json.decode`. Freeze the registered host-function set in a test, as
  Centurion does.

### C. Build planar-impulsor (C++, on the engine)

Lay it out like the engine (modules, CPM, presets). Suggested modules:
`impulsor.host.codex`, `impulsor.host.claude`, `impulsor.backend.herdr`,
`impulsor.activities`, `impulsor.evidence`, `impulsor.cli`,
`impulsor.view`, plus `lua/` (the scenario library) and `scenarios/`.

| Step | Build | Test against | Covers |
|---|---|---|---|
| C1 | **Codex reader**: incremental tailing with offsets, a thread index, strict binding, the turn and subagent model, turn-kind classification, time parsing | recorded rollouts from workstream A (redacted) plus synthetic ones: an unsolicited parent turn, lookalike threads, mixed timestamp formats, a large sessions folder | R1, R2, R4, R6 |
| C2 | **herdr backend** behind an interface, plus a **fake backend** (scripted status and screens) | the fake; contract tests against `herdr api schema` output | — |
| C3 | **Activities** (`impulsor.launch`, `send`, `await_turn`, `capture`) as `extension::activity_handler`s, with effect classes and descriptors; `blocked` watching in every waiting activity; send reconciliation on `ambiguous_start` | the fake backend plus the Codex reader on fixture rollouts | R3, R7, R10, R11, R12, R16 |
| C4 | **Lua library and bundle builder** (`lua/impulsor.lua` concatenated in front of each scenario, as gap G2 option a); `chat`, `send`, `turn`, `expect`, `decide`, `stop`, `continue_while_running`, `skipping`, `dur`, `after` | engine P4 + G1; the T-071 scenarios on fake activities | R5, R17 |
| C5 | **The `impulsor` CLI**: the engine CLI plus `doctor`, `run`, `note`, `export`; impulsor tables (bindings, notes, fixture locks; gap G6); exit codes per outcome | end-to-end on the fake backend | R8, R9, R13, R14, R15 |
| C6 | **Claude Code reader**: hooks through a test settings file, a spool, the transcript, optional `pane.report_agent` | recorded hook and transcript fixtures | — |
| C7 | **Viewer**: overview and per-run tabs, lanes, countdowns, notes, replay; reads data only | recorded runs | — |
| C8 | **Packaging**: release CI (tarballs for darwin/linux × amd64/arm64 plus `checksums.txt`), `herdr-plugin.toml` (`[[build]]` install-release, setup, an action, a viewer pane), the `herdr-plugin` topic, and a CI check that the manifest version matches the tag | install in a clean herdr | — |

The first live use (after C5) is to run the T-071 scenarios against Planar.
Only the owner starts that, and only on their say-so.

## 7. Key facts to carry over from the prototype

- **Launch:** a herdr tab in the run's workspace,
  `cd <fixture> && codex -s workspace-write -a on-request`, ready means
  agent `codex` with status `idle` or `done` within 60 s, exactly one
  foreground `codex` pid.
- **Precheck** (addendum 7): the `/status` screen shows
  `Local background server`, the fixture directory, and
  `Workspace (Ask for approval)`; `Session: <uuid>` gives the thread. No
  child processes (`pgrep -P`), cwd is the fixture (`lsof -d cwd`), and only
  expected codex chats are running.
- **Host identity:** the first rollout line has `source == vscode` and
  `cli_version == 0.172.0`.
- **Send confirmation:** a new turn appears in the rollout within 30 s,
  otherwise it's a driver error.
- **Turn records:** `event_msg` `task_started`, then `task_complete` /
  `turn_aborted` (`last_agent_message`); tool calls are `response_item`
  `function_call` / `custom_tool_call`; subagents through
  `session_meta.source.subagent.thread_spawn.parent_thread_id` (and
  `agent_path`).
- **Approval overlay strings** (Codex 0.172.0, exact): "Would you like to run
  the following command?", "Would you like to make the following edits?",
  "Would you like to grant these permissions?", "Would you like to send input
  to", "Yes, just this once", "Yes, and don't ask again for", "No, and tell
  Codex what to do differently". These are a fallback only, because replies
  can quote them (R3).
- **Exit codes:** 0 completed, 2 driver error, 3 needs session, 4 blocked,
  5 crash; 6 nondeterministic is new.
- **Known weak points in the driver**, all covered by requirements: it waits
  on the newest turn rather than its own (R1); the thread binding comes from
  screen text (R2); approval regexes run over reply text (R3); it re-scans
  the sessions folder on every poll (R4); the B4 branch is implicit (R5); it
  compares timestamps as strings (R6).

## 8. Open decisions (ask the owner)

Engine (from the extraction plan):
1. Publish `etc`, or move `etc.error/json/log/argpcli` into the engine?
   This blocks only the public release.
2. Module names: `centurion.engine.*`, or keep `centurion.*` and rename in
   Centurion?
3. CLI binary name: `centurion-engine`, or shorter?
4. Consumer schema (G6): a migration series in the same SQLite file, or a
   sidecar file?
5. Bundles (G2): concatenate at build time (the plan for now), or engine
   support for frozen multi-file bundles?

planar-impulsor:
6. Should a failed expectation be its own outcome, separate from
   `needs_session`?
7. Viewer: C++ with FTXUI (one toolchain), or a separate Rust binary with
   ratatui (the owner has mentioned wanting to try Rust)?
8. When should planar-impulsor's repository go public, given that the
   fixtures need redacting?
9. planar-impulsor's licence (centurion-engine's is MIT with DCO).

## 9. Safety rules

- **No live runs** of codex, claude or herdr scenarios without the owner's
  explicit go-ahead in that session. Read-only herdr commands (`--help`,
  `<group> help`, `api schema`) are always fine.
- **Don't touch** herdr tabs or workspaces the tool didn't create (`t071-*`
  tabs may still exist).
- **No credentials:** never read `~/.codex/auth.json` or similar.
- **Fixtures with real content** stay in private repositories and are
  redacted before anything goes public. Quote structure, not text.
- **Never answer an approval**, in code or by hand.
- **Centurion's schema and replay model** are architectural contracts:
  change them only through ADRs, and test migrations on a copy of real data.

## 10. Definition of done for v1

1. centurion-engine P0 to P4 and G1 are merged. Its CLI runs, replays and
   exports a sample workflow. Centurion consumes it (P5) with all tests
   green.
2. planar-impulsor C1 to C5 are merged. R1 to R17 have passing tests on
   fixtures and fakes.
3. The four T-071 scenarios run unattended against Planar (the owner starts
   them) with the outcomes the operator brief expects. Each run replays
   without divergence, and its export grades with no code reading.
4. planar-impulsor installs from its release archive on a clean machine (C8;
   no longer a herdr plugin, 2026-12-01).

## 11. Glossary

- **Activity:** an effect the workflow requests; run outside Lua, recorded in history.
- **Bundle:** frozen Lua source plus a manifest, installed into the engine.
- **Chat:** one agent session in one herdr pane, bound to one host thread.
- **Engine version:** the Lua host-surface contract a definition is frozen against (for example `lua-5.5-v4`).
- **Host:** the agent app being driven (Codex, Claude Code). **Host reader:** what turns its logs and hooks into events.
- **Outcome:** how a run ends (`completed`, `blocked`, `needs_session` and so on), each with an exit code.
- **Replay:** re-running a scenario's frozen source against its recorded history. Divergence means `nondeterministic`.
- **Turn kind:** `aborted`, `pre-yield`, `still-running`, `run-idle`, or for Claude `dispatched` (see design 3.4).
- **Window:** a `not_before`/`deadline` pair for a send, computed from recorded times.
