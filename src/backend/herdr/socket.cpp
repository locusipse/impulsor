/**
 * @file
 * @brief Implements the Unix-socket transport to herdr: one connection, one request line, one response line.
 * @see prompter.backend.herdr
 */
module;

#include <cerrno>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

module prompter.backend.herdr;

import prompter.backend;
import std;

/// @cond internal
namespace prompter::backend::herdr {
namespace {

// A write to a closed socket must fail with EPIPE rather than kill the process with SIGPIPE: Linux takes a send flag,
// macOS a socket option.
#if defined(MSG_NOSIGNAL)
constexpr auto send_flags = MSG_NOSIGNAL;
#else
constexpr auto send_flags = 0;
#endif

// The largest response read: a `recent` screen read is the biggest answer herdr gives.
constexpr auto max_response_bytes = std::size_t{16} << 20U;

auto unreachable(std::string message) -> error {
  return error{.kind_ = error_kind::unreachable, .code_ = {}, .message_ = std::move(message)};
}

auto describe(int number) -> std::string {
  return std::string(std::strerror(number)); // NOLINT(concurrency-mt-unsafe): messages only, read immediately.
}

// Owns one socket descriptor.
class descriptor {
  int _fd;

public:
  explicit descriptor(int fd) : _fd(fd) {
  }
  ~descriptor() {
    if (_fd >= 0) {
      ::close(_fd);
    }
  }
  descriptor(descriptor const&)                    = delete;
  auto operator=(descriptor const&) -> descriptor& = delete;
  descriptor(descriptor&&)                         = delete;
  auto operator=(descriptor&&) -> descriptor&      = delete;

  [[nodiscard]] auto get() const noexcept -> int {
    return _fd;
  }
};

// Waits until @p fd is ready for @p events or @p deadline passes.
auto wait_for(int fd, short events, std::chrono::steady_clock::time_point deadline) -> bool {
  while (true) {
    auto const left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
    if (left.count() <= 0) {
      return false;
    }
    auto       watched = pollfd{.fd = fd, .events = events, .revents = 0};
    auto const ready   = ::poll(&watched, 1, static_cast<int>(std::min<std::int64_t>(left.count(), 60'000)));
    if (ready > 0) {
      return true;
    }
    if (ready < 0 && errno != EINTR) {
      return false;
    }
  }
}

} // namespace

socket_transport::socket_transport(std::filesystem::path path, std::chrono::milliseconds timeout)
    : _path(std::move(path)), _timeout(timeout) {
}

auto socket_transport::exchange(std::string_view request) -> result<std::string> {
  auto const deadline = std::chrono::steady_clock::now() + _timeout;
  auto       address  = sockaddr_un{};
  address.sun_family  = AF_UNIX;
  auto const native   = _path.string();
  if (native.size() >= sizeof(address.sun_path)) {
    return std::unexpected(unreachable(std::format("herdr's socket path is too long for a Unix socket: {}", native)));
  }
  std::ranges::copy(native, static_cast<char*>(address.sun_path));

  auto const socket = descriptor(::socket(AF_UNIX, SOCK_STREAM, 0));
  if (socket.get() < 0) {
    return std::unexpected(unreachable(std::format("cannot create a socket: {}", describe(errno))));
  }
#if defined(SO_NOSIGPIPE)
  auto const on = 1;
  ::setsockopt(socket.get(), SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the sockets API takes the generic address type.
  if (::connect(socket.get(), reinterpret_cast<sockaddr const*>(&address), sizeof(address)) != 0) {
    return std::unexpected(unreachable(std::format("cannot reach herdr at {}: {}", native, describe(errno))));
  }

  auto line = std::string(request);
  line += '\n';
  for (auto sent = std::size_t{}; sent < line.size();) {
    if (!wait_for(socket.get(), POLLOUT, deadline)) {
      return std::unexpected(unreachable(std::format("herdr at {} didn't take the request in time", native)));
    }
    auto const wrote = ::send(socket.get(), line.data() + sent, line.size() - sent, send_flags);
    if (wrote < 0) {
      if (errno == EINTR) {
        continue;
      }
      return std::unexpected(unreachable(std::format("cannot write to herdr at {}: {}", native, describe(errno))));
    }
    sent += static_cast<std::size_t>(wrote);
  }

  auto response = std::string{};
  auto buffer   = std::array<char, 65536>{};
  while (true) {
    if (auto const newline = response.find('\n'); newline != std::string::npos) {
      response.resize(newline);
      return response;
    }
    if (response.size() > max_response_bytes) {
      return std::unexpected(unreachable(std::format("herdr's answer passed {} bytes without ending", max_response_bytes)));
    }
    if (!wait_for(socket.get(), POLLIN, deadline)) {
      return std::unexpected(unreachable(std::format("herdr at {} didn't answer in time", native)));
    }
    auto const got = ::recv(socket.get(), buffer.data(), buffer.size(), 0);
    if (got < 0) {
      if (errno == EINTR) {
        continue;
      }
      return std::unexpected(unreachable(std::format("cannot read from herdr at {}: {}", native, describe(errno))));
    }
    if (got == 0) {
      // Closed: what arrived is the whole answer, if anything did.
      if (response.empty()) {
        return std::unexpected(unreachable(std::format("herdr at {} closed the connection without answering", native)));
      }
      return response;
    }
    response.append(buffer.data(), static_cast<std::size_t>(got));
  }
}

} // namespace prompter::backend::herdr
/// @endcond
