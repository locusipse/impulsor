/// @file
/// @brief The grader's export of a run (design 3.6, R14): one JSONL file, a header and then the run's history.
///
/// The header names what a grader must not guess: the scenario and its campaign, the definition and the SHA-256 of
/// its frozen source, the library it was built with, the engine and activity contract versions, the host's and the
/// backend's versions, the send method, the outcome, and the threads excluded from grading (probes and their
/// descendants). Each later line is one engine event or one operator note in the envelope
/// `{"seq", "t", "run", "chat", "author", "kind", "step", "refs", "data"}`. A prompter activity's line carries its
/// recorded input and result as `data`, so the export adds nothing the history doesn't hold. Account fields are never
/// recorded in the first place (the `/status` lines a launch keeps leave them out).
export module prompter.evidence;

import centurion.engine.store;
import prompter.store;
import std;

namespace prompter::evidence {

/// The version of the export's format, in its header.
export inline constexpr int format_version = 1;

/// The send method a send records, in the header: herdr's `agent.prompt`.
export inline constexpr std::string_view send_method = "herdr agent.prompt";

/// Exports a run.
/// @param workflows The engine's runs, definitions and events.
/// @param activities The engine's activities.
/// @param tables Prompter's records of the run: its campaign, chats and notes.
/// @param run_id The run.
/// @return The lines, without newlines, or why the run can't be exported.
export auto export_run(centurion::engine::store::workflow_repository const& workflows,
                       centurion::engine::store::activity_repository const& activities, store::tables const& tables,
                       std::string_view run_id) -> std::expected<std::vector<std::string>, std::string>;

} // namespace prompter::evidence
