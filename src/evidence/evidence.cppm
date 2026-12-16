/// @file
/// @brief The grader's export of a run (docs/cli.md): one JSONL file, a header and then the run's history.
///
/// The header names what a grader must not guess: the scenario and its campaign, the definition and the SHA-256 of
/// its frozen source, the library it was built with, the engine and activity contract versions, the host's and the
/// backend's versions, the send method, the outcome, and the threads excluded from grading (probes and their
/// descendants). Each later line is one engine event or one operator note in the envelope
/// `{"seq", "t", "run", "chat", "author", "kind", "step", "refs", "data"}`. A impulsor activity's line carries its
/// recorded input and result as `data`, so the export adds nothing the history doesn't hold. Account fields are never
/// recorded in the first place (the `/status` lines a launch keeps leave them out).
export module impulsor.evidence;

import centurion.engine.store;
import impulsor.store;
import std;

namespace impulsor::evidence {

/// The version of the export's format, in its header.
export inline constexpr int format_version = 1;

/// The send method a send records, in the header: herdr's `agent.prompt`.
export inline constexpr std::string_view send_method = "herdr agent.prompt";

/// Exports a run.
/// @param workflows The engine's runs, definitions and events.
/// @param activities The engine's activities.
/// @param tables Impulsor's records of the run: its campaign, chats and notes.
/// @param run_id The run.
/// @return The lines, without newlines, or why the run can't be exported.
export auto export_run(centurion::engine::store::workflow_repository const& workflows,
                       centurion::engine::store::activity_repository const& activities, store::tables const& tables,
                       std::string_view run_id) -> std::expected<std::vector<std::string>, std::string>;

// ---- The reference grader --------------------------------------------------------------------------------------

/// One check the grader made.
export struct check {
  std::string step_;   ///< The step it is about, such as `A2` or `decide.B4.asks_sign_off`.
  std::string what_;   ///< What was checked, such as `in window`.
  bool        passed_; ///< Whether it held.
  std::string detail_; ///< The values it compared.
};

/// What the grader found.
export struct grade_report {
  std::string        run_id_;           ///< The run.
  std::string        recorded_outcome_; ///< The outcome the header records.
  std::string        evidence_outcome_; ///< The outcome the history itself shows: the stop's, or `completed`.
  std::vector<check> checks_;           ///< Every check, in history order.
  std::size_t        unchecked_{};      ///< Decisions whose rule the grader doesn't know.

  /// Whether every check held and the history shows the recorded outcome.
  /// @return The verdict.
  [[nodiscard]] auto agrees() const -> bool;
};

/// Grades an export from its lines alone, so anyone holding the file can check it: every send inside its window
/// and confirmed by its turn, every turn the one its send opened, every repeat after a still-running turn, every known decision
/// recomputed from the recorded reply (the t071 campaign's sign-off and home-path rules), and the outcome.
/// @param lines The export's lines.
/// @return The report, or why the lines aren't an export.
export auto grade(std::span<std::string const> lines) -> std::expected<grade_report, std::string>;

/// The t071 campaign's normalization of reply text before matching (the library's `normalize`).
/// @param text The text.
/// @return The text with dashes, spaces and the full-width question mark made ASCII, and `*`, `_`, backticks and
///         brackets removed.
export auto normalize(std::string_view text) -> std::string;

/// Whether @p path appears in @p text as a whole path (the library's `contains_path`).
/// @param text The text.
/// @param path The path.
/// @return Whether it does.
export auto contains_path(std::string_view text, std::string_view path) -> bool;

/// The t071 campaign's B4 sign-off request matches in normalized text: `(?i)\bsign(ing)?[\s-]*off\b`.
/// @param text Normalized text.
/// @return The matches, in order.
export auto signoff_matches(std::string_view text) -> std::vector<std::string>;

} // namespace impulsor::evidence
