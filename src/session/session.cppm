/// @file
/// @brief The session interface: one terminal session at a time, as impulsor's library offers it.
///
/// A `host` opens groups of sessions, spawns a command in a session, sends input, reads the screen, reports a
/// session's advisory status and processes, and, for a backend that can, resizes, snapshots, streams events, signals
/// and reports the exit. The driver works through `host` alone. `terminal_host` adapts any `backend::terminal` (herdr,
/// or the scripted fake) behind it and forwards one call to one call, so the existing operations behave as before;
/// what herdr can't do answers `unsupported`.
///
/// The backend's value types that this interface uses are re-exported here, so a consumer of `host` imports this module
/// alone; they move into this module when the herdr backend is removed. Nothing here answers anything: a host sends
/// what it is asked to send, and the rule never to answer an approval stays with the activities. Every failure is a
/// value, never an exception.
export module impulsor.session;

import impulsor.backend;
import std;

namespace impulsor::session {

/// The backend's failure.
export using backend::error;
/// What went wrong.
export using backend::error_kind;
/// A result of an operation that fails with an `error`.
export using backend::result;
/// What a host says about itself.
export using backend::server_info;
/// An agent's advisory status.
export using backend::agent_status;
/// A session's agent, if it hosts one.
export using backend::agent_state;
/// Which part of a screen to read.
export using backend::read_source;
/// Text read from a session.
export using backend::screen;
/// One foreground process of a session.
export using backend::process;
/// A session's shell and foreground processes.
export using backend::processes;

/// A terminal's size in character cells.
export struct size {
  std::uint16_t cols_{80}; ///< Columns.
  std::uint16_t rows_{24}; ///< Rows.
};

/// A group of sessions. The first tab and session IDs are empty for an empty group.
export struct group {
  std::string group_id_;   ///< The group.
  std::string tab_id_;     ///< Its first tab.
  std::string session_id_; ///< That tab's session.
};

/// An opt-in policy for a bounded terminal recording. Output is omitted unless literal redaction is enabled.
export struct recording_policy {
  std::size_t              max_bytes_{};   ///< Positive byte budget for the encoded file, including its header and line endings.
  bool                     keep_output_{}; ///< Keep terminal output after applying the supplied exact byte literals.
  std::vector<std::string> redact_{};      ///< Up to 32 nonempty literals totaling at most 64 KiB, required to keep output.
};

/// What to start in a session.
export struct spawn_request {
  std::string                                      group_id_;         ///< The group the new session joins.
  std::string                                      label_;            ///< The session's label (its tab's title).
  std::filesystem::path                            cwd_;              ///< The working directory.
  std::string                                      command_;          ///< The shell command. Leave empty for a direct launch.
  std::vector<std::pair<std::string, std::string>> env_;              ///< Extra variables for the command; none by default.
  std::optional<size>                              size_;             ///< The terminal's size; the host's default when absent.
  std::optional<std::filesystem::path>             recording_path_{}; ///< A new asciicast file, or empty for no recording.
  std::vector<std::string>                         argv_{}; ///< Local only. An absolute executable followed by its arguments.
  std::optional<std::size_t>      stdout_limit_{};     ///< Local direct argv only. A positive bound for private stdout capture.
  std::optional<recording_policy> recording_policy_{}; ///< Local only. Requires a recording path.
  bool terminal_replies_{true};    ///< Local only when false. Allows automatic terminal responses to device queries.
  bool inherit_environment_{true}; ///< Local only when false. Merge env_ over the parent, or start from an empty environment.
};

/// A session a host started.
export struct spawned {
  std::string group_id_;   ///< The group holding it.
  std::string tab_id_;     ///< Its tab.
  std::string session_id_; ///< The session, as every other operation names it.
};

/// A spawn that failed.
export struct spawn_error {
  error                  error_;    ///< Why.
  std::optional<spawned> opened_{}; ///< What was opened before the failure: the IDs a caller still records and closes.
};

/// The result of a spawn.
export using spawn_result = std::expected<spawned, spawn_error>;

/// The cursor of a session's active screen.
export struct cursor {
  std::uint16_t x_{};       ///< Column, from 0.
  std::uint16_t y_{};       ///< Row, from 0.
  bool          visible_{}; ///< Whether it is shown.
};

/// A session's screen, as one read.
export struct snapshot {
  std::string                session_id_;         ///< The session.
  std::string                text_;               ///< The visible text, without escape sequences.
  std::uint64_t              revision_{};         ///< The session's revision when read.
  std::optional<size>        size_{};             ///< The size, when the host knows it.
  std::optional<cursor>      cursor_{};           ///< The cursor, when the host knows it.
  std::optional<std::string> title_{};            ///< The title the program set, if any.
  std::optional<bool>        alternate_screen_{}; ///< Whether the alternate screen is active, when known.
};

/// What an event reports.
export enum class event_kind : std::uint8_t {
  output,         ///< Bytes the program wrote.
  screen_changed, ///< The screen's text changed.
  idle,           ///< No output for the quiet window.
  matched,        ///< A watched pattern appeared on the screen.
  exited,         ///< The program ended.
  bell,           ///< The program rang the bell.
  title,          ///< The program set the title.
  query,          ///< The program asked the terminal something, and the terminal answered.
  resized,        ///< The size changed.
  input,          ///< Bytes were sent to the program.
};

/// One thing that happened in a session.
export struct event {
  std::uint64_t                         seq_{};      ///< Its place in the session's log, from 1.
  event_kind                            kind_{};     ///< What happened.
  std::string                           session_id_; ///< The session.
  std::chrono::system_clock::time_point at_{};       ///< When.
  std::string                           data_;       ///< Its text: the bytes, the title, the pattern or the status.
};

/// How a program ended.
export struct exit_status {
  std::optional<int> code_{};   ///< The exit code, when it exited.
  std::optional<int> signal_{}; ///< The signal that ended it, when one did.
};

/// The availability of a separate standard output capture.
export enum class stdout_state : std::uint8_t {
  running,        ///< The child or its standard output is still open.
  complete,       ///< The child exited normally (possibly nonzero) and the pipe reached EOF within the bound.
  limit_exceeded, ///< Standard output exceeded its byte limit. No prefix is returned.
  incomplete,     ///< The stream failed or could not be finished. No prefix is returned.
};

/// The separately captured bytes, available once when the stream is complete.
export struct stdout_capture {
  stdout_state state_; ///< Whether all bytes are available.
  std::string  bytes_; ///< The exact bytes for `complete`, otherwise empty.
};

/// What to send a program to stop it.
export enum class stop_signal : std::uint8_t {
  interrupt, ///< Ctrl-C, as the program would see it from a person.
  terminate, ///< A polite request to end.
  kill,      ///< Ends it at once.
};

/// Receives a session's events as they happen. It is called by the host, on a thread of the host's own.
export using event_sink = std::function<void(event const&)>;

/// A host of terminal sessions. Groups, tabs and sessions are named by the IDs the host gave them.
export class host {
public:
  /// Destroys the host.
  virtual ~host() = default;

  /// Returns what the host says about itself; reaching it at all is the check.
  /// @return Its version and protocol, or why it couldn't be reached.
  virtual auto info() -> result<server_info> = 0;

  /// Opens a group with one shell session, without focusing it.
  /// @param label The group's label.
  /// @param cwd The first session's working directory.
  /// @return The group, its tab and session.
  virtual auto open_group(std::string_view label, std::filesystem::path const& cwd) -> result<group> = 0;

  /// Opens a group without starting its first shell or any other program.
  /// @param label The group's label.
  /// @return The group, or an unsupported error on a backend that cannot create an empty group.
  virtual auto open_empty_group(std::string_view label) -> result<group>;

  /// Returns a group's label, so a later run can check a group is still the one it recorded.
  /// @param group_id The group.
  /// @return Its label, or `rejected` when it doesn't exist.
  virtual auto group_label(std::string_view group_id) -> result<std::string> = 0;

  /// Closes a group and everything in it.
  /// @param group_id The group.
  /// @return Success, or why not.
  virtual auto close_group(std::string_view group_id) -> result<void> = 0;

  /// Opens a session in a group and starts the command line in it. On a failure after the session was opened, the
  /// error carries what was opened, so the caller can still record and close it.
  /// @param request What to start.
  /// @return The session, or why not.
  virtual auto spawn(spawn_request const& request) -> spawn_result = 0;

  /// Types text into a session without pressing Enter.
  /// @param session_id The session.
  /// @param text The text.
  /// @return Success, or why not.
  virtual auto send_text(std::string_view session_id, std::string_view text) -> result<void> = 0;

  /// Presses keys in a session, such as `enter`.
  /// @param session_id The session.
  /// @param keys The keys, in order.
  /// @return Success, or why not.
  virtual auto send_keys(std::string_view session_id, std::span<std::string const> keys) -> result<void> = 0;

  /// Submits a prompt to the agent in a session.
  /// @param session_id The session.
  /// @param text The prompt.
  /// @return Success, or why not. Success means the host accepted it, not that the agent received it.
  virtual auto prompt(std::string_view session_id, std::string_view text) -> result<void> = 0;

  /// Reports a recording failure for a session, or succeeds while no failure has been detected.
  /// @param session_id The session.
  /// @return Success, the recording failure, or `unsupported` when there is no recording.
  virtual auto recording_status(std::string_view session_id) -> result<void>;

  /// Reports the status of separate standard output and transfers the exact bytes on the first complete result.
  /// @param session_id The session.
  /// @return The capture state, `unsupported` when capture was not enabled, or `rejected` if already taken.
  virtual auto take_stdout(std::string_view session_id) -> result<stdout_capture>;

  /// Changes a session's size.
  /// @param session_id The session.
  /// @param to The new size.
  /// @return Success, or `unsupported` for a host that can't.
  virtual auto resize(std::string_view session_id, size to) -> result<void> = 0;

  /// Reads a session's screen.
  /// @param session_id The session.
  /// @param source What to read.
  /// @param lines At most this many lines, or the host's default.
  /// @return The text.
  virtual auto read(std::string_view session_id, read_source source, std::optional<std::uint32_t> lines) -> result<screen> = 0;

  /// Reads a session's visible screen with whatever else the host knows about it.
  /// @param session_id The session.
  /// @return The snapshot.
  virtual auto take_snapshot(std::string_view session_id) -> result<snapshot> = 0;

  /// Returns a session's agent and its status. Advisory: the host wins for timing, and `blocked` is only ever
  /// reported by a host that can tell.
  /// @param session_id The session.
  /// @return The agent, or `unknown` with no agent.
  virtual auto status(std::string_view session_id) -> result<agent_state> = 0;

  /// Returns a session's processes.
  /// @param session_id The session.
  /// @return Its shell and foreground processes.
  virtual auto list_processes(std::string_view session_id) -> result<processes> = 0;

  /// Returns a session's events after one.
  /// @param session_id The session.
  /// @param after_seq The last event the caller has, or 0 for all.
  /// @return The later events, oldest first; none for a host that keeps none.
  virtual auto events(std::string_view session_id, std::uint64_t after_seq) -> result<std::vector<event>> = 0;

  /// Registers a sink for a session's later events.
  /// @param session_id The session.
  /// @param sink Called for each event.
  /// @return The subscription's ID, for `unsubscribe`.
  virtual auto subscribe(std::string_view session_id, event_sink sink) -> result<std::uint64_t> = 0;

  /// Removes a subscription.
  /// @param subscription The ID `subscribe` returned.
  /// @return Success, or `rejected` for an ID it doesn't know.
  virtual auto unsubscribe(std::uint64_t subscription) -> result<void> = 0;

  /// Sends a signal to a session's program.
  /// @param session_id The session.
  /// @param how What to send.
  /// @return Success, or `unsupported` for a host that can't.
  virtual auto kill(std::string_view session_id, stop_signal how) -> result<void> = 0;

  /// Returns how a session's program ended.
  /// @param session_id The session.
  /// @return Its exit, nothing while it runs, or `unsupported` for a host that can't tell.
  virtual auto exit_status_of(std::string_view session_id) -> result<std::optional<exit_status>> = 0;

  /// Closes a session and whatever runs in it.
  /// @param session_id The session.
  /// @return Success, or why not.
  virtual auto close(std::string_view session_id) -> result<void> = 0;

protected:
  /// Constructs the base.
  host() = default;
  /// Copies the base.
  host(host const&) = default;
  /// Moves the base.
  host(host&&) = default;
  /// Copies the base.
  /// @return This host.
  auto operator=(host const&) -> host& = default;
  /// Moves the base.
  /// @return This host.
  auto operator=(host&&) -> host& = default;
};

/// Adapts a `backend::terminal` (herdr, the scripted fake, or an ownership guard over either) to `host`. Each method
/// forwards to the one backend call it names, and `spawn` is `create_tab` then `run`. A backend errors pass through
/// unchanged, `not_owned` included. What a terminal backend can't do (resize, kill, the exit status, a spawn with
/// extra variables or a size) fails `unsupported` without a call; `events` is empty and `subscribe` keeps a sink that is
/// never called. The group and tab of each session it opened are remembered, for `close`.
export class terminal_host final : public host {
  backend::terminal&                                                      _inner;
  std::map<std::string, std::pair<std::string, std::string>, std::less<>> _sessions; // session -> group, tab
  std::map<std::uint64_t, event_sink>                                     _sinks;
  std::uint64_t                                                           _next_sink{1};

public:
  /// Adapts @p inner, which must outlive this object.
  /// @param inner The terminal backend.
  explicit terminal_host(backend::terminal& inner);

  auto info() -> result<server_info> override;
  auto open_group(std::string_view label, std::filesystem::path const& cwd) -> result<group> override;
  auto group_label(std::string_view group_id) -> result<std::string> override;
  auto close_group(std::string_view group_id) -> result<void> override;
  auto spawn(spawn_request const& request) -> spawn_result override;
  auto send_text(std::string_view session_id, std::string_view text) -> result<void> override;
  auto send_keys(std::string_view session_id, std::span<std::string const> keys) -> result<void> override;
  auto prompt(std::string_view session_id, std::string_view text) -> result<void> override;
  auto resize(std::string_view session_id, size to) -> result<void> override;
  auto read(std::string_view session_id, read_source source, std::optional<std::uint32_t> lines) -> result<screen> override;
  auto take_snapshot(std::string_view session_id) -> result<snapshot> override;
  auto status(std::string_view session_id) -> result<agent_state> override;
  auto list_processes(std::string_view session_id) -> result<processes> override;
  auto events(std::string_view session_id, std::uint64_t after_seq) -> result<std::vector<event>> override;
  auto subscribe(std::string_view session_id, event_sink sink) -> result<std::uint64_t> override;
  auto unsubscribe(std::uint64_t subscription) -> result<void> override;
  auto kill(std::string_view session_id, stop_signal how) -> result<void> override;
  auto exit_status_of(std::string_view session_id) -> result<std::optional<exit_status>> override;
  auto close(std::string_view session_id) -> result<void> override;
};

} // namespace impulsor::session
