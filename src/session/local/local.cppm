/// @file
/// @brief The local host: impulsor's own terminal backend, a pseudo-terminal plus libghostty-vt behind `session::host`
/// (ADR 0007, ADR 0009).
///
/// Every session is a program on its own pseudo-terminal (`impulsor.session.pty`) whose output is emulated by its own
/// libghostty-vt terminal (`impulsor.session.vt`), so a read is the screen a person would see. One I/O thread drains
/// every session, feeds the emulation, writes back the terminal's own replies to the program's questions, keeps each
/// session's event log and calls the subscribed sinks; callers never wait on it, and no sink is called under a lock.
///
/// What a session runs. `open_group` starts the group's first session as a plain interactive shell (`shell_`), kept as
/// it is. `spawn` opens a new session in an existing group and runs the exact command line with `shell_ -c`, so the
/// session is the command: it ends when the command does, its exit is `exit_status_of`'s, and its screen stays readable
/// until `close`. A command line the shell can run as one simple command replaces the shell, so the process list shows
/// the command itself.
///
/// A session can inherit the parent's environment or start from an explicit one. The host applies the request's entries
/// last, then sets `TERM=xterm-256color` for the terminal emulator.
///
/// Status is derived and advisory. A session whose foreground processes include one of `agent_names_` (matched by the
/// process name or the file name of its argv[0], as the launch check does) has that agent, `working` while the session
/// printed something within the quiet window and `idle` after it; any other session has no agent and `unknown`.
/// `blocked` is never reported: only the driver's checks on the screen detect an approval prompt (ADR 0002). The host
/// sends nothing by itself except the terminal's replies, which are escape sequences and never answer an approval
/// (ADR 0002). The caller can suppress them at spawn. The host logs each caller write as an `input` event before it happens, so
/// the event precedes whatever the bytes cause.
///
/// Groups and sessions live in memory only and end with the host: nothing a different object spawned is ever adopted,
/// and anything unknown to this object is `not_owned`. Every failure is a value, never an exception.
export module impulsor.session.local;

import impulsor.session;
import std;

namespace impulsor::session::local {

/// How a local host behaves.
export struct options {
  /// How long a session must print nothing before it is `idle`, and the window within which an agent is `working`.
  std::chrono::milliseconds quiet_{750};
  /// The shell that runs a session's command (`-c`) and the first session of a group.
  std::filesystem::path shell_{"/bin/sh"};
  /// The foreground process names that make a session's agent: the process name or argv[0]'s file name.
  std::vector<std::string> agent_names_{"codex", "claude"};
};

/// The local host. Not copyable or movable: it owns a thread and the sessions. Destroying it stops the thread and kills
/// and reaps every session.
export class local_host final : public host {
public:
  /// Starts the host and its I/O thread. It starts no session.
  /// @param settings How it behaves.
  explicit local_host(options settings = {});
  local_host(local_host const&)                    = delete;
  auto operator=(local_host const&) -> local_host& = delete;
  local_host(local_host&&)                         = delete;
  auto operator=(local_host&&) -> local_host&      = delete;
  /// Stops the I/O thread, then kills and reaps every session.
  ~local_host() override;

  /// Watches a session's visible screen for a text. The `matched` event, with the text as its data, is emitted when the
  /// text appears on the screen and again each time it reappears after it went away; one that is already there emits
  /// at once. It is a plain substring, not a pattern language.
  /// @param session_id The session.
  /// @param pattern The text to look for; must not be empty.
  /// @return Success, `not_owned` for a session this host did not start, or `rejected` for an empty text.
  auto watch(std::string_view session_id, std::string_view pattern) -> result<void>;

  /// Returns what the host says about itself.
  /// @return The linked libghostty-vt as the version (`libghostty-vt 1.0.2`) and protocol 0; it never fails.
  auto info() -> result<server_info> override;
  /// Opens a group with a plain interactive shell as its session, at 80 columns and 24 rows.
  /// @param label The group's label.
  /// @param cwd The shell's working directory.
  /// @return The group with IDs of the form `g-1`, `t-1`, `s-1`, or why the shell could not start.
  auto open_group(std::string_view label, std::filesystem::path const& cwd) -> result<group> override;
  /// Opens a group without a first shell. Its first tab and session IDs are empty.
  /// @param label The group's label.
  /// @return The new group.
  auto open_empty_group(std::string_view label) -> result<group> override;
  /// Returns a group's label.
  /// @param group_id The group.
  /// @return Its label, or `not_owned` for a group this host did not open (or already closed).
  auto group_label(std::string_view group_id) -> result<std::string> override;
  /// Closes a group: kills and reaps its sessions, finishes their recordings, and forgets them.
  /// @param group_id The group.
  /// @return Success, the first recording failure, or `not_owned`.
  auto close_group(std::string_view group_id) -> result<void> override;
  /// Opens a session in a group and runs its shell command or executes an absolute executable with exact arguments.
  /// A recording path opts in to a new private asciicast file, created before the command starts. If startup fails,
  /// the provisional file is removed when the path still names it and can be unlinked.
  /// @param request What to start; the size defaults to 80 by 24.
  /// @return The session, or `not_owned` for an unknown group (nothing was opened), or `rejected` when the program
  ///         could not start (the shell is missing, the directory is not one, or the command is empty).
  auto spawn(spawn_request const& request) -> spawn_result override;
  /// Types text into a session without pressing Enter, as one `input` event.
  /// @param session_id The session.
  /// @param text The bytes, sent as they are.
  /// @return Success, `not_owned`, or `rejected` when the session has ended or its terminal did not take the bytes.
  auto send_text(std::string_view session_id, std::string_view text) -> result<void> override;
  /// Presses keys, encoded the way the terminal's current modes ask for them (cursor keys, the kitty keyboard protocol).
  /// @param session_id The session.
  /// @param keys The keys, such as `enter` or `ctrl+c`; every key is encoded before any is sent.
  /// @return Success, `not_owned`, or `rejected` for an unknown key name or an ended session.
  auto send_keys(std::string_view session_id, std::span<std::string const> keys) -> result<void> override;
  /// Submits a prompt: the text, as a bracketed paste when the program asked for that mode, then Enter.
  /// @param session_id The session.
  /// @param text The prompt.
  /// @return Success means the bytes were written, not that the agent took them.
  auto prompt(std::string_view session_id, std::string_view text) -> result<void> override;
  /// Reports whether recording has encountered a write failure. A running session may still have buffered writes.
  /// @param session_id The session.
  /// @return Success, a recording failure, `unsupported` for an unrecorded session or `not_owned`.
  auto recording_status(std::string_view session_id) -> result<void> override;
  /// Reports the state of separate stdout and transfers complete bytes once. Failure states contain no bytes.
  /// @param session_id The session.
  /// @return The capture, `not_owned`, `unsupported` when disabled, or `rejected` after a successful take.
  auto take_stdout(std::string_view session_id) -> result<stdout_capture> override;
  /// Changes the size of the terminal and of the emulation, and emits `resized` with `COLSxROWS`.
  /// @param session_id The session.
  /// @param to The new size; both dimensions must be at least 1.
  /// @return Success, `not_owned`, or `rejected`.
  auto resize(std::string_view session_id, size to) -> result<void> override;
  /// Reads the emulated screen.
  /// @param session_id The session.
  /// @param source The part of the screen.
  /// @param lines At most the last this many lines; `truncated_` says when more were there.
  /// @return The text and the session's revision.
  auto read(std::string_view session_id, read_source source, std::optional<std::uint32_t> lines) -> result<screen> override;
  /// Reads the visible screen with its size, cursor, title and screen mode.
  /// @param session_id The session.
  /// @return The snapshot; it still reads after the program ended.
  auto take_snapshot(std::string_view session_id) -> result<snapshot> override;
  /// Derives the session's agent and status from its foreground processes and its quiet output (see the module).
  /// @param session_id The session.
  /// @return The agent and `idle` or `working`, or no agent and `unknown`; never `blocked`.
  auto status(std::string_view session_id) -> result<agent_state> override;
  /// Lists the session's shell and the processes of the terminal's foreground group.
  /// @param session_id The session.
  /// @return The shell's pid and the foreground processes with their arguments and directories; none once the session
  ///         ended.
  auto list_processes(std::string_view session_id) -> result<processes> override;
  /// Returns a session's events after one. The log keeps the latest 20000.
  /// @param session_id The session.
  /// @param after_seq The last event the caller has, or 0 for all.
  /// @return The later events, oldest first.
  auto events(std::string_view session_id, std::uint64_t after_seq) -> result<std::vector<event>> override;
  /// Registers a sink for a session's later events. The sink is called on the I/O thread, in order, with no lock held, so
  /// it may call this host; it may be called once more after `unsubscribe` returns for an event already queued.
  /// @param session_id The session.
  /// @param sink Called for each event.
  /// @return The subscription's ID, or `not_owned`.
  auto subscribe(std::string_view session_id, event_sink sink) -> result<std::uint64_t> override;
  /// Removes a subscription.
  /// @param subscription The ID `subscribe` returned.
  /// @return Success, or `rejected` for an ID it doesn't know.
  auto unsubscribe(std::uint64_t subscription) -> result<void> override;
  /// Stops a session's program: `interrupt` types Ctrl-C into the terminal, `terminate` and `kill` signal the terminal's
  /// foreground process group and the session's own group with `SIGTERM` and `SIGKILL`.
  /// @param session_id The session.
  /// @param how What to send.
  /// @return Success, `not_owned`, or `rejected` for an ended session.
  auto kill(std::string_view session_id, stop_signal how) -> result<void> override;
  /// Returns how the session's program ended.
  /// @param session_id The session.
  /// @return Its exit, or nothing while it runs.
  auto exit_status_of(std::string_view session_id) -> result<std::optional<exit_status>> override;
  /// Closes a session: kills and reaps its program, finishes its recording, and forgets its log and subscriptions.
  /// @param session_id The session.
  /// @return Success, a recording failure, or `not_owned`.
  auto close(std::string_view session_id) -> result<void> override;

private:
  struct impl;
  std::unique_ptr<impl> _impl;
};

} // namespace impulsor::session::local
