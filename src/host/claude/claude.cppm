/// @file
/// @brief The Claude Code reader (architecture 3.4, v2): hook events from a per-run spool, and turns from the transcript.
///
/// Claude Code runs a command for each hook event it fires, with the event as JSON on stdin. A test-only settings
/// file (`settings_json`) registers `impulsor claude-hook --spool <file>` for the events the driver needs, and that
/// command appends each event, stamped with its arrival time, as one line of the spool. The reader tails the spool
/// and the session's transcript JSONL by offset, as the Codex reader tails rollouts (R4).
///
/// Hooks are the host signal (R3): `PermissionRequest`, and a `Notification` of type `permission_prompt`, mean an
/// approval is pending, with evidence `host`. `UserPromptSubmit` confirms a send opened a turn (R10), `Stop` ends it,
/// and `SubagentStop` ends a subagent. The transcript carries what the hooks don't: the turn's reply and tool calls.
///
/// Account fields (`session-owner` records, account IDs) are never read into a record.
export module impulsor.host.claude;

import std;

namespace impulsor::host::claude {

/// Where the formats were taken from: hook payloads from the hooks reference, the transcript's layout from a local
/// transcript's record types and keys. Not yet checked against a recorded run. Two documented limits matter: in an
/// interactive session Claude Code holds hooks back until its folder-trust dialog is accepted, which the driver never
/// does, so a fixture folder must be trusted beforehand; and hooks given through `--settings` are documented only
/// indirectly, so the settings file goes in the fixture's `.claude/settings.json`.
export inline constexpr std::string_view formats_checked = "hooks reference 2026-12; transcript layout 2026-12";

/// A time as Claude Code writes it, to the millisecond or finer.
export using timestamp = std::chrono::sys_time<std::chrono::milliseconds>;

/// Parses an ISO-8601 UTC time such as `2026-12-01T10:00:00.123Z`.
/// @param text The time.
/// @return The time, or nothing when it doesn't parse.
export auto parse_time(std::string_view text) -> std::optional<timestamp>;

// ---- Lines read by offset (R4) ---------------------------------------------------------------------------------

/// What one poll of a growing file found.
export enum class poll_status : std::uint8_t {
  advanced,  ///< New complete lines were read.
  unchanged, ///< Nothing new.
  missing,   ///< The file isn't there: unknown, not an error.
  truncated, ///< The file is shorter than what was read: it was replaced.
};

/// Reads complete lines from a file as it grows, keeping its offset; a partial last line waits for its newline.
export class line_tail {
  std::filesystem::path    _path;
  std::uint64_t            _offset{};
  std::string              _pending;
  std::vector<std::string> _lines;
  bool                     _truncated{};

public:
  /// Tails @p path, which may not exist yet.
  /// @param path The file.
  explicit line_tail(std::filesystem::path path);

  /// Reads what the file gained.
  /// @return What the poll found.
  auto poll() -> poll_status;

  /// The complete lines read so far, in order.
  /// @return The lines, without newlines.
  [[nodiscard]] auto lines() const noexcept -> std::span<std::string const> {
    return _lines;
  }
};

// ---- Hook events -----------------------------------------------------------------------------------------------

/// One hook event as the spool holds it.
export struct hook_event {
  std::size_t                line_{};                  ///< 1-based line in the spool.
  timestamp                  received_at_{};           ///< When the hook command received it.
  std::string                event_;                   ///< `hook_event_name`, such as `Stop`.
  std::string                session_id_;              ///< The session.
  std::optional<std::string> transcript_path_{};       ///< The session's transcript.
  std::optional<std::string> cwd_{};                   ///< The session's working directory.
  std::optional<std::string> permission_mode_{};       ///< `default`, `plan`, `acceptEdits`, ...
  std::optional<std::string> source_{};                ///< SessionStart: `startup`, `resume`, `clear` or `compact`.
  std::optional<std::string> prompt_sha256_{};         ///< UserPromptSubmit: the prompt's digest; the text isn't kept.
  std::optional<bool>        stop_hook_active_{};      ///< Stop and SubagentStop.
  std::optional<std::string> agent_id_{};              ///< SubagentStart and SubagentStop: the subagent.
  std::optional<std::string> agent_type_{};            ///< SubagentStart and SubagentStop: its type; empty for Claude's own.
  std::optional<std::string> tool_name_{};             ///< PermissionRequest: the tool waiting for approval.
  std::optional<std::string> notification_type_{};     ///< Notification: such as `permission_prompt` or `idle_prompt`.
  std::optional<std::string> reason_{};                ///< SessionEnd: why it ended.
  std::optional<std::string> prompt_id_{};             ///< The prompt it belongs to, once there is one.
  std::optional<std::string> last_message_{};          ///< Stop and SubagentStop: `last_assistant_message`, the reply.
  std::optional<std::string> agent_transcript_path_{}; ///< SubagentStop: the subagent's own transcript.
  std::optional<std::size_t> background_tasks_{};      ///< Stop and SubagentStop: background tasks still running.
  std::optional<std::string> model_{};                 ///< SessionStart: the model.
  std::optional<std::string> effort_{};                ///< Stop and SubagentStop: `effort.level`, the effort in force.
  /// UserPromptSubmit: the task whose `<task-notification>` Claude Code submitted itself, when a background task
  /// (such as an Agent run in the background) finished. Nothing for a prompt someone typed.
  std::optional<std::string> task_id_{};

  /// Whether this is a subagent Claude Code runs for itself, with no type and no transcript of its own (seen live
  /// with 2.1.334), rather than one the conversation started.
  /// @return True for SubagentStart or SubagentStop with an empty or missing `agent_type`.
  [[nodiscard]] auto internal_subagent() const -> bool {
    return (event_ == "SubagentStart" || event_ == "SubagentStop") && agent_type_.value_or("").empty();
  }
};

/// Parses one spool line, `{"received_at": "<time>", "event": {<the hook's stdin>}}`.
/// @param text The line.
/// @param line Its 1-based number.
/// @return The event, or nothing for a line that isn't one.
export auto parse_hook_line(std::string_view text, std::size_t line) -> std::optional<hook_event>;

/// Writes one spool line for a hook's stdin.
/// @param stdin_json The JSON the hook received.
/// @param received_at When.
/// @return The line, without its newline, or why the input isn't a hook event.
export auto spool_line(std::string_view stdin_json, timestamp received_at) -> std::expected<std::string, std::string>;

/// The events a run registers hooks for.
export inline constexpr std::array<std::string_view, 8> hooked_events{"SessionStart",  "UserPromptSubmit", "Stop",
                                                                      "SubagentStart", "SubagentStop",     "PermissionRequest",
                                                                      "Notification",  "SessionEnd"};

/// Builds the test-only settings file that registers @p command for every hooked event (architecture 3.4).
/// @param command The hook command, such as `impulsor claude-hook --spool /run/x/spool.jsonl`.
/// @return The settings JSON.
export auto settings_json(std::string_view command) -> std::string;

/// Follows a run's spool.
export class spool {
  line_tail               _tail;
  std::vector<hook_event> _events;
  std::size_t             _parsed{};
  std::size_t             _bad{};

public:
  /// Follows @p path.
  /// @param path The spool.
  explicit spool(std::filesystem::path path);

  /// Reads what the spool gained.
  /// @return What the poll found.
  auto poll() -> poll_status;

  /// The events so far, in spool order.
  /// @return The events.
  [[nodiscard]] auto events() const noexcept -> std::span<hook_event const> {
    return _events;
  }

  /// Lines that weren't hook events.
  /// @return Their count.
  [[nodiscard]] auto bad_lines() const noexcept -> std::size_t {
    return _bad;
  }
};

/// What the hooks say about one session since a time.
export struct hook_state {
  std::optional<hook_event> prompt_submitted_{}; ///< The first UserPromptSubmit since then that isn't a notification (R10).
  std::optional<hook_event> stopped_{};          ///< The first Stop after that submit, or since then.
  std::optional<hook_event>
      approval_pending_{}; ///< A PermissionRequest or permission_prompt Notification not followed by a submit or Stop (R3).
  std::vector<hook_event>   subagents_stopped_; ///< SubagentStop events since then.
  std::vector<hook_event>   subagents_started_; ///< SubagentStart events since then.
  std::optional<hook_event> session_end_{};     ///< SessionEnd, if the session ended.
};

/// Reads @p session's hook events received at or after @p since.
/// @param events The spool's events.
/// @param session The session.
/// @param since The time a send or wait began.
/// @return What they say.
export auto observe_hooks(std::span<hook_event const> events, std::string_view session, timestamp since) -> hook_state;

// ---- The transcript --------------------------------------------------------------------------------------------

/// One transcript record, with only the fields the driver needs.
export struct transcript_record {
  std::size_t                line_{};        ///< 1-based line.
  std::string                type_;          ///< `user`, `assistant`, `system`, `attachment`, ...
  std::string                uuid_;          ///< The record's ID.
  std::optional<std::string> parent_uuid_{}; ///< The record it follows.
  std::string                session_id_;    ///< The session.
  std::optional<timestamp>   time_{};        ///< `timestamp`.
  bool                       sidechain_{};   ///< Written by a subagent.
  std::string                role_;          ///< `message.role`.
  bool                       prompt_{};      ///< A user record a person typed: string content, or text without tool results.
  bool                       tool_result_{}; ///< A user record carrying tool results.
  std::vector<std::string>   tool_uses_;     ///< An assistant record's tool names, in order.
  std::optional<std::string> text_{};        ///< The text blocks, joined; for a reply.
  std::optional<std::string> stop_reason_{}; ///< An assistant record's `message.stop_reason`.
  std::vector<std::string>   async_agents_;  ///< A tool result's agent started (`isAsync`) or resumed by SendMessage
                                             ///< (`resumedAgentId`) in the background, by ID.
  std::optional<std::string> skill_base_{};  ///< A skill's load: the directory Claude Code says it read the skill from.
  /// A message someone typed while Claude worked, handed to the running turn: a `queued_command` attachment in
  /// prompt mode (seen in Claude Code 2.1 transcripts). Its text; such a record is never a prompt and opens no turn.
  std::optional<std::string> queued_prompt_{};
};

/// Parses one transcript line.
/// @param line_text The line.
/// @param line Its 1-based number.
/// @return The record, or nothing for a line that isn't one (or a record type the driver doesn't read).
export auto parse_transcript_line(std::string_view line_text, std::size_t line) -> std::optional<transcript_record>;

/// One turn of the main conversation: from a typed prompt to the reply that ended it.
export struct turn {
  std::string                prompt_uuid_;         ///< The prompt record: the turn's ID.
  timestamp                  started_{};           ///< The prompt's time.
  std::optional<timestamp>   ended_{};             ///< The final reply's time; nothing while it runs.
  std::optional<std::string> reply_{};             ///< The final reply's text.
  std::vector<std::string>   tool_uses_;           ///< Tools the main conversation called during it.
  std::size_t                sidechain_records_{}; ///< Records subagents wrote during it.

  /// Whether it is still running.
  /// @return True until an `end_turn` reply.
  [[nodiscard]] auto running() const noexcept -> bool {
    return !ended_.has_value();
  }
};

/// Reads the main conversation's turns. Sidechain records count toward their turn but never start or end one.
/// @param records The transcript, in order.
/// @return The turns, in order.
export auto read_turns(std::span<transcript_record const> records) -> std::vector<turn>;

/// Where a turn has got to, counting the turns Claude Code starts itself to deliver a background task's result.
export struct turn_progress {
  std::optional<hook_event> stopped_{};    ///< The Stop that ends the turn; nothing while it, or a background task, runs.
  std::optional<hook_event> last_stop_{};  ///< The latest Stop seen, final or not.
  std::vector<std::string>  continued_by_; ///< The background tasks whose notification turns continued it, in order.
  std::vector<std::string>  pending_;      ///< Background agents it started whose notification hasn't come yet.
  std::optional<hook_event> first_stop_{}; ///< Its first Stop, a notification before it or not: where it yielded.
};

/// Follows the turn that began with a submit at @p submitted. A turn that started agents in the background ends at
/// its Stop only once each of them has delivered its `<task-notification>` and the turn that answers it has stopped:
/// before that, the reply is only "still running" (seen live with 2.1.334). A prompt that isn't such a notification
/// ends the following.
/// @param events The spool's events.
/// @param session The session.
/// @param submitted When the turn's own UserPromptSubmit was received.
/// @param transcript The session's transcript, for the background agents the main conversation started.
/// @return Where the turn has got to.
export auto follow_turn(std::span<hook_event const> events, std::string_view session, timestamp submitted,
                        std::span<transcript_record const> transcript) -> turn_progress;

// ---- The opening context and identity (R12, R20, R21) ---------------------------------------------------------

/// What a session's first turn carried before the model answered: the identity Claude Code records on every line,
/// and whether any forbidden marker (an installed plugin's skills, say) was in front of the model.
export struct opening_context {
  bool                        ready_{};          ///< The chain's first assistant record exists, so the context is complete.
  bool                        skill_list_{};     ///< An `attachment` of type `skill_listing` came before it.
  std::map<std::string, bool> found_;            ///< Each marker: whether a record before that assistant record has it.
  std::size_t                 records_before_{}; ///< Records read before it.
  std::optional<std::string>  version_{};        ///< `version`: Claude Code's own version, from the first record carrying it.
  std::optional<std::string>  entrypoint_{};     ///< `entrypoint`: `cli` for the interactive app.

  /// Returns whether a marker was found. Until `ready_`, nothing is found: "absent so far" is not a result.
  /// @param marker The marker.
  /// @return Whether a record before the first answer contains it.
  [[nodiscard]] auto lists(std::string_view marker) const -> bool;
};

/// Reads a transcript's opening context. The chain is the first record's (`isSidechain`), so the same rule reads a
/// session's transcript and a subagent's own. Markers are matched as plain text anywhere in a record's line.
/// @param lines The transcript's lines, in order.
/// @param markers The text that must be absent.
/// @return What it holds so far.
export auto read_opening_context(std::span<std::string const> lines, std::span<std::string const> markers = {})
    -> opening_context;

// ---- The screen ------------------------------------------------------------------------------------------------

/// Whether Claude Code's input box is showing: a line that starts with `❯` right under a rule of `─`. A dialog of
/// Claude Code's own (a selection menu, say) replaces the box, and typed text would go to the dialog instead.
/// @param screen The visible screen.
/// @return Whether a prompt typed now reaches the input box.
export auto input_box_showing(std::string_view screen) -> bool;

} // namespace impulsor::host::claude
