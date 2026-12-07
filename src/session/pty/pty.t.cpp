// The pseudo-terminal layer on macOS: programs started on a pty, their output, input, size, signals and exit status.
// Every test starts only /bin/echo, /usr/bin/true, /bin/sh or the session probe, and waits on deadlines, never fixed
// sleeps. No test reaches herdr, codex or claude.
#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <csignal>
#include <unistd.h>

import impulsor.session;
import impulsor.session.pty;
import std;

namespace {

namespace session = impulsor::session;
namespace pty     = impulsor::session::pty;
using namespace std::chrono_literals;

constexpr auto deadline = 4000ms;

auto probe(std::vector<std::string> steps) -> pty::spawn_options {
  auto options  = pty::spawn_options{};
  options.argv_ = {IMPULSOR_SESSION_PROBE};
  options.argv_.insert(options.argv_.end(), steps.begin(), steps.end());
  return options;
}

auto start(pty::spawn_options const& options) -> pty::process {
  auto started = pty::process::spawn(options);
  REQUIRE(started.has_value());
  return std::move(*started);
}

// Reads until `needle` shows up in what came so far, the terminal closes or the deadline passes.
auto read_until(pty::process& running, std::string& seen, std::string_view needle) -> bool {
  auto const end = std::chrono::steady_clock::now() + deadline;
  while (!seen.contains(needle) && std::chrono::steady_clock::now() < end) {
    auto const piece = running.read_some(50ms);
    REQUIRE(piece.has_value());
    seen += piece->data_;
    if (piece->closed_) {
      break;
    }
  }
  return seen.contains(needle);
}

// Reads until the terminal closes or the deadline passes.
auto read_all(pty::process& running) -> std::string {
  auto       seen = std::string{};
  auto const end  = std::chrono::steady_clock::now() + deadline;
  while (std::chrono::steady_clock::now() < end) {
    auto const piece = running.read_some(50ms);
    REQUIRE(piece.has_value());
    seen += piece->data_;
    if (piece->closed_) {
      break;
    }
  }
  return seen;
}

auto finished(pty::process& running) -> session::exit_status {
  auto const status = running.wait(deadline);
  REQUIRE(status.has_value());
  REQUIRE(status->has_value());
  return **status;
}

} // namespace

TEST_CASE("a program's output arrives through the terminal and its exit code is reported", "[pty]") {
  auto running = start({.argv_ = {"/bin/echo", "hello"}, .cwd_ = {}, .env_ = {}, .size_ = {}});
  CHECK(read_all(running) == "hello\r\n");
  auto const status = finished(running);
  CHECK(status.code_ == 0);
  CHECK_FALSE(status.signal_.has_value());
}

TEST_CASE("the PTY separates stdout only when capture is requested", "[pty][stdout]") {
  auto options = probe({"put", "first", "nul", "say", "second", "err", "diagnostic", "exit", "7"});

  SECTION("the default merges stdout and stderr in the PTY") {
    auto running  = start(options);
    auto expected = std::string{"first\0second\r\ndiagnostic\r\n", 26};
    CHECK(read_all(running) == expected);
    CHECK(finished(running).code_ == 7);
  }

  SECTION("capture preserves stdout bytes while stderr stays on the terminal") {
    options.capture_stdout_ = true;
    auto running            = start(options);
    CHECK(read_all(running) == "diagnostic\r\n");
    CHECK(finished(running).code_ == 7);

    auto       captured = std::string{};
    auto       closed   = false;
    auto const end      = std::chrono::steady_clock::now() + deadline;
    while (!closed && std::chrono::steady_clock::now() < end) {
      auto const part = running.read_stdout_some(50ms);
      REQUIRE(part.has_value());
      captured += part->data_;
      closed = part->closed_;
    }
    CHECK(closed);
    CHECK(captured == std::string{"first\0second\n", 13});
  }
}

TEST_CASE("a program that does nothing ends with code 0", "[pty]") {
  auto running = start({.argv_ = {"/usr/bin/true"}, .cwd_ = {}, .env_ = {}, .size_ = {}});
  read_all(running);
  CHECK(finished(running).code_ == 0);
}

TEST_CASE("a program's exit code is carried through, and a later try_wait repeats it", "[pty]") {
  auto running = start(probe({"say", "bye", "exit", "3"}));
  auto seen    = std::string{};
  CHECK(read_until(running, seen, "bye\r\n"));
  CHECK(finished(running).code_ == 3);
  auto const again = running.try_wait();
  REQUIRE(again.has_value());
  REQUIRE(again->has_value());
  CHECK((*again)->code_ == 3);
}

TEST_CASE("a program that is not there, or a missing directory, fails to start instead of exiting 127", "[pty]") {
  CHECK_FALSE(pty::process::spawn({.argv_ = {"/nonexistent/program"}, .cwd_ = {}, .env_ = {}, .size_ = {}}).has_value());
  CHECK_FALSE(pty::process::spawn({.argv_ = {"no-such-program-here"}, .cwd_ = {}, .env_ = {}, .size_ = {}}).has_value());
  CHECK_FALSE(pty::process::spawn({.argv_ = {}, .cwd_ = {}, .env_ = {}, .size_ = {}}).has_value());
  auto options = probe({});
  options.cwd_ = "/nonexistent/directory";
  CHECK_FALSE(pty::process::spawn(options).has_value());
  options       = probe({});
  options.size_ = {.cols_ = 0, .rows_ = 24};
  CHECK_FALSE(pty::process::spawn(options).has_value());
}

TEST_CASE("a bare program name is found in PATH", "[pty]") {
  auto running = start({.argv_ = {"echo", "found"}, .cwd_ = {}, .env_ = {}, .size_ = {}});
  CHECK(read_all(running) == "found\r\n");
  CHECK(finished(running).code_ == 0);
}

TEST_CASE("input written to the terminal reaches the program and is echoed", "[pty]") {
  auto running = start(probe({"line", "exit", "0"}));
  REQUIRE(running.write_all("hello there\n").has_value());
  auto seen = std::string{};
  CHECK(read_until(running, seen, "line:hello there\r\n"));
  CHECK(seen.starts_with("hello there\r\n"));
  CHECK(finished(running).code_ == 0);
}

TEST_CASE("raw input reaches the program byte for byte, without echo", "[pty]") {
  auto running = start(probe({"bytes", "3"}));
  auto seen    = std::string{};
  // Raw mode turns output post-processing off, so the probe's own lines end in a bare newline from here on.
  REQUIRE(read_until(running, seen, "raw\n"));
  REQUIRE(running.write_all(std::string{"\x1b[A", 3}).has_value());
  CHECK(read_until(running, seen, "bytes:1b5b41\n"));
  CHECK_FALSE(seen.contains("\x1b"));
}

TEST_CASE("end of input is seen by the program", "[pty]") {
  auto running = start(probe({"line"}));
  REQUIRE(running.write_all("\x04").has_value()); // the terminal's end-of-file character
  auto seen = std::string{};
  CHECK(read_until(running, seen, "eof\r\n"));
}

TEST_CASE("the terminal starts at the requested size and a resize reaches the program", "[pty]") {
  auto options  = probe({"size", "winch"});
  options.size_ = {.cols_ = 100, .rows_ = 30};
  auto running  = start(options);
  auto seen     = std::string{};
  CHECK(read_until(running, seen, "size:100x30\r\n"));
  REQUIRE(read_until(running, seen, "waiting\r\n"));
  REQUIRE(running.resize({.cols_ = 132, .rows_ = 43}).has_value());
  CHECK(read_until(running, seen, "size:132x43\r\n"));
  CHECK(finished(running).code_ == 0);
}

TEST_CASE("a resize to zero is refused", "[pty]") {
  auto running = start(probe({"sleep", "1"}));
  CHECK_FALSE(running.resize({.cols_ = 0, .rows_ = 10}).has_value());
}

TEST_CASE("TERM is always xterm-256color and the options' other variables override the parent's", "[pty]") {
  auto options = probe({"env", "TERM", "env", "IMPULSOR_PROBE_VAR", "env", "HOME", "env", "IMPULSOR_PROBE_ABSENT"});
  options.env_ = {{"TERM", "dumb"}, {"IMPULSOR_PROBE_VAR", "first"}, {"IMPULSOR_PROBE_VAR", "second"}, {"HOME", "/probe/home"}};
  auto       running = start(options);
  auto const seen    = read_all(running);
  CHECK(seen.contains("TERM=xterm-256color\r\n"));
  CHECK(seen.contains("IMPULSOR_PROBE_VAR=second\r\n"));
  CHECK(seen.contains("HOME=/probe/home\r\n"));
  CHECK(seen.contains("IMPULSOR_PROBE_ABSENT unset\r\n"));
}

TEST_CASE("the parent's environment is inherited", "[pty]") {
  auto       running = start(probe({"env", "PATH"}));
  auto const seen    = read_all(running);
  CHECK(seen.starts_with("PATH="));
}

TEST_CASE("the program runs in the requested directory", "[pty]") {
  auto const temp    = std::filesystem::canonical(std::filesystem::temp_directory_path());
  auto       options = probe({"cwd"});
  options.cwd_       = temp;
  auto running       = start(options);
  CHECK(read_all(running) == std::format("cwd:{}\r\n", temp.string()));
}

TEST_CASE("the child leads its own session and is the terminal's foreground group", "[pty]") {
  auto running = start(probe({"pid", "hold"}));
  auto seen    = std::string{};
  REQUIRE(read_until(running, seen, "holding\r\n"));
  CHECK(seen.contains(std::format("pid:{} pgid:{}\r\n", running.pid(), running.pid())));
  auto const foreground = running.foreground_pgid();
  REQUIRE(foreground.has_value());
  CHECK(*foreground == running.pid());
  CHECK(running.pid() != ::getpid());
}

TEST_CASE("try_wait reports nothing while the program runs, and wait times out", "[pty]") {
  auto running = start(probe({"hold"}));
  auto seen    = std::string{};
  REQUIRE(read_until(running, seen, "holding\r\n"));
  auto const polled = running.try_wait();
  REQUIRE(polled.has_value());
  CHECK_FALSE(polled->has_value());
  auto const waited = running.wait(30ms);
  REQUIRE(waited.has_value());
  CHECK_FALSE(waited->has_value());
}

TEST_CASE("SIGTERM to the group ends a program that does not catch it, and the status says so", "[pty]") {
  auto running = start(probe({"hold"}));
  auto seen    = std::string{};
  REQUIRE(read_until(running, seen, "holding\r\n"));
  REQUIRE(running.signal(SIGTERM).has_value());
  auto const status = finished(running);
  CHECK_FALSE(status.code_.has_value());
  CHECK(status.signal_ == SIGTERM);
}

TEST_CASE("a caught signal is delivered to the program, which then exits normally", "[pty]") {
  auto running = start(probe({"catch"}));
  auto seen    = std::string{};
  REQUIRE(read_until(running, seen, "catching\r\n"));
  REQUIRE(running.signal(SIGHUP).has_value());
  CHECK(read_until(running, seen, "signal:SIGHUP\r\n"));
  CHECK(finished(running).code_ == 0);
}

TEST_CASE("Ctrl-C typed into the terminal interrupts the foreground group", "[pty]") {
  auto running = start(probe({"catch"}));
  auto seen    = std::string{};
  REQUIRE(read_until(running, seen, "catching\r\n"));
  REQUIRE(running.write_all("\x03").has_value());
  CHECK(read_until(running, seen, "signal:SIGINT\r\n"));
}

TEST_CASE("signalling a program that already ended and was reaped is not an error", "[pty]") {
  auto running = start({.argv_ = {"/usr/bin/true"}, .cwd_ = {}, .env_ = {}, .size_ = {}});
  finished(running);
  CHECK(running.signal(SIGKILL).has_value());
}

TEST_CASE("destroying a running process kills and reaps it", "[pty]") {
  auto child = 0;
  {
    auto running = start(probe({"hold"}));
    auto seen    = std::string{};
    REQUIRE(read_until(running, seen, "holding\r\n"));
    child = running.pid();
    REQUIRE(::kill(child, 0) == 0);
  }
  // Reaped: the process no longer exists, not even as a zombie.
  CHECK(::kill(child, 0) == -1);
  CHECK(errno == ESRCH);
}

TEST_CASE("a moved process keeps running, and assigning over a running one kills the old", "[pty]") {
  auto first = start(probe({"hold"}));
  auto seen  = std::string{};
  REQUIRE(read_until(first, seen, "holding\r\n"));
  auto const old_pid = first.pid();
  auto       second  = std::move(first);
  CHECK(second.pid() == old_pid);
  CHECK(::kill(old_pid, 0) == 0);
  second = start({.argv_ = {"/usr/bin/true"}, .cwd_ = {}, .env_ = {}, .size_ = {}});
  CHECK(::kill(old_pid, 0) == -1);
}

TEST_CASE("a flood of output is drained completely", "[pty]") {
  constexpr auto bytes   = std::size_t{1U << 20U};
  auto           running = start(probe({"flood", std::to_string(bytes), "say", "end"}));
  auto           seen    = std::string{};
  CHECK(read_until(running, seen, "end\r\n"));
  // Each 64-byte line arrives as 63 characters and CR LF.
  CHECK(seen.size() >= bytes);
  CHECK(finished(running).code_ == 0);
}

TEST_CASE("the end of the terminal is reported once the program has gone and its output was read", "[pty]") {
  auto running = start({.argv_ = {"/bin/echo", "last"}, .cwd_ = {}, .env_ = {}, .size_ = {}});
  auto seen    = std::string{};
  CHECK(read_until(running, seen, "last\r\n"));
  auto closed = false;
  for (auto tries = 0; tries < 80 && !closed; ++tries) {
    auto const piece = running.read_some(50ms);
    REQUIRE(piece.has_value());
    closed = piece->closed_;
  }
  CHECK(closed);
}

TEST_CASE("a read with nothing to read waits for the deadline and says nothing", "[pty]") {
  auto running = start(probe({"hold"}));
  auto seen    = std::string{};
  REQUIRE(read_until(running, seen, "holding\r\n"));
  auto const piece = running.read_some(20ms);
  REQUIRE(piece.has_value());
  CHECK(piece->data_.empty());
  CHECK_FALSE(piece->closed_);
}

TEST_CASE("approval overlay text is only output: the layer sends nothing of its own (ADR 0002)", "[pty][safety]") {
  // The text is copied from the driver's overlay list (R3); the probe prints it from its arguments.
  constexpr auto overlay = std::string_view{"Would you like to run the following command?"};
  auto           running = start(probe({"say", std::string{overlay}, "line"}));
  auto           seen    = std::string{};
  REQUIRE(read_until(running, seen, overlay));
  // The program now waits for a line. Nothing was typed for it, so ending it by signal leaves no `line:` or `eof`.
  CHECK_FALSE(running.try_wait()->has_value());
  REQUIRE(running.signal(SIGTERM).has_value());
  auto const rest = read_all(running);
  CHECK_FALSE(seen.contains("line:"));
  CHECK_FALSE(rest.contains("line:"));
  CHECK_FALSE(rest.contains("eof"));
  CHECK(finished(running).signal_ == SIGTERM);
}

TEST_CASE("destroying a process that left unread output behind does not wait on that output", "[pty]") {
  {
    auto running = start(probe({"flood", "500000", "hold"}));
    auto seen    = std::string{};
    REQUIRE(read_until(running, seen, "xxxx")); // some of it is read; far more stays in the terminal
  }
  SUCCEED();
}

TEST_CASE("explicit child environment excludes the parent's marker and still forces TERM", "[pty][environment]") {
  constexpr auto parent_only   = "IMPULSOR_TEST_PARENT_ONLY_ENV";
  auto           options       = probe({"env", parent_only, "env", "IMPULSOR_TEST_EXPLICIT_ENV", "env", "TERM"});
  options.inherit_environment_ = false;
  options.env_                 = {{"IMPULSOR_TEST_EXPLICIT_ENV", "explicit"}, {"TERM", "ignored"}};
  auto const old               = std::getenv(parent_only);
  auto const before            = old ? std::optional{std::string{old}} : std::nullopt;
  REQUIRE(::setenv(parent_only, "parent", 1) == 0);
  auto       child    = pty::process::spawn(options);
  auto const restored = before ? ::setenv(parent_only, before->c_str(), 1) : ::unsetenv(parent_only);
  REQUIRE(restored == 0);
  REQUIRE(child.has_value());
  auto const seen = read_all(*child);
  CHECK(seen.contains("IMPULSOR_TEST_PARENT_ONLY_ENV unset"));
  CHECK(seen.contains("IMPULSOR_TEST_EXPLICIT_ENV=explicit"));
  CHECK(seen.contains("TERM=xterm-256color"));
  CHECK(finished(*child).code_ == 0);
}
