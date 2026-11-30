/// @file
/// @brief Reads Codex rollouts: times, records, the thread's surface, turns and tool calls, subagent activity and
/// the opening context.
///
/// A Codex thread writes one rollout, `<sessions>/YYYY/MM/DD/rollout-<local time>-<thread id>.jsonl`, and line 1 is
/// `session_meta`. This module turns those lines into typed records and pure predicates. It never waits: callers
/// decide how long to wait for a record, and "not written yet" is never a result (requirement R20).
///
/// Ported from the prototype's `prompter_proto.codex_reader` with the findings it folded in. The record layout was
/// checked against Codex `version_checked` only; check `surface::cli_version_` before trusting a result.
export module prompter.host.codex;

import std;

namespace prompter::host::codex {

/// The Codex version whose rollouts this reader was checked against.
export inline constexpr std::string_view version_checked = "0.172.0";

/// The heading of the skill list in a thread's opening developer message.
export inline constexpr std::string_view skills_mark = "### Available skills";

/// A UTC point in time, to the nanosecond.
export using timestamp = std::chrono::sys_time<std::chrono::nanoseconds>;

/// Parses an ISO 8601 time with a `Z` or `±HH:MM` offset and any fractional-second precision (requirement R6).
/// @param text The time as written, such as `2026-11-29T17:19:56.306Z`.
/// @return The time, or nothing when the text isn't such a time. A time without an offset is refused.
export auto parse_time(std::string_view text) -> std::optional<timestamp>;

/// Converts an epoch number as rollouts write it: milliseconds above 1e11, seconds otherwise.
/// @param value Epoch seconds or milliseconds.
/// @return The time.
export auto from_epoch(std::int64_t value) -> timestamp;

/// Converts a `{secs, nanos}` duration as rollouts write it.
/// @param seconds Whole seconds.
/// @param nanoseconds The remaining nanoseconds.
/// @return The duration.
export auto from_duration(std::int64_t seconds, std::int64_t nanoseconds) -> std::chrono::nanoseconds;

/// Identity fields from `session_meta`, line 1 of a rollout (findings 25 and 29).
export struct surface {
  std::optional<std::string>  thread_id_;        ///< The thread's ID.
  std::optional<std::string>  source_;           ///< `vscode` (TUI on the shared daemon), `exec`, `cli`, or `subagent`.
  std::optional<std::string>  originator_;       ///< Such as `codex-tui`.
  std::optional<std::string>  cli_version_;      ///< The Codex version that wrote the file.
  std::optional<std::string>  cwd_;              ///< The thread's working directory.
  std::optional<std::string>  created_;          ///< The thread's creation time, as written.
  std::optional<std::string>  thread_source_;    ///< `thread_source`, when present.
  std::optional<std::string>  parent_thread_id_; ///< For a subagent, the thread that spawned it.
  std::optional<std::int64_t> depth_;            ///< For a subagent, its depth below the top-level thread.
  std::optional<std::string>  agent_path_;       ///< For a subagent, its agent path.
};

/// One line of a rollout, with the fields the reader uses.
export struct record {
  std::size_t                line_{};             ///< 1-based line number: Codex's write order, since times tie (R6).
  std::string                type_;               ///< `session_meta`, `event_msg`, `response_item`, ...
  std::string                timestamp_;          ///< The record's time as written, or empty.
  std::optional<timestamp>   time_;               ///< The record's time, when present and valid.
  std::string                payload_type_;       ///< `payload.type`.
  std::string                role_;               ///< `payload.role`, for messages.
  std::string                turn_id_;            ///< `payload.turn_id`, for turn events.
  std::optional<std::string> last_agent_message_; ///< `payload.last_agent_message`, for turn ends.
  std::string                name_;               ///< A tool call's name.
  std::string                call_id_;            ///< A tool call's ID.
  std::string                call_turn_id_;       ///< The turn a tool call names in its metadata, or empty.
  std::string                arguments_json_;     ///< A tool call's arguments as JSON (see `tool_call`).
  std::string                item_type_;          ///< `payload.item.type`, for `item_completed`.
  std::string                item_kind_;          ///< `payload.item.kind`.
  std::string                agent_thread_id_;    ///< `payload.item.agent_thread_id`.
  std::string                agent_path_;         ///< `payload.item.agent_path`.
  std::optional<surface>     surface_;            ///< For `session_meta`, the thread's surface.
  std::string                text_;               ///< The line as written, for marker searches.
};

/// The parsed records of one rollout.
export struct rollout {
  std::vector<record> records_;        ///< The complete lines that parsed, in file order.
  bool                partial_tail_{}; ///< The last line had no newline and didn't parse: a record still being written.
  std::size_t         bad_lines_{};    ///< Other lines that didn't parse (none were seen on 0.172.0).

  /// Parses rollout text. A trailing line without a newline that doesn't parse is a partial tail, not an error.
  /// @param text The file's contents, or a prefix of them.
  /// @return The records.
  [[nodiscard]] static auto parse(std::string_view text) -> rollout;
};

/// Reads and parses a plain `.jsonl` rollout.
/// @param path The file.
/// @return The rollout, or why it couldn't be read.
export auto load(std::filesystem::path const& path) -> std::expected<rollout, std::string>;

/// Returns the thread's surface.
/// @param records The rollout's records.
/// @return The surface, or nothing while line 1 isn't written yet.
export auto read_surface(std::span<record const> records) -> std::optional<surface>;

/// One tool call (finding 32).
export struct tool_call {
  std::string name_;           ///< The tool's name.
  std::string kind_;           ///< `function_call` or `custom_tool_call`.
  std::string arguments_json_; ///< The arguments object; `{"input": ...}` for a custom call; a JSON string if unparsable.
  std::string call_id_;        ///< The call's ID.
  std::string timestamp_;      ///< The call's time, as written.
};

/// Returns one argument of a tool call.
/// @param call The call.
/// @param key The argument's name.
/// @return The argument's value as JSON text, or nothing if the arguments have no such member.
export auto argument(tool_call const& call, std::string_view key) -> std::optional<std::string>;

/// Returns the names of a tool call's arguments, sorted.
/// @param call The call.
/// @return The names; empty when the arguments aren't an object.
export auto argument_names(tool_call const& call) -> std::vector<std::string>;

/// A turn, from `task_started` to `task_complete` or `turn_aborted`.
export struct turn {
  std::string                turn_id_;      ///< The turn's ID.
  std::string                started_;      ///< When it started, as written.
  std::optional<timestamp>   started_time_; ///< When it started.
  std::optional<std::string> ended_;        ///< When it ended, as written; nothing while it runs.
  std::optional<timestamp>   ended_time_;   ///< When it ended.
  std::optional<std::string> end_type_;     ///< `task_complete` or `turn_aborted`.
  std::optional<std::string> last_message_; ///< The agent's last message, from the end event.
  std::vector<tool_call>     calls_;        ///< Its tool calls, in order.

  /// Returns whether the turn is still running.
  /// @return Whether it has no end yet.
  [[nodiscard]] auto running() const noexcept -> bool {
    return !ended_.has_value();
  }

  /// Returns the calls of one tool.
  /// @param name The tool's name.
  /// @return Those calls, in order.
  [[nodiscard]] auto calls_named(std::string_view name) const -> std::vector<tool_call>;
};

/// Returns a thread's turns, in order (requirement R19 for the orphan ends).
///
/// Ends pair with starts by `turn_id`; an end without one closes the last open turn. An end with no matching
/// running turn is ignored: some child rollouts begin with a zero-length `task_complete` and `turn_aborted` pair.
/// A call goes to the turn its metadata names, else to the last running turn.
/// @param records The rollout's records.
/// @param until If given, only records at or before this time count: the thread as a poll then would have seen it.
/// @return The turns.
export auto read_turns(std::span<record const> records, std::optional<timestamp> until = std::nullopt) -> std::vector<turn>;

/// A `SubAgentActivity` item from a parent's own rollout. Depth-2 children appear only in their depth-1 parent's.
export struct subagent_event {
  std::string kind_;            ///< `started`, `completed`, `interacted` or `interrupted`.
  std::string agent_thread_id_; ///< The child thread.
  std::string agent_path_;      ///< The child's agent path.
  std::string timestamp_;       ///< When it was recorded, as written.
};

/// Returns the parent's own `SubAgentActivity` items, in order.
/// @param records The parent's records.
/// @return The items.
export auto read_subagent_activity(std::span<record const> records) -> std::vector<subagent_event>;

/// The developer records a thread's first turn opens with (findings 14 and 19, requirement R20).
export struct opening_context {
  bool                        ready_{}; ///< The first user message exists and a developer record before it has the skill list.
  bool                        skill_list_{};     ///< A developer record before the user message has the skill list.
  std::map<std::string, bool> found_;            ///< Each searched marker: whether a record before the user message has it.
  std::optional<std::size_t>  user_index_;       ///< The user message's index in the records.
  std::size_t                 records_before_{}; ///< Records before it, `session_meta` excluded.

  /// Returns whether a marker was found. Until `ready_`, nothing is found: "absent so far" is not a result.
  /// @param marker The marker.
  /// @return Whether a record before the user message contains it.
  [[nodiscard]] auto lists(std::string_view marker) const -> bool;
};

/// Applies the readiness rule: the opening context is complete once the first `response_item` message with role
/// `user` exists. `session_meta`, whose base instructions also carry the skill heading, never counts.
/// @param records The thread's records.
/// @param markers Strings to search for in the records before the user message.
/// @return The opening context.
export auto read_opening_context(std::span<record const> records, std::span<std::string const> markers = {}) -> opening_context;

} // namespace prompter::host::codex
