/// @file
/// @brief planar-impulsor's own tables (design 3.8, gap G6): runs by campaign, chat bindings, fixture locks and
/// operator notes.
///
/// They live in the engine's database file as their own migration series, recorded in `_impulsor_migrations`
/// (engine ADR-0005). They reference engine runs; the engine never reads them, so nothing here can change a run's
/// control flow (R15). Each `tables` owns its own connection, so the activities and the command line can use it
/// beside the engine's.
export module impulsor.store;

import centurion.engine.store;
import std;

namespace impulsor::store {

/// The version table of planar-impulsor's migrations.
export inline constexpr std::string_view migrations_table = "_impulsor_migrations";

/// The outcomes a run ends with (design 3.5), and the exit code of each.
export enum class outcome : std::uint8_t {
  completed,        ///< 0: the scenario finished and every expectation held.
  driver_error,     ///< 2: the backend or the host failed.
  needs_session,    ///< 3: unexpected state; a person decides.
  blocked,          ///< 4: an approval or question is pending; never answered.
  crash,            ///< 5: the runner or the engine failed unexpectedly.
  nondeterministic, ///< 6: the scenario diverged from its own history.
};

/// Returns an outcome's name, such as `needs_session`.
/// @param value The outcome.
/// @return Its name.
export auto to_string(outcome value) noexcept -> std::string_view;

/// Parses an outcome's name.
/// @param text The name.
/// @return The outcome, or nothing.
export auto parse_outcome(std::string_view text) -> std::optional<outcome>;

/// Returns the process exit code for an outcome.
/// @param value The outcome.
/// @return 0, or 2 to 6.
export auto exit_code(outcome value) noexcept -> int;

/// One scenario run, as impulsor recorded it.
export struct run_record {
  std::string                                        run_id_;     ///< The engine run.
  std::string                                        campaign_;   ///< Its campaign.
  std::string                                        scenario_;   ///< Its scenario, such as `t071/a`.
  centurion::engine::store::timestamp                started_at_; ///< When it was started.
  std::optional<outcome>                             outcome_{};  ///< How it ended, once known.
  std::optional<centurion::engine::store::timestamp> ended_at_{}; ///< When it ended.
  std::string                                        fixture_{};  ///< Its fixture directory; empty if none was recorded.
};

/// One chat bound to a run: where it runs and which host thread it is.
export struct chat_binding {
  std::string                                        run_id_;        ///< The run that launched it.
  std::string                                        chat_;          ///< Its label, such as `A`.
  std::string                                        workspace_id_;  ///< Its herdr workspace.
  std::string                                        pane_id_;       ///< Its pane.
  std::optional<std::int64_t>                        pid_{};         ///< The agent's process.
  std::optional<std::string>                         thread_id_{};   ///< Its host thread.
  centurion::engine::store::timestamp                launched_at_;   ///< When it was launched.
  std::optional<centurion::engine::store::timestamp> released_at_{}; ///< When it was released, if it was.
};

/// An operator's note on a run (design 3.7).
export struct note {
  std::int64_t                        id_{};       ///< Its number.
  std::string                         run_id_;     ///< The run.
  std::optional<std::int64_t>         ref_seq_{};  ///< The run event it refers to.
  std::string                         author_;     ///< `operator`, `human` or `self-report`.
  std::string                         text_;       ///< The note.
  centurion::engine::store::timestamp created_at_; ///< When it was written.
};

/// A failed operation: the store's own error, or a refusal such as a held lock.
export using error = centurion::engine::store::error;

/// planar-impulsor's tables in one database file.
export class tables {
  centurion::engine::store::database _database;

  explicit tables(centurion::engine::store::database opened);

public:
  /// Opens the file, which must already hold the engine's schema, and applies impulsor's migrations.
  /// @param path The engine's database file. `:memory:` gives a private database no engine run is in.
  /// @return The tables, or the open or migration error.
  [[nodiscard]] static auto open(std::filesystem::path const& path) -> std::expected<tables, error>;

  /// Records a run's start.
  /// @param record The run; its outcome is empty.
  /// @return Nothing, or the store's error.
  auto record_start(run_record const& record) -> std::expected<void, error>;

  /// Records how a run ended.
  /// @param run_id The run.
  /// @param how Its outcome.
  /// @param at When it ended.
  /// @return Nothing, or the store's error.
  auto record_end(std::string_view run_id, outcome how, centurion::engine::store::timestamp at) -> std::expected<void, error>;

  /// Returns the latest run of @p scenario in @p campaign other than @p excluding (R22).
  /// @param campaign The campaign.
  /// @param scenario The scenario.
  /// @param excluding A run to leave out, such as the one asking.
  /// @return The run, nothing, or the store's error.
  [[nodiscard]] auto latest_run(std::string_view campaign, std::string_view scenario, std::string_view excluding) const
      -> std::expected<std::optional<run_record>, error>;

  /// Returns a run.
  /// @param run_id The run.
  /// @return The run, nothing, or the store's error.
  [[nodiscard]] auto run(std::string_view run_id) const -> std::expected<std::optional<run_record>, error>;

  /// Returns the latest runs, newest first.
  /// @param limit How many.
  /// @return The runs, or the store's error.
  [[nodiscard]] auto runs(std::size_t limit) const -> std::expected<std::vector<run_record>, error>;

  /// Returns every run of a campaign, oldest first.
  /// @param campaign The campaign.
  /// @return Its runs, or the store's error.
  [[nodiscard]] auto campaign_runs(std::string_view campaign) const -> std::expected<std::vector<run_record>, error>;

  /// Binds a chat to its run.
  /// @param binding The chat.
  /// @return Nothing, or the store's error (`conflict` if the run already has that chat).
  auto bind_chat(chat_binding const& binding) -> std::expected<void, error>;

  /// Returns the chats a run launched.
  /// @param run_id The run.
  /// @return Its chats in launch order, or the store's error.
  [[nodiscard]] auto chats(std::string_view run_id) const -> std::expected<std::vector<chat_binding>, error>;

  /// Returns every chat still registered, in any run (R13).
  /// @return The chats not yet released, or the store's error.
  [[nodiscard]] auto registered_chats() const -> std::expected<std::vector<chat_binding>, error>;

  /// Returns every fixture a run of this database used, even after its campaign was released, most recently used
  /// first. Runs recorded before impulsor kept fixtures have none.
  /// @return The fixture directories, or the store's error.
  [[nodiscard]] auto fixtures() const -> std::expected<std::vector<std::string>, error>;

  /// Locks a fixture for a campaign: free, or already held by the same campaign (R13).
  /// @param fixture The fixture directory.
  /// @param campaign The campaign.
  /// @param at When.
  /// @return Nothing, the campaign that holds it, or the store's error.
  auto lock_fixture(std::string_view fixture, std::string_view campaign, centurion::engine::store::timestamp at)
      -> std::expected<std::optional<std::string>, error>;

  /// Releases a campaign: its fixture locks go, and its chats are marked released (R23).
  /// @param campaign The campaign.
  /// @param at When.
  /// @return How many chats were released, or the store's error.
  auto release_campaign(std::string_view campaign, centurion::engine::store::timestamp at) -> std::expected<std::size_t, error>;

  /// Adds an operator's note to a run (design 3.7).
  /// @param added The note; its ID is assigned.
  /// @return The note's ID, or the store's error.
  auto add_note(note const& added) -> std::expected<std::int64_t, error>;

  /// Returns a run's notes in order.
  /// @param run_id The run.
  /// @return The notes, or the store's error.
  [[nodiscard]] auto notes(std::string_view run_id) const -> std::expected<std::vector<note>, error>;
};

} // namespace impulsor::store
