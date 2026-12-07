/// @file
/// @brief The run viewer (architecture 3.10): runs at a glance, and one run as lanes per chat, with the window of the step
/// it waits on and the operator's notes, live or replayed step by step.
///
/// It only reads: impulsor's tables and the engine's history, through the same export a grader reads
/// (`impulsor.evidence`), so the viewer never shows what the export wouldn't. FTXUI draws it; the drawing functions
/// here return text at a fixed size, for `impulsor view --once` and the tests, and `interactive` runs the full-screen
/// loop.
export module impulsor.viewer;

import centurion.engine.store;
import impulsor.store;
import std;

namespace impulsor::viewer {

/// One run in the overview.
export struct run_row {
  store::run_record record_; ///< Impulsor's record of it.
  std::string       status_; ///< The engine's status: `waiting_activity`, `completed`, `failed`, ...
};

/// One step of a run, as a lane shows it.
export struct step_row {
  std::optional<std::uint64_t> seq_{};      ///< The history event; nothing for a note.
  std::string                  time_;       ///< `HH:MM:SS`, UTC.
  std::optional<std::string>   chat_{};     ///< Its chat's lane; nothing for the run's own lane.
  std::string                  author_;     ///< Who observed it.
  std::string                  kind_;       ///< `sent`, `turn_ended`, `note`, ...
  std::optional<std::string>   step_{};     ///< The scenario's step ID.
  std::string                  summary_;    ///< One line.
  bool                         excluded_{}; ///< Excluded from grading.
};

/// The step a run waits on, and its window.
export struct pending_step {
  std::string                 step_;            ///< The step ID.
  std::string                 activity_;        ///< Such as `impulsor.send@1`.
  std::optional<std::string>  chat_{};          ///< Its chat.
  std::optional<std::int64_t> not_before_ms_{}; ///< The window opens.
  std::optional<std::int64_t> deadline_ms_{};   ///< The window closes.
};

/// One run, ready to draw.
export struct run_detail {
  std::string                 run_id_;    ///< The run.
  std::string                 scenario_;  ///< Its scenario.
  std::string                 campaign_;  ///< Its campaign.
  std::string                 status_;    ///< The engine's status.
  std::optional<std::string>  outcome_{}; ///< Its outcome, once ended.
  std::vector<std::string>    chats_;     ///< Its chats, in launch order: one lane each.
  std::vector<step_row>       steps_;     ///< Its steps, then its notes.
  std::optional<pending_step> pending_{}; ///< What it waits on, while it runs.
};

/// Reads the latest runs, newest first.
/// @param tables Impulsor's tables.
/// @param workflows The engine's runs.
/// @param limit How many.
/// @return The rows, or why they can't be read.
export auto load_runs(store::tables const& tables, centurion::engine::store::workflow_repository const& workflows,
                      std::size_t limit) -> std::expected<std::vector<run_row>, std::string>;

/// Reads one run.
/// @param workflows The engine's runs and history.
/// @param activities The engine's activities.
/// @param tables Impulsor's tables.
/// @param run_id The run.
/// @return The run, or why it can't be read.
export auto load_run(centurion::engine::store::workflow_repository const& workflows,
                     centurion::engine::store::activity_repository const& activities, store::tables const& tables,
                     std::string_view run_id) -> std::expected<run_detail, std::string>;

/// Draws the overview.
/// @param rows The runs.
/// @param selected The highlighted row.
/// @param width Columns.
/// @param height Rows.
/// @return The screen's text.
export auto render_overview(std::span<run_row const> rows, std::size_t selected, int width, int height) -> std::string;

/// Draws one run as lanes.
/// @param detail The run.
/// @param shown How many steps to show: all of them live, fewer while replaying.
/// @param now_ms The time, in epoch milliseconds, for the countdown.
/// @param width Columns.
/// @param height Rows.
/// @return The screen's text.
export auto render_run(run_detail const& detail, std::size_t shown, std::int64_t now_ms, int width, int height) -> std::string;

/// What the interactive viewer reads, opened afresh for each refresh so it sees other processes' writes.
export struct sources {
  /// Reads the overview.
  std::function<std::expected<std::vector<run_row>, std::string>()> runs_;
  /// Reads one run.
  std::function<std::expected<run_detail, std::string>(std::string_view)> run_;
};

/// Runs the full-screen viewer until `q`. Up and down pick a run, Enter opens it, Esc goes back; in a run, Left and
/// Right replay it step by step, and End goes back to live.
/// @param from What to read.
/// @param run A run to open first, if any.
/// @return The exit code.
export auto interactive(sources const& from, std::optional<std::string> run) -> int;

} // namespace impulsor::viewer
