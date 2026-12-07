/// @file
/// @brief The herdr backend: `impulsor.backend`'s terminal over herdr's socket API (architecture 3.3).
///
/// herdr serves a JSON API on a Unix socket: a client writes one request object and a newline, and reads one
/// response line, `{"id", "result": {"type", ...}}` or `{"id", "error": {"code", "message"}}`. `client` builds those
/// requests and checks the answers against the shapes in herdr's own schema (`herdr api schema --json`, committed
/// under testdata/ and checked by the contract tests). It speaks only protocol `protocol_checked`; `check` refuses a
/// server that reports another, because herdr's protocol has changed within months.
export module impulsor.backend.herdr;

import impulsor.backend;
import std;

namespace impulsor::backend::herdr {

/// The herdr API protocol version this client was checked against.
export inline constexpr std::uint32_t protocol_checked = 20;

/// The herdr release whose schema the contract tests hold (testdata/herdr-api-schema.json).
export inline constexpr std::string_view version_checked = "0.8.2";

/// Carries one request line to herdr and its response line back.
export class transport {
public:
  /// Destroys the transport.
  virtual ~transport() = default;

  /// Sends one request and returns the response.
  /// @param request One JSON object, without a newline.
  /// @return One JSON response, without its newline, or `unreachable`.
  virtual auto exchange(std::string_view request) -> result<std::string> = 0;

protected:
  /// Constructs the base.
  transport() = default;
  /// Copies the base.
  transport(transport const&) = default;
  /// Moves the base.
  transport(transport&&) = default;
  /// Copies the base.
  /// @return This transport.
  auto operator=(transport const&) -> transport& = default;
  /// Moves the base.
  /// @return This transport.
  auto operator=(transport&&) -> transport& = default;
};

/// Returns where herdr's API socket is: `$HERDR_SOCKET_PATH` (set inside herdr panes), else
/// `$HOME/.config/herdr/herdr.sock`.
/// @return The path, or nothing when neither variable is set.
export auto default_socket_path() -> std::optional<std::filesystem::path>;

/// A transport over herdr's Unix socket: one connection per request, as herdr's own integration scripts do.
export class socket_transport final : public transport {
  std::filesystem::path     _path;
  std::chrono::milliseconds _timeout;

public:
  /// Creates a transport; nothing connects until `exchange`.
  /// @param path The socket.
  /// @param timeout How long a request may take, connecting included.
  explicit socket_transport(std::filesystem::path path, std::chrono::milliseconds timeout = std::chrono::seconds{10});

  auto exchange(std::string_view request) -> result<std::string> override;
};

/// The herdr terminal backend over a transport.
export class client final : public terminal {
  transport&    _transport;
  std::uint64_t _next_id{1};

public:
  /// Creates a client over @p via, which must outlive it.
  /// @param via The transport.
  explicit client(transport& via);

  /// Pings herdr and refuses a protocol other than `protocol_checked`.
  /// @return The server's version and protocol, or `unreachable` or `unsupported_protocol`.
  auto check() -> result<server_info>;

  auto ping() -> result<server_info> override;
  auto create_workspace(std::string_view label, std::filesystem::path const& cwd) -> result<workspace> override;
  auto create_tab(std::string_view workspace_id, std::string_view label, std::filesystem::path const& cwd)
      -> result<tab> override;
  auto close_tab(std::string_view tab_id) -> result<void> override;
  auto close_workspace(std::string_view workspace_id) -> result<void> override;
  auto workspace_label(std::string_view workspace_id) -> result<std::string> override;
  auto run(std::string_view pane_id, std::string_view command) -> result<void> override;
  auto send_text(std::string_view pane_id, std::string_view text) -> result<void> override;
  auto send_keys(std::string_view pane_id, std::span<std::string const> keys) -> result<void> override;
  auto prompt(std::string_view pane_id, std::string_view text) -> result<void> override;
  auto read(std::string_view pane_id, read_source source, std::optional<std::uint32_t> lines) -> result<screen> override;
  auto agent(std::string_view pane_id) -> result<agent_state> override;
  auto process_info(std::string_view pane_id) -> result<processes> override;
};

} // namespace impulsor::backend::herdr
