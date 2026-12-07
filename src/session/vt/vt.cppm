/// @file
/// @brief The terminal emulation of impulsor's own backend: a wrapper over libghostty-vt (ADR 0007, ADR 0009).
///
/// libghostty-vt is a C library that emulates a terminal and nothing else: it starts no process and draws nothing. A
/// `terminal` is fed the bytes a program wrote and reports what a person would see: the screen's text and the cursor.
/// The C header is included only in the implementation unit, so no consumer sees it. libghostty-vt is built with Zig
/// from the archives under `vendor/` (cmake/dependencies.cmake) and linked statically.
///
/// A `terminal` is not thread-safe: one thread at a time may call it. Every failure is a value, never an exception.
export module impulsor.session.vt;

import impulsor.session;
import std;

namespace impulsor::session::vt {

/// Returns the version of the libghostty-vt this build linked.
/// @return Its version string, such as `1.0.2`.
export auto library_version() -> std::string;

/// An emulated terminal: bytes in, a screen and a cursor out. Movable, not copyable.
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
  /// @param source Which part to read; only `visible` is implemented so far, and any other value reads it too.
  /// @return The text.
  [[nodiscard]] auto text(read_source source = read_source::visible) const -> std::string;

  /// Reads the cursor of the active screen.
  /// @return Its column, row and visibility.
  [[nodiscard]] auto cursor() const -> session::cursor;

private:
  struct impl;
  explicit terminal(std::unique_ptr<impl> state) noexcept;

  std::unique_ptr<impl> _impl;
};

} // namespace impulsor::session::vt
