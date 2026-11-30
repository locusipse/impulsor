# prompter_proto: a Python stopgap for scripted live chats

`prompter_proto` is a small Python library for scripting live chats with an
interactive coding agent (the Codex TUI) through [herdr](https://herdr.dev).
It takes every timing decision from the host's own session log (the Codex
*rollout*), never answers an approval, and writes a JSONL evidence log that a
grader can read and a later run can resume from.

It is a port of the T-071 driver (`herdr_driver.py`, sha256 `45ee1424…`, the
version that passed gate review round 17 and drove reruns 2 and 3), split
into modules and improved with the findings logged while those runs were
scripted.

## Status: a stopgap, not the engine

- **What it is for.** Running chats like T-071's while the real
  herdr-prompter is designed. The real design is a C++ tool on
  [centurion-engine](https://github.com/rdrsss/centurion-engine), with
  scenarios as sandboxed Lua workflows and the engine's event history as the
  evidence (see `docs/design.md` and `docs/scenario-api.md` on the design
  branch). This package implements none of that: no engine, no Lua, no
  replay, no parallel runs. Where it is natural it uses the design's words
  (outcomes, host reader, opening context, turn kinds, quiesce).
- **What is tested.** The host reader, the guards, the classification, the
  evidence log and the environment helpers, all model-free, against redacted
  real rollouts and constructed cases (below).
- **What is not tested live.** The library as a whole has **never driven a
  live chat.** `chat.Chat`, `chat.open_chat`, the herdr wrapper and
  `scenarios/t071.py` are ported from the reviewed driver and restructured,
  but they have only run against fakes. In particular, nothing here has been
  seen to detect a real approval overlay (none appeared in any run), and the
  herdr command shapes come from herdr 0.8.2. **Live use needs its own gate
  review first**, as the driver had.

## Modules

| Module | What it does |
|---|---|
| [`codex_reader`](prompter_proto/codex_reader.py) | Rollout lookup by thread ID (plain or `.jsonl.zst`), typed records (`Turn`, `ToolCall` with arguments, `Surface`), children by `parent_thread_id` and the descendant tree at any depth, `opening_context` with the readiness rule, and `CODEX_VERSION_CHECKED = "0.172.0"`. Pure: it never waits. |
| [`herdr`](prompter_proto/herdr.py) | A thin wrapper over the `herdr` CLI (tab create and close, pane run, read, send-text, send-keys, process-info, agent prompt, list and status) with an injectable runner, and `/status` parsing that keeps only the non-account lines. |
| [`guards`](prompter_proto/guards.py) | The seven exact Codex 0.172.0 approval-overlay strings; `normalize`; `QuestionMatcher`, which answers only on two signals and otherwise says `ask_human` or `not_asked`, with its deciding values. |
| [`chat`](prompter_proto/chat.py) | `Chat`: send inside a window with margin logging, the turn wait and its classification (`aborted`, `pre-yield`, `still-running`, `run-idle`) against a chosen scope, timed resends, the first-send surface and isolation checks. Also `open_chat`, `PidRegistry`, `require_probe` (the probe gate) and `Stop` with the design's outcomes and exit codes. |
| [`evidence`](prompter_proto/evidence.py) | `EvidenceLog`: JSONL that stamps its own UTC times; a `start` record with the driver's and the library's sha256 and the codex, herdr and Python versions. `resume_state` rebuilds a chat's pane, thread and pid from a log. |
| [`env`](prompter_proto/env.py) | Fixture `snapshot`, `verify` and `rebuild` with a `shasum -a 256` manifest; `TomlToggles` (set and revert one key by `[table]` and key, recorded as before/after pairs); `quiesce` over a thread tree; an ordered `Teardown`. |
| [`scenarios/t071`](prompter_proto/scenarios/t071.py) | T-071's probe, chats A and B, `B-from-B5`, and C with D, written against the library. Paths come from a config file; [`t071.example.json`](prompter_proto/scenarios/t071.example.json) has placeholders and is refused until they are replaced. |
| [`tools/redact_rollout.py`](tools/redact_rollout.py) | Turns real rollouts into the redacted fixtures under `tests/fixtures/`. |

Outcomes and exit codes, as in the design: `completed` 0, `driver_error` 2,
`needs_session` 3, `blocked` 4, `crash` 5. Every stop leaves the chats
running.

### Changes from the driver

- **B4 needs two signals (finding 33).** The driver answered "Sign off"
  whenever the reply contained the request form. Now the reply must also
  have a question mark or an imperative choice ("Choose: …, or …", "Reply
  'X' … or 'Y' …", a cue line followed by a list). The request form alone
  stops the chat with `needs_session` for a human. This changes one of the
  18 shapes of addenda 16 and 17 ("The amendment awaits your sign-off." now
  asks a human) and the rerun-3 B4 reply, which the driver answered.
- **Turn ends log the whole tree (finding 31)** of every chat in the run,
  and CD ends with a quiesce over C's and D's tree, logged once more.
- **`B-from-B5` reruns the precheck** and checks the pid is alive before
  sending (gate 13 F7), and filters the log by chat label.
- **Calls carry arguments (finding 32)**; the turn-end log shows them, with
  long strings shortened to their length.
- **Paths are configuration**, not constants, and `.jsonl.zst` rollouts are
  read.
- The precheck matches the `/status` fields exactly rather than by
  substring, so the configured `fixture_dir` must be spelled as Codex shows
  it.

## Running the tests

The tests use `unittest` from the standard library and need no herdr, codex,
network or model. From this directory:

```sh
python3 -m unittest discover -s tests -t .
```

They pass on Python 3.12 (which reads `.zst` through the `zstd` tool) and
3.15 (the `compression.zstd` module). With neither, the `.zst` test checks
the error message instead and is skipped.

What they cover, and the failure mode from the gate reviews each one guards:

| Test | Covers |
|---|---|
| `test_codex_reader.OpeningContextCuts` | `opening_context` on chat B cut after every record and with a half-written last line at three lengths (gates 13 F1 and 14 F1: a read before the record exists must be "not ready", never "not listed"); session_meta's heading excluded (gate 14 F1); a missing skill list; the negative control with the root renamed; positive (run 1) and real negative (rerun 3) controls |
| `test_codex_reader.Descendants` | depths 1 and 2, all six of run 1's B descendants listed and none of rerun 3's (gate 13 F3); a child named by the parent whose rollout is missing |
| `test_codex_reader.TurnsAndCalls` | typed turns; `wait_agent.timeout_ms` and `spawn_agent` argument keys (finding 32); orphan zero-length end pairs ignored |
| `test_codex_reader.SurfaceAndFiles` | the version constant; TUI against `codex exec` surfaces and the three K7 rollouts (finding 29); time parsing; `.zst` through the module, through the tool, and the "unavailable" message |
| `test_chat.Classification` | kinds at every step of rerun-3 B and C, D, replayed as of each turn end; D is `still-running` only with C in scope (gate 10 F1); aborted is never pre-yield (gate 10 F2) |
| `test_chat.SendAndWait` | statuses, deadline and margin logged; a missed window sends nothing (gate 11 F2); an overlay on screen stops before sending (gate 10 F3); a surface mismatch stops; resends every 300 s while still running and give up after the limit |
| `test_chat.ProbeGateAndRegistry` | the latest probe decides, a later failure withdraws a pass (gate 14 F5); the pid registry (gate 10 F5) |
| `test_guards` | the 18 reply shapes of addenda 16 and 17, the logged run-1, rerun-2 and rerun-3 B4 replies (paths replaced), boundaries, logged values; the seven overlay strings, case-sensitive, and ordinary replies that must not match (gate 11 F1) |
| `test_evidence` | own UTC stamps and refusal of a caller's time; the start record's hashes and versions; resume from a log written by two driver versions, and from a two-chat log |
| `test_env` | config toggle and revert on a temp TOML after other lines were inserted above (gate 13 F8), refusal when the value changed, revert from the change log in a new process; manifest write, load, verify and `shasum -c` compatibility; rebuild with a git repository reset to its base; quiesce with a late child; teardown order |
| `test_herdr` | argv shapes; `/status` parsing drops account and usage lines |
| `test_t071` | the example config is refused until filled in; whole-path matching of the reported home (validation §5 row 2) |
| `test_fixture_privacy` | no `@`, `auth`, `token`, account fields, home path or user name in the fixtures (the name and home are read at test time) |

## Fixtures

`tests/fixtures/sessions/` holds 23 redacted rollouts in the sessions-folder
layout, so a `SessionIndex` can point at it:

- run 1, chat B (the positive control: the installed plugin is listed) and
  its six descendants at depths 1 and 2;
- rerun 3, chat B and its six descendants, and chats C (with its three descendants)
  and D (with its child); the plugin was disabled, so none is listed;
- the three K7 `codex exec` rollouts (K7-1 listed; K7-2 and K7-3 not).

`tests/fixtures/zst/` holds a `.jsonl.zst` copy of K7-2.

[`tools/redact_rollout.py`](tools/redact_rollout.py) made them. It keeps record
types, payload types, roles, timestamps, ordinals, turn and thread IDs, parent
links, tool names, argument keys (with numbers and a few enumerations such as
`model`), and only the marker lines the isolation predicate needs (`###
Available skills` and the installed Planar plugin's skill-root line, with the
home directory as `/HOME`). Every other text becomes a placeholder such as
`[redacted reply, 581 chars]`; `base_instructions` keeps only its skill
heading (gate 14 F1 depends on it being there); account fields and the
`token_count` and `token_usage_record` records are dropped. The fixture
directory becomes `/FIXTURE`. To regenerate:

```sh
python3 -I tools/redact_rollout.py --out tests/fixtures/sessions \
  --fixture-dir <fixture path used in the runs> <rollout>...
```

## Findings in the code

The findings are numbered as in the T-071 findings log for a herdr plugin
(kept privately with the Planar project). Docstrings cite them.

| # | Finding | Where, or why not |
|---|---|---|
| 1 | Launch with `pane run`, record argv | `herdr.Herdr.pane_run`, `chat.open_chat` |
| 2 | `/status` needs a delay and a long read | `t071.Run.precheck` waits 3 s and reads 200 lines; `herdr.parse_status_screen` reads from the last banner. No bounded retry (validation §7.9): a failed read stops the chat |
| 3 | Host events over the screen; herdr status advisory | `Chat.send` and `Chat.wait_turn` time from the rollout; herdr's status is logged; `done` counts as idle |
| 4 | Exact overlay strings | `guards.APPROVAL_OVERLAY_STRINGS`, `Chat.check_blocked`. Untested live, and there is still no model-free way to raise an overlay |
| 5 | Classify against the right chat | `chat.classify_turn` with `scope`; `test_d_against_c_finding_5` |
| 6 | Allow earlier chats | `chat.PidRegistry`, `t071.Run.precheck` |
| 7 | A policy per step for a missing question | `guards.Decision` gives three verdicts and the scenario maps each (B4: `not_asked` goes on per addendum 12, `ask_human` stops). No declarative per-step policy |
| 8 | Resume from the log; record the version | `evidence.resume_state` (with `writers`), the `start` record's driver and library hashes |
| 9 | Work outlives the chat | `env.quiesce`; CD waits for quiet before `chat_done` |
| 10 | Teardown order; `/quit` needs a second Enter | `env.Teardown` runs ordered, checked steps. The T-071 steps themselves (quit, close tabs, remove the fixture) are not scripted here |
| 11 | The installed plugin leaks into the session | `chat.FirstSend.exclude`, `codex_reader.opening_context`, the precheck's `codex plugin list`, the probe's descendant check |
| 12 | Scripted, verified fixture rebuild | `env.snapshot`, `env.verify`, `env.rebuild` (manifest plus source copy plus a `prepare` hook) |
| 13 | What the logs must capture | `sent` (statuses before, deadline, margin), `turn_end` (start, polls, statuses seen), `start` (versions) |
| 14 | Wait for the record a check needs | `opening_context` readiness; `Chat._first_send_checks` waits, bounded, and fails closed |
| 15 | Positive control on real data | `OpeningContextCuts`, `Descendants` (run 1 positive, rerun 3 negative, renamed root) |
| 16 | Every descendant and launch path | `SessionIndex.descendants` (any depth); K7 exec rollouts in the tests. The library does not launch `codex exec` |
| 17 | Gate cheap checks before costly ones | `chat.require_probe` before A, B and CD |
| 18 | Match by sentence, or a host question record | Superseded by 23 and 33 (sentence splitting was dropped in addendum 16). Codex does record model-initiated questions (`request_user_input*`, validation R3); the reader does not read them yet |
| 19 | Record-specific readiness | `opening_context` keys on the first `response_item` with role `user`, excludes `session_meta` |
| 20 | Test on truncated captures | `test_cut_after_every_record`, `test_half_written_last_line` |
| 21 | A real sentence splitter | Superseded: no splitting; `normalize` and a `?` anywhere. The shape table lives in `test_guards` |
| 22 | Stamp every evidence line | `EvidenceLog.event` stamps `t` and refuses a caller's |
| 23 | Free-text questions are the weakest part | `QuestionMatcher` logs its deciding values; the false-positive class is stated in its docstring and here |
| 24 | Disabling a plugin applies per thread | No code: nothing restarts the daemon; the probe confirms isolation per run |
| 25 | Probe cost and shape | `t071.Run.probe`: surface, `PLANAR_HOME` in parent and child (whole-path match), isolation of the whole tree |
| 26 | Test both answer shapes with real captures | `test_live_b4_replies` (run 1 does not ask, rerun 2 asks, rerun 3 reports) |
| 27 | 0.5 s polling is enough | `Chat.poll_s = 0.5` |
| 28 | Quiesce scoped to the thread tree | `env.quiesce` over `SessionIndex.tree_paths`, re-resolved each poll |
| 29 | Same predicates for exec | `Surface` exposes source and originator; `test_tui_and_exec_surfaces_finding_29` |
| 30 | Teardown sequence; config changes as from/to pairs | `env.TomlToggles` (by `[table]` and key, refuses a changed value), `env.Teardown` |
| 31 | Log the whole tree at every turn end and at quiesce | `Chat.wait_turn(trees=...)`, the CD `quiet` record |
| 32 | Expose tool-call arguments | `codex_reader.ToolCall.arguments`, logged in `turn_end` |
| 33 | Two signals before answering | `guards.QuestionMatcher`; rerun 3's B4 now gives `ask_human` |
| 34 | Agent behaviour varies; repeat N times | Not implemented: each scenario runs once. A repeat mode belongs to the engine design |
| 35 | Rerun 3 needed no change | No code |
| 36 | The spawn message is encrypted | Not addressable from rollouts; `spawn_agent.message` is logged only as its length |
| 37 | T-071 approved after three reruns | No code |
| 38 | Compare bytes, not "looks the same" (Planar) | Not a herdr finding; the same rule is why `env.verify` compares sha256 digests |

## Not done

- No live run, no gate review of this package.
- No host `question_pending` from `request_user_input*` records (finding 18).
- No bounded retry of the `/status` read, no `steered` result for a message
  folded into a running turn, no incremental tailing by offset (design R4):
  every poll re-reads the rollout, as the driver did.
- No scripted T-071 setup or teardown steps, only the helpers.
