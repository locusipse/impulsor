/// @file
/// @brief What the activities share: the watcher, the result parts they have in common, and JSON helpers.
///
/// An internal partition: the activities' implementation units import it; consumers never see it.
module;

#include <glaze/json.hpp>

module impulsor.activities:support;

import centurion.engine.activity;
import impulsor.backend;
import impulsor.host.claude;
import impulsor.host.codex;
import std;

/// @cond internal
namespace impulsor::activities {

/// A Claude Code turn's ID, from the UserPromptSubmit that opened it: Claude's prompt ID when the hook carries one,
/// else the session and the submit's time.
inline auto claude_turn_id(host::claude::hook_event const& submit) -> std::string {
  if (submit.prompt_id_) {
    return *submit.prompt_id_;
  }
  return std::format("{}@{}", submit.session_id_,
                     std::chrono::duration_cast<std::chrono::milliseconds>(submit.received_at_.time_since_epoch()).count());
}

/// A Claude chat's files, as its launch recorded them.
struct claude_files {
  std::string                spool_;        ///< The hook spool.
  std::optional<std::string> transcript_{}; ///< The transcript.
};

/// Maps a struct's members to JSON keys without their trailing underscore (`pane_id_` is `pane_id`).
template <class T> struct underscore_keys {
  static constexpr auto rename_key(std::string_view key) -> std::string_view {
    return key.ends_with('_') ? key.substr(0, key.size() - 1) : key;
  }
};

/// Why a chat counts as blocked (R3): which signal, and the evidence class it gives.
struct blocked_info {
  std::string                pane_id_;  ///< The chat's pane.
  std::string                evidence_; ///< `host` for a host record; `screen` for herdr's status or overlay text.
  std::string                signal_;   ///< `question`, `status` or `overlay`.
  std::optional<std::string> matched_;  ///< The overlay text matched, or the question record's line.
  std::optional<std::string> screen_;   ///< The visible screen when it was seen.
};

/// The negative checks a wait made (R3, architecture 3.2): how often it looked, and what it last saw.
struct watch_record {
  std::vector<std::string>   statuses_;           ///< The statuses seen, each change once.
  std::uint64_t              status_checks_{};    ///< Status reads.
  std::uint64_t              screen_checks_{};    ///< Visible-screen reads.
  std::optional<std::string> last_screen_sha256_; ///< The last screen's digest.
};

/// What a send records before it types anything: enough to settle it from the host log after a crash.
struct intent_content {
  std::string                 pane_id_;        ///< The chat's pane.
  std::string                 thread_id_;      ///< The chat's thread.
  std::string                 text_sha256_;    ///< The text's digest; the text itself is in the activity's input.
  std::int64_t                intent_at_ms_{}; ///< When the intent was recorded; a turn that opened after it is the send's.
  std::optional<std::int64_t> deadline_ms_;    ///< The window's close.
};

/// Writes a send's intent record.
auto intent_json(std::string_view pane_id, std::string_view thread_id, std::string_view text,
                 std::chrono::system_clock::time_point at, std::optional<std::int64_t> deadline_ms) -> std::string;

/// A clock reading in epoch milliseconds, the unit every result and input uses for time.
auto epoch_ms(std::chrono::system_clock::time_point at) -> std::int64_t;

/// The time an epoch-milliseconds input names.
auto from_epoch_ms(std::int64_t value) -> std::chrono::system_clock::time_point;

/// A host timestamp in epoch milliseconds.
auto epoch_ms(host::codex::timestamp at) -> std::int64_t;

/// Lowercase hexadecimal SHA-256.
auto sha256(std::string_view text) -> std::string;

/// A successful activity result.
auto succeed(std::string result_json) -> centurion::engine::activity::execution_result;

/// A failed activity result that is never retried, for input no retry could fix.
auto invalid_input(std::string message) -> centurion::engine::activity::execution_result;

/// Describes a backend error in one line.
auto describe(backend::error const& failure) -> std::string;

/// Parses @p text into @p T, refusing unknown members.
template <class T> auto read_input(std::string_view text) -> std::expected<T, std::string> {
  auto value = T{};
  if (auto const failed = glz::read<glz::opts{.error_on_unknown_keys = true}>(value, text)) {
    return std::unexpected(glz::format_error(failed, text));
  }
  return value;
}

/// Writes @p value as minified JSON, leaving out empty optionals.
template <class T> auto write_result(T const& value) -> std::string {
  return glz::write_json(value).value_or(std::string{R"({"outcome":"driver_error","reason":"result not writable"})"});
}

/// Watches one chat, and optionally more panes, for an approval or a question (R7, R16), recording each check.
class watcher {
  backend::terminal*         _terminal;
  std::string                _pane;
  std::vector<std::string>   _also;
  watch_record               _record;
  std::optional<std::string> _screen;

public:
  /// What one check found.
  struct finding {
    std::optional<backend::agent_state> state_;   ///< The chat's agent and status.
    std::optional<blocked_info>         blocked_; ///< An approval or question, on any watched pane.
    std::optional<backend::error>       error_;   ///< The backend failed.
  };

  /// Watches @p pane, and @p also.
  watcher(backend::terminal& terminal, std::string pane, std::vector<std::string> also = {});

  /// Reads each watched pane's status and visible screen.
  auto check() -> finding;

  /// The checks so far.
  [[nodiscard]] auto record() const -> watch_record const& {
    return _record;
  }

  /// The chat's last visible screen, for a capture at a stop.
  [[nodiscard]] auto last_screen() const -> std::optional<std::string> const& {
    return _screen;
  }

  /// The chat's last status, or `unknown`.
  [[nodiscard]] auto last_status() const -> std::string;
};

/// Follows one thread's rollout, which may not exist yet (Codex writes it at the first turn).
class rollout_follower {
  host::codex::session_index*              _sessions;
  std::string                              _thread;
  std::optional<host::codex::rollout_tail> _tail;

public:
  /// Follows @p thread in @p sessions.
  rollout_follower(host::codex::session_index& sessions, std::string thread);

  /// Finds the rollout once it exists, and reads what it gained.
  auto poll() -> void;

  /// The records read so far; none until the rollout exists.
  [[nodiscard]] auto records() const -> std::span<host::codex::record const>;

  /// Whether the rollout was found.
  [[nodiscard]] auto found() const -> bool {
    return _tail.has_value();
  }
};

} // namespace impulsor::activities

template <>
struct glz::meta<impulsor::activities::blocked_info> : impulsor::activities::underscore_keys<impulsor::activities::blocked_info> {
};
template <>
struct glz::meta<impulsor::activities::intent_content>
    : impulsor::activities::underscore_keys<impulsor::activities::intent_content> {};
template <>
struct glz::meta<impulsor::activities::claude_files> : impulsor::activities::underscore_keys<impulsor::activities::claude_files> {
};
template <>
struct glz::meta<impulsor::activities::watch_record> : impulsor::activities::underscore_keys<impulsor::activities::watch_record> {
};
/// @endcond
