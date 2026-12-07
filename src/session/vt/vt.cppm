/// @file
/// @brief The terminal emulation of impulsor's own backend: a wrapper over libghostty-vt (ADR 0007, ADR 0009).
///
/// libghostty-vt is a C library that emulates a terminal and nothing else: it starts no process and draws nothing. A
/// `terminal` is fed the bytes a program wrote and reports what a person would see: the screen's text and the cursor.
/// It also reports what the terminal itself does: its title, whether the program switched to the alternate screen, the
/// bell, bracketed paste, and the answers it gives to the questions a program asks it (device attributes, cursor
/// position, mode queries). Those answers are escape sequences the host writes back to the program; they are replies of
/// the terminal and never a person's input, so they are not approvals (ADR 0002). The program-status protocol
/// (OSC 7501) is not answered: no callback is set for it, so a program that asks sees it as unsupported (ADR 0009).
/// Keys are encoded the way the terminal's own state asks for them (cursor-key mode, the kitty keyboard protocol), so a
/// full-screen program receives what it requested.
/// The C header is included only in the implementation unit, so no consumer sees it. libghostty-vt is built with Zig
/// from the archives under `vendor/` (cmake/dependencies.cmake) and linked statically.
///
/// The library's callbacks run inside `write` and only queue what they were told; they never write back into the
/// terminal. The host collects the queues with `take_replies` and `take_signals` after each `write`.
///
/// A `terminal` is not thread-safe: one thread at a time may call it. Every failure is a value, never an exception.
export module impulsor.session.vt;

import impulsor.session;
import std;

namespace impulsor::session::vt {

/// Returns the version of the libghostty-vt this build linked.
/// @return Its version string, such as `1.0.2`.
export auto library_version() -> std::string;

/// Something the terminal did while it processed bytes. Only `bell`, `title` and `query` occur.
export struct signal {
  event_kind  kind_{}; ///< `bell` (no data), `title` (the new title) or `query` (the bytes the terminal answered with).
  std::string data_;   ///< What `kind_` says.
};

/// An emulated terminal: bytes in, a screen, a cursor and the terminal's own signals out. Movable, not copyable.
export class terminal {
public:
  /// Creates a terminal.
  /// @param terminal_size Its size in character cells; both dimensions must be at least 1.
  /// @return The terminal, or why libghostty-vt refused to make one.
  static auto create(size terminal_size) -> result<terminal>;

  /// Moves a terminal; the moved-from one is empty and must only be destroyed or assigned to.
  /// @param other The terminal to move from.
  terminal(terminal&& other) noexcept;
  /// Moves a terminal into this one, freeing what this one held.
  /// @param other The terminal to move from.
  /// @return This terminal.
  auto operator=(terminal&& other) noexcept -> terminal&;
  terminal(terminal const&)                    = delete;
  auto operator=(terminal const&) -> terminal& = delete;
  /// Frees the terminal.
  ~terminal();

  /// Feeds the terminal bytes a program wrote. Escape sequences take effect; partial sequences wait for the rest.
  /// @param bytes The bytes, in the order the program wrote them.
  void write(std::string_view bytes);

  /// Changes the terminal's size; the screen reflows.
  /// @param terminal_size The new size in character cells; both dimensions must be at least 1.
  /// @return Nothing, or why libghostty-vt refused.
  auto resize(size terminal_size) -> result<void>;

  /// Reads the active screen as text without escape sequences: one line per row, trailing spaces and trailing blank
  /// lines removed, rows joined with `\n`.
  /// @param source `visible` reads the rows a person sees; `recent` reads the scrollback too, one line per screen row;
  ///        `recent_unwrapped` reads the same with wrapped lines joined into the line the program wrote.
  /// @param lines At most this many lines, the last ones, or all of them.
  /// @return The text.
  [[nodiscard]] auto text(read_source source = read_source::visible, std::optional<std::uint32_t> lines = {}) const
      -> std::string;

  /// Reads the cursor of the active screen.
  /// @return Its column, row and visibility.
  [[nodiscard]] auto cursor() const -> session::cursor;

  /// Reads the title the program set with OSC 0 or OSC 2.
  /// @return The title, or an empty string when none was set.
  [[nodiscard]] auto title() const -> std::string;

  /// Reports which screen is active.
  /// @return True while the program is on the alternate screen, which full-screen programs use.
  [[nodiscard]] auto alternate_screen() const -> bool;

  /// Counts the changes made to the terminal.
  /// @return A number that grows with every `write` of at least one byte and every `resize`, and never otherwise; two
  ///         equal readings mean nothing was written between them.
  [[nodiscard]] auto revision() const -> std::uint64_t;

  /// Reports whether the program asked for bracketed paste (DEC mode 2004).
  /// @return True while it is on.
  [[nodiscard]] auto bracketed_paste() const -> bool;

  /// Encodes one key press the way the terminal's current modes ask for it.
  /// @param key A key name, case-insensitive, with optional `ctrl+`, `alt+` and `shift+` prefixes: a single character
  ///        (`a`, `A`, `/`; an upper-case letter means shift unless ctrl or alt is given), or `enter`, `tab`, `esc`
  ///        (or `escape`), `backspace`, `space`, `delete`, `insert`, `home`, `end`, `pageup`, `pagedown`, `up`, `down`,
  ///        `left`, `right`, `f1` to `f12`. Alt sends an escape prefix.
  /// @return The bytes to write to the program, or `rejected` when the name is unknown.
  [[nodiscard]] auto encode_key(std::string_view key) const -> result<std::string>;

  /// Takes the bytes the terminal answered the program's questions with since the last call. Empty while replies are
  /// disabled.
  /// @return The bytes, in order, to write to the program.
  [[nodiscard]] auto take_replies() -> std::string;

  /// Takes what the terminal did since the last call: bells, title changes and the replies it queued.
  /// @return The signals, in order.
  [[nodiscard]] auto take_signals() -> std::vector<signal>;

  /// Turns the answers to the program's questions on or off. Replay turns them off, because the recorded program
  /// already got its answers. They are on after `create`.
  /// @param enabled Whether the terminal answers.
  void set_replies_enabled(bool enabled);

private:
  struct impl;
  explicit terminal(std::unique_ptr<impl> state) noexcept;

  std::unique_ptr<impl> _impl;
};

} // namespace impulsor::session::vt
