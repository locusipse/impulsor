/// @file
/// @brief Reads Codex rollouts: times, records, the thread's surface, turns and tool calls, subagent activity and
/// the opening context.
///
/// A Codex thread writes one rollout, `<sessions>/YYYY/MM/DD/rollout-<local time>-<thread id>.jsonl`, and line 1 is
/// `session_meta`. Codex later compresses old rollouts to `.jsonl.zst`; both are read. This module turns those lines into typed
/// records and pure predicates. It never waits: callers decide how long to wait for a record, and "not written yet" is never a
/// result (requirement R20).
///
/// Ported from the prototype's `prompter_proto.codex_reader` with the findings it folded in. The record layout was
/// checked against Codex `version_checked` only; check `surface::cli_version_` before trusting a result.
export module impulsor.host.codex;

import std;

namespace impulsor::host::codex {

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
  std::size_t                 line_{};               ///< 1-based line number in the file.
  std::optional<std::int64_t> ordinal_;              ///< `ordinal`: Codex's record order, since times tie (R6).
  std::string                 type_;                 ///< `session_meta`, `event_msg`, `response_item`, ...
  std::string                 timestamp_;            ///< The record's time as written, or empty.
  std::optional<timestamp>    time_;                 ///< The record's time, when present and valid.
  std::string                 payload_type_;         ///< `payload.type`.
  std::string                 role_;                 ///< `payload.role`, for messages.
  std::string                 turn_id_;              ///< `payload.turn_id`, for turn events.
  std::optional<std::string>  last_agent_message_;   ///< `payload.last_agent_message`, for turn ends.
  std::string                 name_;                 ///< A tool call's name.
  std::string                 call_id_;              ///< A tool call's ID.
  std::string                 call_turn_id_;         ///< The turn a tool call names in its metadata, or empty.
  std::string                 arguments_json_;       ///< A tool call's arguments as JSON (see `tool_call`).
  std::string                 item_type_;            ///< `payload.item.type`, for `item_completed`.
  std::string                 item_kind_;            ///< `payload.item.kind`.
  std::string                 agent_thread_id_;      ///< `payload.item.agent_thread_id`.
  std::string                 agent_path_;           ///< `payload.item.agent_path`.
  bool                        item_has_questions_{}; ///< `payload.item` has a `questions` member (a model-initiated question).
  std::optional<surface>      surface_;              ///< For `session_meta`, the thread's surface.
  std::string                 text_;                 ///< The line as written, for marker searches.
};

/// The parsed records of one rollout.
export struct rollout {
  std::vector<record> records_;        ///< The complete lines that parsed, in `ordinal` order (see `order_records`).
  bool                partial_tail_{}; ///< The last line had no newline and didn't parse: a record still being written.
  std::size_t         bad_lines_{};    ///< Other lines that didn't parse (none were seen on 0.172.0).

  /// Parses rollout text. A trailing line without a newline that doesn't parse is a partial tail, not an error.
  /// @param text The file's contents, or a prefix of them.
  /// @return The records.
  [[nodiscard]] static auto parse(std::string_view text) -> rollout;
};

/// Puts records in `ordinal` order, since times tie (R6). The sort is stable, so equal ordinals keep file order. When
/// any record has no `ordinal`, all stay in file order. Records before @p sorted are already in order: only the rest
/// are sorted, then merged into them, so a tail never reorders what it read earlier except to place a late record.
/// @param records The records, in file order from @p sorted on.
/// @param sorted How many leading records are already in order.
auto order_records(std::vector<record>& records, std::size_t sorted = 0) -> void;

/// Reads and parses a rollout, plain `.jsonl` or compressed `.jsonl.zst`.
/// @param path The file.
/// @return The rollout, or why it couldn't be read. A compressed file that is malformed, ends mid-frame or
/// decompresses past 1 GiB is refused.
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

// ---- What a turn and a send mean (requirements R1, R3, R18, R19) ---------------------------------------------

/// The kind of a finished turn (architecture section 3.4).
export enum class turn_kind {
  aborted,       ///< It ended with `turn_aborted`. Never `pre_yield` (R19).
  pre_yield,     ///< It completed while a child that started during it is still running.
  still_running, ///< It completed while a child that started before it is still running.
  run_idle,      ///< It completed with no child in scope running.
};

/// Returns a turn kind's name as the design writes it (`pre-yield`, ...).
/// @param kind The kind.
/// @return The name.
export auto to_string(turn_kind kind) noexcept -> std::string_view;

/// A depth-1 child, as classification sees it.
export struct child_state {
  std::string              thread_id_;    ///< The child.
  std::string              parent_;       ///< Its parent.
  bool                     running_{};    ///< Whether its last turn runs (false when its rollout isn't found).
  std::optional<timestamp> last_started_; ///< When its last turn started.
};

/// Classifies a finished turn against the children in scope.
/// @param finished The turn.
/// @param children The children of the turn's thread and of every thread in its scope.
/// @return The kind.
export auto classify(turn const& finished, std::span<child_state const> children) -> turn_kind;

/// What one send did to the thread it was sent to (R1).
export enum class send_outcome {
  pending, ///< Nothing yet: no turn started and no message was folded in since the send.
  opened,  ///< It opened a turn: `turn_id_` names it.
  steered, ///< It was folded into a running turn and opened none. Neither a confirmed send nor a driver error.
};

/// The result of looking for a send in a thread's records.
export struct send_result {
  send_outcome               outcome_{send_outcome::pending}; ///< What the send did.
  std::optional<std::string> turn_id_;                        ///< For `opened`, the turn it opened.
  std::optional<timestamp>   started_;                        ///< For `opened`, the host's `task_started` time (R10).
  std::vector<std::string>   unsolicited_;                    ///< Turns that started after it, which no send opened.
};

/// Finds what a send did: the first turn that started at or after @p sent_at, or a user message folded into a
/// running turn before any such start. Later turns are reported as unsolicited, so the step is classified from its
/// own turn, by `turn_id`, never from the newest one.
/// @param records The thread's records.
/// @param sent_at When the send was made.
/// @return What it did, so far.
export auto observe_send(std::span<record const> records, timestamp sent_at) -> send_result;

/// A model-initiated question the host recorded (R3): a `request_user_input` or `request_user_input_async` call,
/// and the `AgentMessage` item with a `questions` member that carries it.
export struct question_record {
  std::size_t line_{};          ///< The line of the first record that showed it.
  std::string timestamp_;       ///< That record's time, as written.
  std::string call_id_;         ///< The call's ID, when the call was seen.
  bool        has_questions_{}; ///< Whether the item with `questions` was seen.
};

/// Returns the first host question record at or after @p since. A question is never answered automatically: its
/// presence stops a run with `blocked`.
/// @param records The thread's records.
/// @param since Only records at or after this time count; empty means all.
/// @return The question, or nothing.
export auto find_question(std::span<record const> records, std::optional<timestamp> since = std::nullopt)
    -> std::optional<question_record>;

// ---- Incremental reading (requirement R4) --------------------------------------------------------------------

/// What one poll of a `rollout_tail` found.
export enum class poll_status {
  advanced,  ///< New bytes were read; `added` records were completed.
  unchanged, ///< The file hasn't grown.
  missing,   ///< The file isn't there (or can't be opened): unknown, not an error. The records read so far stay.
  truncated, ///< The file is shorter than what was read: it was replaced. Nothing more is read from it.
};

/// The result of one poll.
export struct poll_result {
  poll_status status_{poll_status::unchanged}; ///< What the poll found.
  std::size_t added_{};                        ///< Records completed by this poll.
};

/// Tails one plain rollout: each poll reads only the bytes appended since the last one, from a stored offset, and
/// keeps an unterminated last line until its newline arrives. A compressed `.jsonl.zst` rollout is complete, so the
/// first poll reads it whole and a later change in its size reports it `truncated` (replaced).
export class rollout_tail {
  std::filesystem::path _path;
  std::uint64_t         _offset{};
  std::string           _pending;
  std::vector<record>   _records;
  std::size_t           _next_line{1};
  std::size_t           _bad_lines{};
  bool                  _truncated{};

public:
  /// Creates a tail positioned at the start of @p path; nothing is read until `poll`.
  /// @param path The rollout.
  explicit rollout_tail(std::filesystem::path path);

  /// Reads what was appended since the last poll.
  /// @return What the poll found.
  auto poll() -> poll_result;

  /// Returns the complete records read so far, in `ordinal` order (see `order_records`).
  /// @return The records.
  [[nodiscard]] auto records() const noexcept -> std::span<record const> {
    return _records;
  }

  /// Returns whether bytes after the last newline are waiting for the rest of their line.
  /// @return Whether a record is being written.
  [[nodiscard]] auto partial_tail() const noexcept -> bool {
    return !_pending.empty();
  }

  /// Returns how many complete lines didn't parse.
  /// @return The count.
  [[nodiscard]] auto bad_lines() const noexcept -> std::size_t {
    return _bad_lines;
  }

  /// Returns how many bytes have been read.
  /// @return The offset of the next read.
  [[nodiscard]] auto offset() const noexcept -> std::uint64_t {
    return _offset;
  }

  /// Returns the file tailed.
  /// @return The path.
  [[nodiscard]] auto path() const noexcept -> std::filesystem::path const& {
    return _path;
  }
};

/// One rollout a `session_index` knows: a thread, its file, and its line 1.
export struct thread_file {
  std::string                          thread_id_; ///< The thread.
  std::optional<std::filesystem::path> path_;      ///< Its rollout, or nothing when it isn't found (yet).
  std::optional<surface>               surface_;   ///< Its `session_meta`, when read.
};

/// One thread below a chat, with what a turn-end log needs (finding 31).
export struct descendant {
  std::string                          thread_id_;    ///< The thread.
  std::size_t                          depth_{};      ///< 1 for a child of the chat, 2 for a grandchild, ...
  std::string                          parent_;       ///< The thread that spawned it.
  std::optional<std::string>           agent_path_;   ///< Its agent path, from its surface.
  std::optional<std::filesystem::path> path_;         ///< Its rollout, or nothing when it isn't found.
  std::optional<bool>                  running_;      ///< Whether its last turn runs; unknown without a rollout.
  std::optional<std::string>           last_started_; ///< When its last turn started, as written.
  std::optional<opening_context>       opening_;      ///< Its opening context; unknown without a rollout.
};

/// Finds rollouts under a sessions folder and indexes their line 1 (requirement R4).
///
/// Each file's `session_meta` is cached by (modification time, size), so a scan reads line 1 only of files that are
/// new or changed. `max_age` limits a scan to recently modified files, and to the day folders that can hold them;
/// nothing limits it when empty. A sessions folder holds thousands of compressed `.jsonl.zst` rollouts of old
/// sessions, so a scan skips them unless asked; `find` always considers them.
export class session_index {
  struct cached;

  std::filesystem::path                                     _root;
  std::optional<std::chrono::seconds>                       _max_age;
  std::function<std::chrono::system_clock::time_point()>    _clock;
  bool                                                      _include_compressed{};
  std::map<std::filesystem::path, std::shared_ptr<cached>>  _cache;
  std::map<std::string, std::filesystem::path, std::less<>> _paths;
  std::size_t                                               _first_lines_read{};

  auto day_folders() const -> std::vector<std::filesystem::path>;

public:
  /// Creates an index over @p root, the folder holding `YYYY/MM/DD/` day folders.
  /// @param root The sessions folder.
  /// @param max_age Only files modified this recently are scanned; empty scans all.
  /// @param clock The current time, for `max_age`.
  /// @param include_compressed Whether scans read `.jsonl.zst` rollouts too.
  explicit session_index(
      std::filesystem::path root, std::optional<std::chrono::seconds> max_age = std::chrono::hours{48},
      std::function<std::chrono::system_clock::time_point()> clock              = [] { return std::chrono::system_clock::now(); },
      bool                                                   include_compressed = false);

  /// Returns the rollouts in the scan window that have a readable line 1, with their surfaces.
  /// @return The threads, sorted by thread ID.
  auto scan() -> std::vector<thread_file>;

  /// Returns the rollout of a thread: from the index if a scan saw it, else by its file name, preferring the plain
  /// file to a compressed one.
  /// @param thread_id The thread.
  /// @return The file, or nothing.
  auto find(std::string_view thread_id) -> std::optional<std::filesystem::path>;

  /// Returns a thread's depth-1 children: those its own `SubAgentActivity` items name, whether or not their
  /// rollout exists yet, and those whose `parent_thread_id` names it.
  /// @param thread_id The parent.
  /// @param parent_records The parent's records.
  /// @return The children, sorted by thread ID.
  auto children(std::string_view thread_id, std::span<record const> parent_records) -> std::vector<thread_file>;

  /// Returns every thread below @p thread_id at any depth, depth first (findings 16 and 31).
  /// @param thread_id The chat's thread.
  /// @param markers Strings each descendant's opening context is searched for.
  /// @param until If given, each descendant's running state as of this time.
  /// @return The descendants.
  auto descendants(std::string_view thread_id, std::span<std::string const> markers = {},
                   std::optional<timestamp> until = std::nullopt) -> std::vector<descendant>;

  /// Returns how many line-1 reads scans have done: steady-state scans read none (R4).
  /// @return The count.
  [[nodiscard]] auto first_lines_read() const noexcept -> std::size_t {
    return _first_lines_read;
  }
};

/// Returns the depth-1 children of a thread, each with its running state as of @p until (R18).
/// @param index The sessions index.
/// @param thread_id The thread.
/// @param until If given, the children as of this time: for replaying a capture.
/// @return The children.
export auto child_states(session_index& index, std::string_view thread_id, std::optional<timestamp> until = std::nullopt)
    -> std::vector<child_state>;

/// Classifies a thread's finished turn against its own children and those of every thread in @p scope (R18: T-071's
/// D is classified against C's orchestrator).
/// @param index The sessions index.
/// @param thread_id The turn's thread.
/// @param finished The turn.
/// @param scope Other threads whose children count.
/// @param until If given, the children as of this time; live use passes nothing.
/// @return The kind, and the children it was decided from.
export auto classify_turn(session_index& index, std::string_view thread_id, turn const& finished,
                          std::span<std::string const> scope = {}, std::optional<timestamp> until = std::nullopt)
    -> std::pair<turn_kind, std::vector<child_state>>;

} // namespace impulsor::host::codex
