/// @file
/// @brief The pseudo-terminal layer of impulsor's own backend: a program on a pty (ADR 0007, ADR 0009).
///
/// A `process` is a child that runs with a pseudo-terminal as its controlling terminal, in a session and process
/// group of its own. This layer starts it, reads what it writes, writes what a person would type, resizes the terminal,
/// signals the process group, reports the foreground process group and reaps the child with its exit status. It
/// interprets nothing: bytes in, bytes out. Emulating the screen is the `impulsor.session.vt` module's work, and the
/// local host composes the two.
///
/// The child can inherit the parent's environment or start from an explicit one. The layer applies the supplied
/// variables and sets `TERM=xterm-256color` last. Only `write_all`, called by the user of the layer, sends input.
///
/// macOS first: the implementation uses `<util.h>`. Linux needs `<pty.h>` and `-lutil` instead and follows later.
/// A `process` is not thread-safe, except that `signal` may be called while another thread blocks in `read_some`.
/// Every failure is a value, never an exception.
export module impulsor.session.pty;

import impulsor.session;
import std;

namespace impulsor::session::pty {

/// How to start a program.
export struct spawn_options {
  std::vector<std::string> argv_; ///< The program and its arguments; the first is looked up in `PATH` when it has no `/`.
  std::filesystem::path    cwd_;  ///< The working directory; the parent's when empty.
  std::vector<std::pair<std::string, std::string>>
       env_;                       ///< Variables merged over the parent's environment, last one wins; `TERM` is always forced.
  size size_;                      ///< The terminal's size when it starts.
  bool inherit_environment_{true}; ///< Merge env_ over the parent, or start from an empty environment.
  bool capture_stdout_{};          ///< Route fd 1 into a private pipe. Input and fd 2 still use the terminal.
};

/// What a read found.
export struct chunk {
  std::string data_;     ///< The bytes read; empty when the read timed out or the terminal closed.
  bool        closed_{}; ///< The program closed its side of the terminal: nothing more will come.
};

/// A child process on a pseudo-terminal. Movable, not copyable; destroying one kills its process group and reaps it.
export class process {
public:
  /// Starts a program on a new pseudo-terminal, in a new session. A program that cannot be found, or a missing working
  /// directory, is an error here and not an exit code of the child.
  /// @param options The program, its environment, directory and size.
  /// @return The process, or why it could not start.
  static auto spawn(spawn_options const& options) -> result<process>;

  /// Moves a process; the moved-from one is empty and must only be destroyed or assigned to.
  /// @param other The process to move from.
  process(process&& other) noexcept;
  /// Moves a process into this one, first killing and reaping what this one held.
  /// @param other The process to move from.
  /// @return This process.
  auto operator=(process&& other) noexcept -> process&;
  process(process const&)                    = delete;
  auto operator=(process const&) -> process& = delete;
  /// Sends the process group `SIGKILL` when the child is still running, reaps it and closes the terminal.
  ~process();

  /// The child's process ID, which is also its process group and session ID.
  /// @return The ID.
  [[nodiscard]] auto pid() const noexcept -> int;

  /// Waits up to a deadline for the program's output.
  /// @param timeout How long to wait when nothing is there; zero polls.
  /// @return What was read: bytes, a timeout (empty and open) or the close of the terminal; or an error.
  auto read_some(std::chrono::milliseconds timeout) -> result<chunk>;

  /// Reads the separate standard output stream, if requested at spawn. The caller drains it alongside the terminal.
  /// @param timeout How long to wait when nothing is there; zero polls.
  /// @return Bytes, an empty open result on timeout, EOF, or an error.
  auto read_stdout_some(std::chrono::milliseconds timeout) -> result<chunk>;

  /// Closes the separate output reader, if there is one. The child can no longer write to it.
  void close_stdout() noexcept;

  /// Writes bytes to the program's input, as if typed. It waits for room for up to a deadline, because a program that
  /// does not read lets the terminal's buffer fill.
  /// @param bytes What to write, all of it.
  /// @param timeout How long to wait for room.
  /// @return Nothing, or an error when the terminal closed or the deadline passed with bytes unwritten.
  auto write_all(std::string_view bytes, std::chrono::milliseconds timeout = std::chrono::seconds{5}) -> result<void>;

  /// Changes the terminal's size. The program's foreground group receives `SIGWINCH`.
  /// @param terminal_size The new size in character cells.
  /// @return Nothing, or an error.
  auto resize(size terminal_size) -> result<void>;

  /// Sends a signal to the child's process group. A process that already ended and was reaped is not signalled.
  /// @param signal_number The signal, such as `SIGTERM`.
  /// @return Nothing, or an error. A group that is already gone is not an error.
  auto signal(int signal_number) -> result<void>;

  /// Reads the terminal's foreground process group.
  /// @return Its ID, or an error when the terminal has none (the session has ended).
  [[nodiscard]] auto foreground_pgid() const -> result<int>;

  /// Reaps the child when it has ended, without waiting.
  /// @return How it ended; nothing while it runs. Once reaped, every call returns the same status.
  auto try_wait() -> result<std::optional<exit_status>>;

  /// Waits up to a deadline for the child to end, and reaps it.
  /// @param timeout How long to wait; zero is `try_wait`.
  /// @return How it ended; nothing when the deadline passed first.
  auto wait(std::chrono::milliseconds timeout) -> result<std::optional<exit_status>>;

private:
  struct state;
  explicit process(std::unique_ptr<state> own) noexcept;
  void release() noexcept;

  std::unique_ptr<state> _state; ///< The descriptor and the child; null in a moved-from process.
};

} // namespace impulsor::session::pty
