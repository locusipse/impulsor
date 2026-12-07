/// @file
/// @brief Records terminal sessions as asciicast v3 and replays them through libghostty-vt (ADR 0009).
export module impulsor.session.recording;

import impulsor.session;
import std;

namespace impulsor::session::recording {

/// Writes one asciicast v3 stream. Callers serialize access and use elapsed time from a monotonic clock.
/// Output, resize, and exit use the standard event codes. Impulsor metadata uses code `p` with JSON event data containing
/// the `kind` and `data` strings. Input is omitted. Lines are limited to 4 MiB excluding the line terminator.
export class recorder {
public:
  /// Checks whether a screen size can be recorded and replayed. The limit is 1,048,576 visible cells.
  /// @param dimensions The initial or resized terminal dimensions.
  /// @return Whether the recording supports the size.
  [[nodiscard]] static auto supports_size(size dimensions) noexcept -> bool;

  /// Writes a header to a stream that the caller keeps alive until this recorder is destroyed.
  /// @param stream An open, writable stream.
  /// @param dimensions The terminal's initial size.
  /// @param policy The optional bounded recording policy. Without it, output is preserved.
  /// @return The recorder, or a policy or header write failure.
  static auto create(std::ostream& stream, size dimensions, std::optional<recording_policy> const& policy = {})
      -> result<recorder>;

  /// Creates a new private file and writes a header. An existing path is rejected without changing its contents.
  /// The file is provisional until the first valid append or finish. If opening fails after creation or the unused
  /// recorder is destroyed, rollback removes the file when the path still names it and can be unlinked.
  /// @param path The new recording's path.
  /// @param dimensions The terminal's initial size.
  /// @param policy The optional bounded recording policy. Without it, output is preserved.
  /// @return The recorder, or why the file could not be created or written.
  static auto create(std::filesystem::path const& path, size dimensions, std::optional<recording_policy> const& policy = {})
      -> result<recorder>;

  /// Moves the recorder. The source may only be assigned to or destroyed.
  /// @param other The recorder to move.
  recorder(recorder&& other) noexcept;
  /// Moves the recorder, closing any file previously owned by this one.
  /// @param other The recorder to move.
  /// @return This recorder.
  auto operator=(recorder&& other) noexcept -> recorder&;
  recorder(recorder const&)                    = delete;
  auto operator=(recorder const&) -> recorder& = delete;
  /// Releases the recorder and closes an owned file. Call finish first to report any failure.
  ~recorder();

  /// Appends an event. Output may end in part of a UTF-8 character, in which case that part waits for the next chunk.
  /// @param kind What happened.
  /// @param data The event's data. Resize takes COLSxROWS, exit takes a decimal process status.
  /// @param elapsed The duration since recording began, which cannot precede the last event.
  /// @return Success or an encoding or write failure. Appending after exit or finish is rejected.
  auto append(event_kind kind, std::string_view data, std::chrono::microseconds elapsed) -> result<void>;

  /// Writes any remaining output, flushes the stream, and closes any owned file. Safe to call more than once.
  /// @param elapsed The duration since recording began, which cannot precede the last event.
  /// @return Success, or the first write or flush failure.
  auto finish(std::chrono::microseconds elapsed) -> result<void>;

  /// Reports a write or flush failure, including after finish.
  /// @return Success while no such failure has occurred.
  [[nodiscard]] auto status() const -> result<void>;

private:
  struct impl;
  explicit recorder(std::unique_ptr<impl> state) noexcept;

  std::unique_ptr<impl> _impl;
};

/// Reconstructs a visible terminal snapshot from a recording, without waiting or sending replies.
/// Accepts lines up to 4 MiB and screens up to 1,048,576 visible cells.
/// @param stream The asciicast v3 stream.
/// @param until Apply only events at or before this duration, at microsecond precision. An empty limit replays all events.
/// @return The snapshot, with no session ID, or a read or format failure.
export auto replay(std::istream& stream, std::optional<std::chrono::microseconds> until = {}) -> result<snapshot>;

/// Reconstructs a visible terminal snapshot from a file, without waiting or sending replies.
/// @param path The asciicast v3 file.
/// @param until Apply only events at or before this duration, at microsecond precision. An empty limit replays all events.
/// @return The snapshot, with no session ID, or a file or format failure.
export auto replay(std::filesystem::path const& path, std::optional<std::chrono::microseconds> until = {}) -> result<snapshot>;

} // namespace impulsor::session::recording
