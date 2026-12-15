/// @file
/// @brief Implements the pseudo-terminal layer with forkpty on macOS (ADR 0009). Linux needs `<pty.h>` and `-lutil`.
module;

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include <util.h> // forkpty on macOS; <pty.h> on Linux

#if defined(__APPLE__)
#include <crt_externs.h>
#endif

module impulsor.session.pty;

import impulsor.session;
import std;

/// @cond internal
namespace impulsor::session::pty {
namespace {

using clock = std::chrono::steady_clock;

auto failure(std::string_view what, int saved_errno) -> error {
  return error{.kind_    = error_kind::rejected,
               .code_    = std::to_string(saved_errno),
               .message_ = std::format("{}: {}", what, std::strerror(saved_errno))};
}

auto invalid(std::string_view what) -> error {
  return error{.kind_ = error_kind::rejected, .code_ = {}, .message_ = std::string{what}};
}

auto millis_until(clock::time_point deadline) -> int {
  auto const left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - clock::now());
  if (left.count() <= 0) {
    return 0;
  }
  return static_cast<int>(std::min<std::chrono::milliseconds::rep>(left.count(), std::numeric_limits<int>::max()));
}

auto window(size terminal_size) -> winsize {
  auto out   = winsize{};
  out.ws_col = terminal_size.cols_;
  out.ws_row = terminal_size.rows_;
  return out;
}

auto valid(size terminal_size) -> bool {
  return terminal_size.cols_ > 0 && terminal_size.rows_ > 0;
}

// The parent's environment block. macOS keeps it behind a function; elsewhere `environ` is declared by <unistd.h>.
auto parent_environment() -> char** {
#if defined(__APPLE__)
  return *_NSGetEnviron();
#else
  return environ;
#endif
}

// The parent's environment with the options' variables over it and TERM set last, in a stable order.
auto merged_environment(std::vector<std::pair<std::string, std::string>> const& extra, bool inherit) -> std::vector<std::string> {
  auto values = std::map<std::string, std::string>{};
  if (inherit) {
    for (auto** entry = parent_environment(); entry != nullptr && *entry != nullptr; ++entry) {
      auto const text   = std::string_view{*entry};
      auto const equals = text.find('=');
      if (equals != std::string_view::npos && equals > 0) {
        values[std::string{text.substr(0, equals)}] = std::string{text.substr(equals + 1)};
      }
    }
  }
  for (auto const& [name, value] : extra) {
    values[name] = value;
  }
  // The screen is emulated as an xterm-256color, so the program is told so whatever the caller or the parent say.
  values["TERM"] = "xterm-256color";
  auto out       = std::vector<std::string>{};
  out.reserve(values.size());
  for (auto const& [name, value] : values) {
    out.push_back(name + "=" + value);
  }
  return out;
}

auto executable(std::filesystem::path const& path) -> bool {
  auto code = std::error_code{};
  return std::filesystem::is_regular_file(path, code) && ::access(path.c_str(), X_OK) == 0;
}

// A name with a slash is used as written; any other is looked up in PATH of the environment the child will get.
auto find_program(std::string const& name, std::vector<std::string> const& environment) -> std::optional<std::string> {
  if (name.empty()) {
    return std::nullopt;
  }
  if (name.contains('/')) {
    return executable(name) ? std::optional{name} : std::nullopt;
  }
  auto search = std::string{"/usr/bin:/bin"};
  for (auto const& entry : environment) {
    if (entry.starts_with("PATH=")) {
      search = entry.substr(5);
    }
  }
  for (auto const part : std::views::split(std::string_view{search}, ':')) {
    auto const directory = std::string_view{part.begin(), part.end()};
    auto const candidate = std::filesystem::path{directory.empty() ? "." : directory} / name;
    if (executable(candidate)) {
      return candidate.string();
    }
  }
  return std::nullopt;
}

auto decode(int wait_status) -> exit_status {
  if (WIFEXITED(wait_status)) {
    return exit_status{.code_ = WEXITSTATUS(wait_status), .signal_ = std::nullopt};
  }
  if (WIFSIGNALED(wait_status)) {
    return exit_status{.code_ = std::nullopt, .signal_ = WTERMSIG(wait_status)};
  }
  return exit_status{};
}

// forkpty gives every child a copy of the descriptors open at that moment; the master is marked close-on-exec right
// after it, and this lock keeps two spawns from leaking each other's masters into a child in between.
auto spawn_lock() -> std::mutex& {
  static auto lock = std::mutex{};
  return lock;
}

struct capture_pipe {
  int reader_{-1};
  int writer_{-1};

  ~capture_pipe() {
    if (reader_ >= 0) {
      ::close(reader_);
    }
    if (writer_ >= 0) {
      ::close(writer_);
    }
  }

  auto open() -> result<void> {
    auto descriptors = std::array<int, 2>{};
    if (::pipe(descriptors.data()) != 0) {
      return std::unexpected(failure("cannot open the standard output pipe", errno));
    }
    reader_ = descriptors[0];
    writer_ = descriptors[1];
    for (auto* fd : {&reader_, &writer_}) {
      // forkpty installs the slave at descriptors 0-2 in the child.
      if (*fd <= STDERR_FILENO) {
        auto const above_stdio = ::fcntl(*fd, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
        if (above_stdio < 0) {
          return std::unexpected(failure("cannot move the standard output pipe", errno));
        }
        ::close(*fd);
        *fd = above_stdio;
      } else if (::fcntl(*fd, F_SETFD, FD_CLOEXEC) != 0) {
        return std::unexpected(failure("cannot protect the standard output pipe", errno));
      }
    }
    auto const flags = ::fcntl(reader_, F_GETFL);
    if (flags < 0 || ::fcntl(reader_, F_SETFL, flags | O_NONBLOCK) != 0) {
      return std::unexpected(failure("cannot configure the standard output reader", errno));
    }
    return {};
  }
};

auto signal_process(pid_t child, int signal_number, bool allow_unready_leader) -> int {
  auto const sent = ::killpg(child, signal_number);
  if (sent != 0 && errno == ESRCH && allow_unready_leader) {
    // The direct child may not yet have made itself the terminal's session leader.
    return ::kill(child, signal_number);
  }
  return sent;
}

auto read_descriptor(int fd, std::chrono::milliseconds timeout, bool terminal) -> result<chunk> {
  auto const deadline = clock::now() + timeout;
  auto       buffer   = std::array<char, 16384>{};
  while (true) {
    auto       request = pollfd{.fd = fd, .events = POLLIN, .revents = 0};
    auto const ready   = ::poll(&request, 1, millis_until(deadline));
    if (ready < 0) {
      if (errno == EINTR) {
        continue;
      }
      return std::unexpected(failure("poll", errno));
    }
    if (ready == 0) {
      return chunk{};
    }
    auto const count = ::read(fd, buffer.data(), buffer.size());
    if (count > 0) {
      return chunk{.data_ = std::string{buffer.data(), static_cast<std::size_t>(count)}, .closed_ = false};
    }
    if (count == 0) {
      return chunk{.data_ = {}, .closed_ = true};
    }
    // EIO is how a pty master says the slave side closed.
    if (terminal && errno == EIO) {
      return chunk{.data_ = {}, .closed_ = true};
    }
    if (errno == EINTR) {
      continue;
    }
    if (errno == EAGAIN) {
      // Woken without data (a signal, or a poll that raced the read): wait out the rest of the deadline.
      if (millis_until(deadline) == 0) {
        return chunk{};
      }
      continue;
    }
    return std::unexpected(failure("read", errno));
  }
}

} // namespace

struct process::state {
  int                        master_{-1};
  int                        stdout_reader_{-1};
  bool                       captures_stdout_{};
  pid_t                      child_{-1};
  std::optional<exit_status> reaped_{};

  state()                                = default;
  state(state const&)                    = delete;
  auto operator=(state const&) -> state& = delete;
};

process::process(std::unique_ptr<state> own) noexcept : _state(std::move(own)) {
}

process::process(process&&) noexcept = default;

auto process::operator=(process&& other) noexcept -> process& {
  if (this != &other) {
    release();
    _state = std::move(other._state);
  }
  return *this;
}

process::~process() {
  release();
}

void process::release() noexcept {
  if (!_state) {
    return;
  }
  if (!_state->reaped_.has_value() && _state->child_ > 0) {
    signal_process(_state->child_, SIGKILL, _state->captures_stdout_);
    close_stdout();
    // macOS holds a process's exit until the output it left in the terminal is read, so the buffer is drained while
    // waiting; a child that still has not gone after a few seconds is waited for without draining.
    auto const give_up     = clock::now() + std::chrono::seconds{5};
    auto       wait_status = 0;
    auto       gone        = false;
    while (!gone) {
      auto const done = ::waitpid(_state->child_, &wait_status, clock::now() < give_up ? WNOHANG : 0);
      if (done == _state->child_ || (done < 0 && errno != EINTR)) {
        gone = true;
      } else if (done == 0) {
        auto request = pollfd{.fd = _state->master_, .events = POLLIN, .revents = 0};
        auto buffer  = std::array<char, 4096>{};
        if (::poll(&request, 1, 5) > 0) {
          static_cast<void>(::read(_state->master_, buffer.data(), buffer.size()));
        }
      }
    }
  }
  close_stdout();
  if (_state->master_ >= 0) {
    ::close(_state->master_);
  }
  _state.reset();
}

auto process::spawn(spawn_options const& options) -> result<process> {
  if (options.argv_.empty()) {
    return std::unexpected(invalid("a program needs a command to run"));
  }
  if (!valid(options.size_)) {
    return std::unexpected(invalid("a terminal needs at least one column and one row"));
  }
  if (!options.cwd_.empty()) {
    auto code = std::error_code{};
    if (!std::filesystem::is_directory(options.cwd_, code)) {
      return std::unexpected(invalid(std::format("the working directory {} is not a directory", options.cwd_.string())));
    }
  }
  if (!options.inherit_environment_ && std::ranges::any_of(options.env_, [](auto const& entry) {
        auto const& [name, value] = entry;
        return name.empty() || name.contains('=') || name.contains('\0') || value.contains('\0');
      })) {
    return std::unexpected(invalid("invalid entry in the explicit child environment"));
  }
  auto const environment = merged_environment(options.env_, options.inherit_environment_);
  auto const program     = find_program(options.argv_.front(), environment);
  if (!program) {
    return std::unexpected(invalid(std::format("{} was not found or is not executable", options.argv_.front())));
  }

  // Everything the child needs is built before the fork: between fork and exec only async-signal-safe calls are legal.
  auto arguments = std::vector<char*>{};
  for (auto const& argument : options.argv_) {
    arguments.push_back(const_cast<char*>(argument.c_str()));
  }
  arguments.push_back(nullptr);
  auto variables = std::vector<char*>{};
  for (auto const& entry : environment) {
    variables.push_back(const_cast<char*>(entry.c_str()));
  }
  variables.push_back(nullptr);
  auto const directory = options.cwd_.string();
  auto const path      = program->c_str();
  auto       dimension = window(options.size_);

  auto       own  = std::make_unique<state>();
  auto const lock = std::lock_guard{spawn_lock()};
  auto       pipe = capture_pipe{};
  if (options.capture_stdout_) {
    if (auto opened = pipe.open(); !opened) {
      return std::unexpected(std::move(opened.error()));
    }
  }
  auto       master = -1;
  auto const child  = ::forkpty(&master, nullptr, nullptr, &dimension);
  if (child < 0) {
    return std::unexpected(failure("forkpty", errno));
  }
  if (child == 0) {
    if (pipe.writer_ >= 0) {
      if (::dup2(pipe.writer_, STDOUT_FILENO) < 0) {
        ::_exit(126);
      }
      ::close(pipe.reader_);
      ::close(pipe.writer_);
    }
    auto everything = sigset_t{};
    sigemptyset(&everything);
    sigprocmask(SIG_SETMASK, &everything, nullptr);
    if (!directory.empty() && ::chdir(directory.c_str()) != 0) {
      ::_exit(126);
    }
    ::execve(path, arguments.data(), variables.data());
    ::_exit(127);
  }
  if (pipe.writer_ >= 0) {
    ::close(std::exchange(pipe.writer_, -1));
  }
  own->master_          = master;
  own->child_           = child;
  own->captures_stdout_ = options.capture_stdout_;
  own->stdout_reader_   = std::exchange(pipe.reader_, -1);
  auto const flags      = ::fcntl(master, F_GETFL);
  if (::fcntl(master, F_SETFD, FD_CLOEXEC) != 0 || flags < 0 || ::fcntl(master, F_SETFL, flags | O_NONBLOCK) != 0) {
    auto const saved = errno;
    auto       dying = process{std::move(own)};
    return std::unexpected(failure("fcntl", saved));
  }
  return process{std::move(own)};
}

auto process::pid() const noexcept -> int {
  return _state ? _state->child_ : -1;
}

auto process::read_some(std::chrono::milliseconds timeout) -> result<chunk> {
  return read_descriptor(_state->master_, timeout, true);
}

auto process::read_stdout_some(std::chrono::milliseconds timeout) -> result<chunk> {
  if (_state->stdout_reader_ < 0) {
    return std::unexpected(error{.kind_ = error_kind::unsupported, .code_ = {}, .message_ = "standard output is not open"});
  }
  return read_descriptor(_state->stdout_reader_, timeout, false);
}

void process::close_stdout() noexcept {
  if (_state && _state->stdout_reader_ >= 0) {
    ::close(std::exchange(_state->stdout_reader_, -1));
  }
}

auto process::write_all(std::string_view bytes, std::chrono::milliseconds timeout) -> result<void> {
  auto const deadline = clock::now() + timeout;
  while (!bytes.empty()) {
    auto const count = ::write(_state->master_, bytes.data(), bytes.size());
    if (count > 0) {
      bytes.remove_prefix(static_cast<std::size_t>(count));
      continue;
    }
    if (count < 0 && errno == EINTR) {
      continue;
    }
    if (count < 0 && errno == EAGAIN) {
      auto request = pollfd{.fd = _state->master_, .events = POLLOUT, .revents = 0};
      if (::poll(&request, 1, millis_until(deadline)) == 0) {
        return std::unexpected(invalid("the program did not read its input before the deadline"));
      }
      continue;
    }
    return std::unexpected(failure("write", errno));
  }
  return {};
}

auto process::resize(size terminal_size) -> result<void> {
  if (!valid(terminal_size)) {
    return std::unexpected(invalid("a terminal needs at least one column and one row"));
  }
  auto dimension = window(terminal_size);
  if (::ioctl(_state->master_, TIOCSWINSZ, &dimension) != 0) {
    return std::unexpected(failure("ioctl TIOCSWINSZ", errno));
  }
  return {};
}

auto process::signal(int signal_number) -> result<void> {
  if (_state->reaped_.has_value()) {
    return {};
  }
  if (signal_process(_state->child_, signal_number, _state->captures_stdout_) != 0 && errno != ESRCH) {
    return std::unexpected(failure("killpg", errno));
  }
  return {};
}

auto process::foreground_pgid() const -> result<int> {
  auto const group = ::tcgetpgrp(_state->master_);
  if (group < 0) {
    return std::unexpected(failure("tcgetpgrp", errno));
  }
  return group;
}

auto process::try_wait() -> result<std::optional<exit_status>> {
  if (_state->reaped_.has_value()) {
    return _state->reaped_;
  }
  auto wait_status = 0;
  while (true) {
    auto const done = ::waitpid(_state->child_, &wait_status, WNOHANG);
    if (done == _state->child_) {
      _state->reaped_ = decode(wait_status);
      return _state->reaped_;
    }
    if (done == 0) {
      return std::optional<exit_status>{};
    }
    if (errno != EINTR) {
      return std::unexpected(failure("waitpid", errno));
    }
  }
}

auto process::wait(std::chrono::milliseconds timeout) -> result<std::optional<exit_status>> {
  auto const deadline = clock::now() + timeout;
  while (true) {
    auto status = try_wait();
    if (!status || status->has_value() || clock::now() >= deadline) {
      return status;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds{2});
  }
}

} // namespace impulsor::session::pty
/// @endcond
