/**
 * @file
 * @brief A scripted program for the session tests: its arguments are steps, run in order, and it prints only what they
 * say. Every text it prints, including an approval overlay text, comes from its arguments, so no text of a real
 * application lives here.
 *
 * Steps (a step that takes a word consumes the next argument):
 *   say TEXT         print TEXT and a newline
 *   put TEXT         print TEXT without a newline
 *   err TEXT         print TEXT and a newline to stderr
 *   nul              print one NUL byte to stdout
 *   line             read one line from stdin (the terminal echoes it) and print `line:<text>`, or `eof` at the end
 *   bytes N          switch the terminal to raw mode, read N bytes and print them as `bytes:<hex>`
 *   size             print `size:<cols>x<rows>` from the terminal
 *   winch            wait for SIGWINCH, then print the size
 *   env NAME         print `NAME=<value>` or `NAME unset`
 *   cwd              print `cwd:<directory>`
 *   pid              print `pid:<pid> pgid:<pgid>`
 *   sleep MS         wait
 *   flood N          print N bytes of text, in lines
 *   close-stdout     close stdout and keep running the remaining steps
 *   keep-stdout MS   fork a child that keeps stdout open for MS milliseconds
 *   gate-stdout FILE fork a child that closes stdout on FILE and writes FILE.closed to confirm
 *   catch            wait for SIGINT, SIGTERM or SIGHUP and print `signal:<name>`
 *   hold             wait forever with every signal at its default
 *   exit CODE        end with the code
 * After the last step the probe ends with code 0.
 */
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <termios.h>
#include <unistd.h>

#include <sys/ioctl.h>

import std;

namespace {

void out(std::string const& text, int descriptor = STDOUT_FILENO) {
  std::size_t done = 0;
  while (done < text.size()) {
    auto const count = ::write(descriptor, text.data() + done, text.size() - done);
    if (count < 0) {
      if (errno == EINTR) {
        continue;
      }
      return;
    }
    done += static_cast<std::size_t>(count);
  }
}

void print_size() {
  winsize dimension{};
  if (::ioctl(STDOUT_FILENO, TIOCGWINSZ, &dimension) != 0) {
    out("size:unknown\n");
    return;
  }
  out("size:" + std::to_string(dimension.ws_col) + "x" + std::to_string(dimension.ws_row) + "\n");
}

void no_op(int /*number*/) {
}

// Blocks the signals first, so none arrives before the caller has said it is waiting, then waits for one.
auto wait_for(std::initializer_list<int> numbers, std::string const& announcement) -> int {
  sigset_t set;
  sigemptyset(&set);
  for (auto const number : numbers) {
    sigaddset(&set, number);
    // A blocked signal whose default action is to ignore it (SIGWINCH) is discarded on macOS unless it has a handler.
    struct sigaction action{};
    action.sa_handler = no_op;
    sigemptyset(&action.sa_mask);
    sigaction(number, &action, nullptr);
  }
  sigprocmask(SIG_BLOCK, &set, nullptr);
  out(announcement);
  int received = 0;
  sigwait(&set, &received);
  return received;
}

auto signal_name(int number) -> std::string {
  switch (number) {
  case SIGINT:
    return "SIGINT";
  case SIGTERM:
    return "SIGTERM";
  case SIGHUP:
    return "SIGHUP";
  case SIGWINCH:
    return "SIGWINCH";
  default:
    return std::to_string(number);
  }
}

} // namespace

/// Runs the steps the arguments name, in order.
/// @param argc Argument count.
/// @param argv Arguments, including the program name.
/// @return The code an `exit` step gave, 2 for an unknown step, else 0.
auto main(int argc, char** argv) -> int {
  auto const args = std::vector<std::string>(argv + 1, argv + argc);
  auto       next = [&](std::size_t& at) -> std::string {
    ++at;
    return at < args.size() ? args[at] : std::string{};
  };
  for (std::size_t at = 0; at < args.size(); ++at) {
    auto const& step = args[at];
    if (step == "say") {
      out(next(at) + "\n");
    } else if (step == "put") {
      out(next(at));
    } else if (step == "err") {
      out(next(at) + "\n", STDERR_FILENO);
    } else if (step == "nul") {
      out(std::string(1, '\0'));
    } else if (step == "line") {
      std::string text;
      char        c   = 0;
      bool        got = false;
      while (::read(STDIN_FILENO, &c, 1) == 1) {
        got = true;
        if (c == '\n') {
          break;
        }
        text.push_back(c);
      }
      out(got ? "line:" + text + "\n" : std::string{"eof\n"});
    } else if (step == "bytes") {
      auto const wanted = static_cast<std::size_t>(std::atoi(next(at).c_str()));
      termios    mode{};
      if (::tcgetattr(STDIN_FILENO, &mode) == 0) {
        cfmakeraw(&mode);
        ::tcsetattr(STDIN_FILENO, TCSANOW, &mode);
      }
      out("raw\n");
      std::string hex;
      for (std::size_t have = 0; have < wanted;) {
        unsigned char c = 0;
        if (::read(STDIN_FILENO, &c, 1) != 1) {
          break;
        }
        static constexpr char digits[] = "0123456789abcdef";
        hex.push_back(digits[c >> 4]);
        hex.push_back(digits[c & 15]);
        ++have;
      }
      out("bytes:" + hex + "\n");
    } else if (step == "size") {
      print_size();
    } else if (step == "winch") {
      wait_for({SIGWINCH}, "waiting\n");
      print_size();
    } else if (step == "env") {
      auto const name  = next(at);
      auto const value = std::getenv(name.c_str());
      out(value != nullptr ? name + "=" + value + "\n" : name + " unset\n");
    } else if (step == "cwd") {
      char buffer[4096] = {};
      out(::getcwd(buffer, sizeof buffer) != nullptr ? std::string{"cwd:"} + buffer + "\n" : std::string{"cwd:unknown\n"});
    } else if (step == "pid") {
      out("pid:" + std::to_string(::getpid()) + " pgid:" + std::to_string(::getpgrp()) + "\n");
    } else if (step == "sleep") {
      ::usleep(static_cast<useconds_t>(std::atoi(next(at).c_str())) * 1000U);
    } else if (step == "flood") {
      auto const        wanted = static_cast<std::size_t>(std::atoll(next(at).c_str()));
      std::string const line(63, 'x');
      for (std::size_t sent = 0; sent < wanted; sent += line.size() + 1) {
        out(line + "\n");
      }
    } else if (step == "close-stdout") {
      ::close(STDOUT_FILENO);
    } else if (step == "keep-stdout" || step == "gate-stdout") {
      auto const control = next(at);
      if (std::signal(SIGHUP, SIG_IGN) == SIG_ERR) {
        return 2;
      }
      auto const child = ::fork();
      if (child < 0) {
        return 2;
      }
      if (child == 0) {
        ::close(STDIN_FILENO);
        ::close(STDERR_FILENO);
        if (step == "keep-stdout") {
          std::this_thread::sleep_for(std::chrono::milliseconds{std::atoi(control.c_str())});
        } else {
          using namespace std::chrono_literals;
          auto const until = std::chrono::steady_clock::now() + 4s;
          while (::access(control.c_str(), F_OK) != 0 && std::chrono::steady_clock::now() < until) {
            std::this_thread::sleep_for(5ms);
          }
          ::close(STDOUT_FILENO);
          if (auto* confirmed = std::fopen((control + ".closed").c_str(), "wb")) {
            std::fclose(confirmed);
          }
        }
        ::_exit(0);
      }
    } else if (step == "catch") {
      out("signal:" + signal_name(wait_for({SIGINT, SIGTERM, SIGHUP}, "catching\n")) + "\n");
    } else if (step == "hold") {
      out("holding\n");
      for (;;) {
        ::pause();
      }
    } else if (step == "exit") {
      return std::atoi(next(at).c_str());
    } else {
      out("unknown step:" + step + "\n");
      return 2;
    }
  }
  return 0;
}
