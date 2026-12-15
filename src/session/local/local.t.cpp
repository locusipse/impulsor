// The local host: sessions on pseudo-terminals emulated by libghostty-vt, their screens, input, size, events,
// subscriptions, derived status, processes, signals and ownership. Every test starts only /bin/sh (the host's own shell)
// and the session probe, and waits on deadlines, never on a fixed time longer than the quiet window. No test reaches
// herdr, codex or claude.
#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <csignal>
#include <unistd.h>

import impulsor.session;
import impulsor.session.local;
import impulsor.session.recording;
import std;

namespace {

namespace session   = impulsor::session;
namespace local     = impulsor::session::local;
namespace recording = impulsor::session::recording;
using namespace std::chrono_literals;

constexpr auto deadline = 4000ms;
constexpr auto quiet    = 60ms;

auto const probe_name = std::filesystem::path{IMPULSOR_SESSION_PROBE}.filename().string();

// A command line that runs the probe with the steps, each quoted for the shell.
auto probe(std::vector<std::string> const& steps) -> std::string {
  auto line = std::format("'{}'", IMPULSOR_SESSION_PROBE);
  for (auto const& step : steps) {
    line += " '" + step + "'";
  }
  return line;
}

auto settings() -> local::options {
  return {.quiet_ = quiet, .shell_ = "/bin/sh", .agent_names_ = {probe_name}};
}

// A host with one group, for the tests that need a session.
struct bench {
  local::local_host host_;
  session::group    group_;

  explicit bench(local::options given = settings()) : host_(std::move(given)) {
    auto opened = host_.open_group("impulsor-test", std::filesystem::temp_directory_path());
    REQUIRE(opened.has_value());
    group_ = *opened;
  }

  auto start(std::string command, std::vector<std::pair<std::string, std::string>> env = {}) -> std::string {
    auto const made = host_.spawn({.group_id_ = group_.group_id_,
                                   .label_    = "A",
                                   .cwd_      = {},
                                   .command_  = std::move(command),
                                   .env_      = std::move(env),
                                   .size_     = std::nullopt});
    REQUIRE(made.has_value());
    return made->session_id_;
  }

  auto start_probe(std::vector<std::string> const& steps) -> std::string {
    return start(probe(steps));
  }
};

template <class Check> auto wait_until(Check&& check) -> bool {
  auto const end = std::chrono::steady_clock::now() + deadline;
  while (!check()) {
    if (std::chrono::steady_clock::now() >= end) {
      return false;
    }
    std::this_thread::sleep_for(5ms);
  }
  return true;
}

auto screen_of(session::host& host, std::string const& id) -> std::string {
  auto const read = host.read(id, session::read_source::visible, std::nullopt);
  REQUIRE(read.has_value());
  return read->text_;
}

auto screen_shows(session::host& host, std::string const& id, std::string_view needle) -> bool {
  return wait_until([&] { return screen_of(host, id).contains(needle); });
}

auto events_of(session::host& host, std::string const& id) -> std::vector<session::event> {
  auto const all = host.events(id, 0);
  REQUIRE(all.has_value());
  return *all;
}

auto count_of(std::vector<session::event> const& log, session::event_kind kind) -> std::ptrdiff_t {
  return std::ranges::count_if(log, [&](session::event const& record) { return record.kind_ == kind; });
}

auto has_event(session::host& host, std::string const& id, session::event_kind kind) -> bool {
  return wait_until([&] { return count_of(events_of(host, id), kind) > 0; });
}

auto exit_of(session::host& host, std::string const& id) -> session::exit_status {
  REQUIRE(wait_until([&] { return host.exit_status_of(id).value_or(std::nullopt).has_value(); }));
  return *host.exit_status_of(id).value();
}

auto take_finished_stdout(session::host& host, std::string const& id) -> session::stdout_capture {
  auto capture = session::stdout_capture{};
  REQUIRE(wait_until([&] {
    auto current = host.take_stdout(id);
    REQUIRE(current.has_value());
    capture = std::move(*current);
    return capture.state_ != session::stdout_state::running;
  }));
  return capture;
}

auto alive(int pid) -> bool {
  return ::kill(pid, 0) == 0;
}

class cast_directory {
  std::filesystem::path _path;

public:
  cast_directory()
      : _path(std::filesystem::temp_directory_path() /
              std::format("impulsor-cast-{}-{}", ::getpid(), std::chrono::steady_clock::now().time_since_epoch().count())) {
    REQUIRE(std::filesystem::create_directory(_path));
  }
  ~cast_directory() {
    auto ignored = std::error_code{};
    std::filesystem::remove_all(_path, ignored);
  }
  cast_directory(cast_directory const&)                    = delete;
  auto operator=(cast_directory const&) -> cast_directory& = delete;

  auto path() const -> std::filesystem::path {
    return _path / "probe.cast";
  }
};

} // namespace

TEST_CASE("the host reports the linked libghostty-vt", "[local]") {
  auto       host = local::local_host{settings()};
  auto const info = host.info();
  REQUIRE(info.has_value());
  CHECK(info->version_ == "libghostty-vt 1.0.2");
  CHECK(info->protocol_ == 0);
}

TEST_CASE("a group opens with a shell session, has a label and closes", "[local]") {
  auto host   = local::local_host{settings()};
  auto opened = host.open_group("impulsor-run-1", std::filesystem::temp_directory_path());
  REQUIRE(opened.has_value());
  CHECK(opened->group_id_ == "g-1");
  CHECK_FALSE(opened->tab_id_.empty());
  CHECK_FALSE(opened->session_id_.empty());
  CHECK(host.group_label(opened->group_id_).value() == "impulsor-run-1");
  CHECK(host.exit_status_of(opened->session_id_).value() == std::nullopt);

  REQUIRE(host.close_group(opened->group_id_).has_value());
  CHECK(host.group_label(opened->group_id_).error().kind_ == session::error_kind::not_owned);
  CHECK(host.read(opened->session_id_, session::read_source::visible, std::nullopt).error().kind_ ==
        session::error_kind::not_owned);
}

TEST_CASE("a group's first session is a plain interactive shell that runs what is typed", "[local]") {
  auto host   = local::local_host{settings()};
  auto opened = host.open_group("shell", std::filesystem::temp_directory_path());
  REQUIRE(opened.has_value());
  REQUIRE(host.send_text(opened->session_id_, "echo typed-$((40+2))").has_value());
  std::array<std::string, 1> const enter{"enter"};
  REQUIRE(host.send_keys(opened->session_id_, enter).has_value());
  CHECK(screen_shows(host, opened->session_id_, "typed-42"));
}

TEST_CASE("a spawn in a group this host did not open opens nothing", "[local]") {
  auto host = local::local_host{settings()};
  auto made = host.spawn({.group_id_ = "g-9", .label_ = "A", .cwd_ = {}, .command_ = "true", .env_ = {}, .size_ = std::nullopt});
  REQUIRE_FALSE(made.has_value());
  CHECK(made.error().error_.kind_ == session::error_kind::not_owned);
  CHECK_FALSE(made.error().opened_.has_value());
}

TEST_CASE("a spawn that cannot start fails with a value and opens nothing", "[local]") {
  auto bench = ::bench{};
  auto empty = bench.host_.spawn(
      {.group_id_ = bench.group_.group_id_, .label_ = "A", .cwd_ = {}, .command_ = "", .env_ = {}, .size_ = std::nullopt});
  REQUIRE_FALSE(empty.has_value());
  CHECK(empty.error().error_.kind_ == session::error_kind::rejected);
  CHECK_FALSE(empty.error().opened_.has_value());
  auto no_dir = bench.host_.spawn({.group_id_ = bench.group_.group_id_,
                                   .label_    = "A",
                                   .cwd_      = "/nonexistent/directory",
                                   .command_  = "true",
                                   .env_      = {},
                                   .size_     = std::nullopt});
  REQUIRE_FALSE(no_dir.has_value());
  CHECK(no_dir.error().error_.kind_ == session::error_kind::rejected);
  CHECK_FALSE(no_dir.error().opened_.has_value());
  auto no_shell = local::local_host{{.quiet_ = quiet, .shell_ = "/nonexistent/shell", .agent_names_ = {}}};
  CHECK_FALSE(no_shell.open_group("x", std::filesystem::temp_directory_path()).has_value());
}

TEST_CASE("a program's output is the screen, and its exit is reported", "[local]") {
  auto bench = ::bench{};
  auto id    = bench.start_probe({"say", "hello", "say", "world", "exit", "3"});
  CHECK(screen_shows(bench.host_, id, "hello\nworld"));
  CHECK(exit_of(bench.host_, id).code_ == 3);
  CHECK_FALSE(exit_of(bench.host_, id).signal_.has_value());
  CHECK(screen_of(bench.host_, id) == "hello\nworld"); // the screen stays readable after the program ended
  CHECK(has_event(bench.host_, id, session::event_kind::exited));
  auto const log = events_of(bench.host_, id);
  CHECK(log.back().kind_ == session::event_kind::exited);
  CHECK(log.back().data_ == "exit 3");
}

TEST_CASE("a direct launch passes literal arguments to an absolute executable", "[local]") {
  auto       bench   = ::bench{};
  auto const literal = std::string{"$(echo expanded); * \" and '"};
  auto const started = bench.host_.spawn({.group_id_ = bench.group_.group_id_,
                                          .label_    = "direct",
                                          .cwd_      = {},
                                          .command_  = {},
                                          .env_      = {},
                                          .size_     = std::nullopt,
                                          .argv_     = {IMPULSOR_SESSION_PROBE, "say", literal, "exit", "7"}});
  REQUIRE(started.has_value());
  CHECK(exit_of(bench.host_, started->session_id_).code_ == 7);
  CHECK(screen_of(bench.host_, started->session_id_) == literal);
}

TEST_CASE("an invalid direct launch opens no session", "[local]") {
  auto bench   = ::bench{};
  auto request = session::spawn_request{.group_id_ = bench.group_.group_id_,
                                        .label_    = "direct",
                                        .cwd_      = {},
                                        .command_  = {},
                                        .env_      = {},
                                        .size_     = std::nullopt,
                                        .argv_     = {IMPULSOR_SESSION_PROBE, "say", "hello"}};
  SECTION("the request includes a shell command") {
    request.command_ = "true";
  }
  SECTION("the executable is relative") {
    request.argv_.front() = "session-probe";
  }
  SECTION("an argument contains an embedded NUL") {
    request.argv_.back() = std::string{"before\0after", 12};
  }

  auto const started = bench.host_.spawn(request);
  REQUIRE_FALSE(started.has_value());
  CHECK(started.error().error_.kind_ == session::error_kind::rejected);
  CHECK_FALSE(started.error().opened_.has_value());
}

TEST_CASE("a direct launch captures bounded stdout without sending it to the screen or cast", "[local][stdout]") {
  constexpr auto flood_bytes = 1024U * 1024U;
  auto           expected    = std::string{"first\0line:release\n", 19};
  auto const     line        = std::string(63, 'x') + '\n';
  expected.reserve(expected.size() + flood_bytes + 7);
  for (auto sent = 0U; sent < flood_bytes; sent += static_cast<unsigned>(line.size())) {
    expected += line;
  }
  expected += "second\n";

  auto const cast  = cast_directory{};
  auto       bench = ::bench{};
  auto const started =
      bench.host_.spawn({.group_id_       = bench.group_.group_id_,
                         .label_          = "direct",
                         .cwd_            = {},
                         .command_        = {},
                         .env_            = {},
                         .size_           = std::nullopt,
                         .recording_path_ = cast.path(),
                         .argv_           = {IMPULSOR_SESSION_PROBE, "put", "first", "nul", "err", "ready", "line", "flood",
                                             std::to_string(flood_bytes), "say", "second", "err", "diagnostic", "exit", "7"},
                         .stdout_limit_   = expected.size()});
  REQUIRE(started.has_value());
  auto const& id = started->session_id_;
  REQUIRE(screen_shows(bench.host_, id, "ready"));
  auto const pending = bench.host_.take_stdout(id);
  REQUIRE(pending.has_value());
  CHECK(pending->state_ == session::stdout_state::running);
  CHECK(pending->bytes_.empty());
  REQUIRE(bench.host_.send_text(id, "release\n").has_value());

  auto const captured = take_finished_stdout(bench.host_, id);
  CHECK(captured.state_ == session::stdout_state::complete);
  CHECK(captured.bytes_.size() == expected.size());
  CHECK(std::ranges::equal(captured.bytes_, expected));
  CHECK(exit_of(bench.host_, id).code_ == 7);
  CHECK_FALSE(bench.host_.take_stdout(id).has_value());

  auto const screen = screen_of(bench.host_, id);
  CHECK(screen.contains("diagnostic"));
  CHECK_FALSE(screen.contains("first"));
  CHECK_FALSE(screen.contains("line:release"));
  CHECK_FALSE(screen.contains("second"));
  REQUIRE(bench.host_.close(id).has_value());
  auto const replayed = recording::replay(cast.path());
  REQUIRE(replayed.has_value());
  CHECK(replayed->text_ == screen);
}

TEST_CASE("stdout capture distinguishes complete, oversized, and unfinished streams", "[local][stdout]") {
  auto bench    = ::bench{};
  auto request  = session::spawn_request{.group_id_     = bench.group_.group_id_,
                                         .label_        = "direct",
                                         .cwd_          = {},
                                         .command_      = {},
                                         .env_          = {},
                                         .size_         = std::nullopt,
                                         .argv_         = {IMPULSOR_SESSION_PROBE, "exit", "0"},
                                         .stdout_limit_ = 64};
  auto expected = session::stdout_state::complete;
  SECTION("an empty stream that closed is complete") {
  }
  SECTION("one byte beyond the cap makes the entire result unavailable") {
    request.argv_ = {IMPULSOR_SESSION_PROBE, "flood", "64", "put", "x"};
    expected      = session::stdout_state::limit_exceeded;
  }
  SECTION("the leader's successful exit is not enough while a descendant holds stdout") {
    request.argv_ = {IMPULSOR_SESSION_PROBE, "say", "partial", "keep-stdout", "3000", "exit", "0"};
    expected      = session::stdout_state::incomplete;
  }
  auto const started = bench.host_.spawn(request);
  REQUIRE(started.has_value());
  auto const captured = take_finished_stdout(bench.host_, started->session_id_);
  CHECK(captured.state_ == expected);
  CHECK(captured.bytes_.empty());
}

TEST_CASE("closing stdout does not complete capture while its program still runs", "[local][stdout]") {
  auto       bench = ::bench{};
  auto const started =
      bench.host_.spawn({.group_id_     = bench.group_.group_id_,
                         .label_        = "direct",
                         .cwd_          = {},
                         .command_      = {},
                         .env_          = {},
                         .size_         = std::nullopt,
                         .argv_         = {IMPULSOR_SESSION_PROBE, "put", "prefix", "close-stdout", "err", "waiting", "hold"},
                         .stdout_limit_ = 64});
  REQUIRE(started.has_value());
  auto const& id = started->session_id_;
  REQUIRE(screen_shows(bench.host_, id, "waiting"));
  REQUIRE(has_event(bench.host_, id, session::event_kind::idle));
  auto const capture = bench.host_.take_stdout(id);
  REQUIRE(capture.has_value());
  CHECK(capture->state_ == session::stdout_state::running);
  CHECK(capture->bytes_.empty());
  REQUIRE(bench.host_.close(id).has_value());
}

TEST_CASE("stdout EOF after a stalled pump cannot satisfy the exit deadline", "[local][stdout]") {
  auto const directory    = cast_directory{};
  auto const gate         = directory.path().parent_path() / "release-stdout";
  auto       confirmation = gate;
  confirmation += ".closed";
  auto       entered     = std::atomic<bool>{};
  auto       resume      = std::atomic<bool>{};
  auto       was_pending = std::atomic<bool>{};
  auto       bench       = ::bench{};
  auto const ticker      = bench.start_probe({"say", "ticker", "hold"});
  REQUIRE(screen_shows(bench.host_, ticker, "ticker"));
  auto const started = bench.host_.spawn(
      {.group_id_ = bench.group_.group_id_,
       .label_    = "direct",
       .cwd_      = {},
       .command_  = {},
       .env_      = {},
       .size_     = std::nullopt,
       .argv_     = {IMPULSOR_SESSION_PROBE, "put", "prefix", "gate-stdout", gate.string(), "err", "armed", "line", "exit", "0"},
       .stdout_limit_ = 64});
  REQUIRE(started.has_value());
  auto const& id = started->session_id_;
  REQUIRE(screen_shows(bench.host_, id, "armed"));
  auto const processes = bench.host_.list_processes(id);
  REQUIRE(processes.has_value());
  REQUIRE(processes->shell_pid_.has_value());
  auto const leader = static_cast<int>(*processes->shell_pid_);
  REQUIRE(alive(leader));

  // A match callback runs immediately after the pump. Requeue until the pump reaps the leader, then stall that thread.
  auto const subscribed = bench.host_.subscribe(ticker, [&, ticker, id, leader](session::event const& event) {
    if (event.kind_ != session::event_kind::matched || entered || resume) {
      return;
    }
    if (alive(leader)) {
      std::this_thread::sleep_for(1ms);
      if (!resume) {
        static_cast<void>(bench.host_.watch(ticker, "ticker"));
      }
      return;
    }
    auto const capture = bench.host_.take_stdout(id);
    was_pending        = capture && capture->state_ == session::stdout_state::running;
    entered            = true;
    static_cast<void>(wait_until([&] { return resume.load(); }));
  });
  REQUIRE(subscribed.has_value());
  // Release the callback before host destruction even if an assertion fails.
  auto const release_callback = [&resume](void const*) { resume = true; };
  auto const guard            = std::unique_ptr<void const, decltype(release_callback)>{&resume, release_callback};
  REQUIRE(bench.host_.send_text(id, "finish\n").has_value());
  REQUIRE(bench.host_.watch(ticker, "ticker").has_value());
  REQUIRE(wait_until([&] { return entered.load(); }));
  REQUIRE(was_pending);

  // The writer may close only after the known 100 ms post-exit window, while the pump still cannot run.
  std::this_thread::sleep_for(150ms);
  REQUIRE(std::ofstream{gate}.good());
  REQUIRE(wait_until([&] { return std::filesystem::exists(confirmation); }));
  resume             = true;
  auto const capture = take_finished_stdout(bench.host_, id);
  CHECK(capture.state_ == session::stdout_state::incomplete);
  CHECK(capture.bytes_.empty());
  CHECK(exit_of(bench.host_, id).code_ == 0);
  REQUIRE(bench.host_.unsubscribe(*subscribed).has_value());
}

TEST_CASE("default terminal output is not available as a separate stdout capture", "[local][stdout]") {
  auto       bench = ::bench{};
  auto const id    = bench.start_probe({"say", "ordinary", "err", "diagnostic"});
  CHECK(exit_of(bench.host_, id).code_ == 0);
  CHECK(screen_of(bench.host_, id) == "ordinary\ndiagnostic");
  auto const capture = bench.host_.take_stdout(id);
  REQUIRE_FALSE(capture.has_value());
  CHECK(capture.error().kind_ == session::error_kind::unsupported);
}

TEST_CASE("stdout capture requires a positive limit and a direct launch", "[local][stdout]") {
  auto bench   = ::bench{};
  auto request = session::spawn_request{.group_id_     = bench.group_.group_id_,
                                        .label_        = "direct",
                                        .cwd_          = {},
                                        .command_      = {},
                                        .env_          = {},
                                        .size_         = std::nullopt,
                                        .argv_         = {IMPULSOR_SESSION_PROBE, "exit", "0"},
                                        .stdout_limit_ = 64};
  SECTION("a zero limit") {
    request.stdout_limit_ = 0;
  }
  SECTION("a shell command") {
    request.argv_.clear();
    request.command_ = "true";
  }
  auto const started = bench.host_.spawn(request);
  REQUIRE_FALSE(started.has_value());
  CHECK(started.error().error_.kind_ == session::error_kind::rejected);
  CHECK_FALSE(started.error().opened_.has_value());
}

TEST_CASE("a recorded local session replays the probe screen, title and size", "[local][recording]") {
  auto const cast    = cast_directory{};
  auto       bench   = ::bench{};
  auto const started = bench.host_.spawn(
      {.group_id_       = bench.group_.group_id_,
       .label_          = "recorded",
       .cwd_            = {},
       .command_        = probe({"put", "\x1b]2;recorded title\x07", "say", "before", "winch", "say", "after", "exit", "7"}),
       .env_            = {},
       .size_           = session::size{.cols_ = 40, .rows_ = 10},
       .recording_path_ = cast.path()});
  REQUIRE(started.has_value());
  auto const& id = started->session_id_;
  REQUIRE(screen_shows(bench.host_, id, "waiting"));
  REQUIRE(bench.host_.watch(id, "waiting").has_value());
  REQUIRE(bench.host_.resize(id, {.cols_ = 52, .rows_ = 12}).has_value());
  REQUIRE(has_event(bench.host_, id, session::event_kind::exited));
  CHECK(exit_of(bench.host_, id).code_ == 7);
  REQUIRE(bench.host_.recording_status(id).has_value());

  auto const live = bench.host_.take_snapshot(id);
  REQUIRE(live.has_value());
  auto const replayed = recording::replay(cast.path());
  REQUIRE(replayed.has_value());
  CHECK(replayed->text_ == live->text_);
  CHECK(replayed->text_.contains("size:52x12\nafter"));
  CHECK(replayed->title_ == "recorded title");
  REQUIRE(replayed->size_.has_value());
  CHECK(replayed->size_->cols_ == 52);
  CHECK(replayed->size_->rows_ == 12);

  auto file = std::ifstream{cast.path()};
  REQUIRE(file.is_open());
  auto const wire = std::string(std::istreambuf_iterator<char>{file}, {});
  CHECK(wire.contains(R"("p")"));
  CHECK(wire.contains(R"(\"matched\")"));
  CHECK(wire.contains(R"(\"title\")"));
  CHECK(wire.contains(R"("r","52x12")"));
  CHECK(wire.contains(R"("x","7")"));
}

TEST_CASE("closing a recorded session flushes the cast with the process signal status", "[local][recording]") {
  auto const cast    = cast_directory{};
  auto       bench   = ::bench{};
  auto const started = bench.host_.spawn({.group_id_       = bench.group_.group_id_,
                                          .label_          = "recorded",
                                          .cwd_            = {},
                                          .command_        = "exec " + probe({"say", "before close", "hold"}),
                                          .env_            = {},
                                          .size_           = std::nullopt,
                                          .recording_path_ = cast.path()});
  REQUIRE(started.has_value());
  auto const& id = started->session_id_;
  REQUIRE(screen_shows(bench.host_, id, "holding"));
  REQUIRE(bench.host_.close(id).has_value());

  auto const replayed = recording::replay(cast.path());
  REQUIRE(replayed.has_value());
  CHECK(replayed->text_ == "before close\nholding");
  auto file = std::ifstream{cast.path()};
  REQUIRE(file.is_open());
  auto const wire = std::string(std::istreambuf_iterator<char>{file}, {});
  CHECK(wire.contains(std::format("\"x\",\"{}\"", 128 + SIGKILL)));

  namespace fs = std::filesystem;
  CHECK((fs::status(cast.path()).permissions() & (fs::perms::group_all | fs::perms::others_all)) == fs::perms::none);
}

TEST_CASE("a local spawn reports a recording destination it cannot open", "[local][recording]") {
  auto const cast    = cast_directory{};
  auto       bench   = ::bench{};
  auto const started = bench.host_.spawn({.group_id_       = bench.group_.group_id_,
                                          .label_          = "recorded",
                                          .cwd_            = {},
                                          .command_        = probe({"hold"}),
                                          .env_            = {},
                                          .size_           = std::nullopt,
                                          .recording_path_ = cast.path() / "missing.cast"});
  REQUIRE_FALSE(started.has_value());
  CHECK_FALSE(started.error().opened_.has_value());
}

TEST_CASE("a failed recorded spawn releases the path for a retry without replacing existing casts", "[local][recording]") {
  auto const cast    = cast_directory{};
  auto       bench   = ::bench{};
  auto       request = session::spawn_request{.group_id_       = bench.group_.group_id_,
                                              .label_          = "recorded",
                                              .cwd_            = cast.path().parent_path() / "missing-working-directory",
                                              .command_        = probe({"say", "retried", "exit", "0"}),
                                              .env_            = {},
                                              .size_           = std::nullopt,
                                              .recording_path_ = cast.path()};
  auto const failed  = bench.host_.spawn(request);
  REQUIRE_FALSE(failed.has_value());
  CHECK_FALSE(failed.error().opened_.has_value());
  CHECK_FALSE(std::filesystem::exists(cast.path()));

  request.cwd_.clear();
  auto const started = bench.host_.spawn(request);
  REQUIRE(started.has_value());
  CHECK(exit_of(bench.host_, started->session_id_).code_ == 0);
  REQUIRE(bench.host_.close(started->session_id_).has_value());

  auto const collision = bench.host_.spawn(request);
  REQUIRE_FALSE(collision.has_value());
  CHECK_FALSE(collision.error().opened_.has_value());

  auto const replayed = recording::replay(cast.path());
  REQUIRE(replayed.has_value());
  CHECK(replayed->text_ == "retried");
}

TEST_CASE("typed text and keys reach the program, and the terminal echoes them", "[local]") {
  auto bench = ::bench{};
  auto id    = bench.start_probe({"line", "line"});
  REQUIRE(bench.host_.send_text(id, "hello there").has_value());
  CHECK(screen_shows(bench.host_, id, "hello there"));
  CHECK_FALSE(screen_of(bench.host_, id).contains("line:"));
  std::array<std::string, 1> const enter{"enter"};
  REQUIRE(bench.host_.send_keys(id, enter).has_value());
  CHECK(screen_shows(bench.host_, id, "line:hello there"));
  std::array<std::string, 2> const bad{"enter", "no-such-key"};
  auto const                       refused = bench.host_.send_keys(id, bad);
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error().kind_ == session::error_kind::rejected);
  auto const inputs = events_of(bench.host_, id);
  CHECK(count_of(inputs, session::event_kind::input) == 2); // the text, and the enter; nothing for the refused keys
}

TEST_CASE("a prompt is the text and Enter, as a paste when the program asked for one", "[local]") {
  auto bench = ::bench{};
  auto plain = bench.start_probe({"line"});
  REQUIRE(bench.host_.prompt(plain, "go on").has_value());
  CHECK(screen_shows(bench.host_, plain, "line:go on"));

  // The program turns bracketed paste on first; the prompt then arrives between the paste markers.
  auto pasted = bench.start(std::format("printf '\\033[?2004h'; {}", probe({"line"})));
  REQUIRE(has_event(bench.host_, pasted, session::event_kind::output));
  REQUIRE(bench.host_.prompt(pasted, "inside \x1b[201~ marker").has_value());
  CHECK(wait_until([&] {
    auto const log = events_of(bench.host_, pasted);
    return std::ranges::any_of(log, [](session::event const& record) {
      return record.kind_ == session::event_kind::input && record.data_ == "\x1b[200~inside  marker\x1b[201~";
    });
  }));
}

TEST_CASE("a resize reaches the program, the emulation and the snapshot", "[local]") {
  auto bench = ::bench{};
  auto id    = bench.start_probe({"size", "winch"});
  CHECK(screen_shows(bench.host_, id, "size:80x24"));
  REQUIRE(screen_shows(bench.host_, id, "waiting"));
  REQUIRE(bench.host_.resize(id, {.cols_ = 132, .rows_ = 43}).has_value());
  CHECK(screen_shows(bench.host_, id, "size:132x43"));
  auto const shot = bench.host_.take_snapshot(id);
  REQUIRE(shot.has_value());
  REQUIRE(shot->size_.has_value());
  CHECK(shot->size_->cols_ == 132);
  CHECK(shot->size_->rows_ == 43);
  auto const log = events_of(bench.host_, id);
  CHECK(std::ranges::any_of(log, [](session::event const& record) {
    return record.kind_ == session::event_kind::resized && record.data_ == "132x43";
  }));
  CHECK_FALSE(bench.host_.resize(id, {.cols_ = 0, .rows_ = 10}).has_value());
}

TEST_CASE("the size of a spawn is the terminal's size", "[local]") {
  auto bench = ::bench{};
  auto made  = bench.host_.spawn({.group_id_ = bench.group_.group_id_,
                                  .label_    = "A",
                                  .cwd_      = {},
                                  .command_  = probe({"size"}),
                                  .env_      = {},
                                  .size_     = session::size{.cols_ = 100, .rows_ = 30}});
  REQUIRE(made.has_value());
  CHECK(screen_shows(bench.host_, made->session_id_, "size:100x30"));
}

TEST_CASE("a read takes the last lines and says when it cut", "[local]") {
  auto bench = ::bench{};
  auto id    = bench.start_probe({"say", "one", "say", "two", "say", "three", "hold"});
  REQUIRE(screen_shows(bench.host_, id, "holding"));
  auto const all = bench.host_.read(id, session::read_source::visible, std::nullopt);
  REQUIRE(all.has_value());
  CHECK(all->text_ == "one\ntwo\nthree\nholding");
  CHECK_FALSE(all->truncated_);
  CHECK(all->pane_id_ == id);
  auto const last = bench.host_.read(id, session::read_source::recent, 2U);
  REQUIRE(last.has_value());
  CHECK(last->text_ == "three\nholding");
  CHECK(last->truncated_);
  CHECK(last->source_ == session::read_source::recent);
  CHECK(last->revision_ == all->revision_);
}

TEST_CASE("a snapshot carries the screen, cursor, title and screen mode", "[local]") {
  auto bench = ::bench{};
  auto id    = bench.start(std::format("printf 'ab\\033]2;the title\\007\\033[?1049hxy'; {}", probe({"hold"})));
  REQUIRE(screen_shows(bench.host_, id, "holding"));
  auto const shot = bench.host_.take_snapshot(id);
  REQUIRE(shot.has_value());
  CHECK(shot->session_id_ == id);
  CHECK(shot->text_.contains("xy"));
  CHECK_FALSE(shot->text_.contains("ab"));
  CHECK(shot->title_ == "the title");
  CHECK(shot->alternate_screen_ == true);
  REQUIRE(shot->cursor_.has_value());
  CHECK(shot->cursor_->visible_);
  CHECK(shot->size_->cols_ == 80);
  CHECK(shot->revision_ > 0);
  auto const log = events_of(bench.host_, id);
  CHECK(std::ranges::any_of(log, [](session::event const& record) {
    return record.kind_ == session::event_kind::title && record.data_ == "the title";
  }));
}

TEST_CASE("the bell is an event", "[local]") {
  auto bench = ::bench{};
  auto id    = bench.start(std::format("printf '\\007'; {}", probe({"hold"})));
  CHECK(has_event(bench.host_, id, session::event_kind::bell));
}

TEST_CASE("the log numbers its events from 1 and gives the later ones", "[local]") {
  auto bench = ::bench{};
  auto id    = bench.start_probe({"say", "hi"});
  REQUIRE(has_event(bench.host_, id, session::event_kind::exited));
  auto const log = events_of(bench.host_, id);
  REQUIRE(log.size() >= 3);
  for (std::size_t at = 0; at < log.size(); ++at) {
    CHECK(log[at].seq_ == at + 1);
    CHECK(log[at].session_id_ == id);
  }
  CHECK(log.front().kind_ == session::event_kind::output);
  CHECK(count_of(log, session::event_kind::screen_changed) >= 1);
  CHECK(count_of(log, session::event_kind::exited) == 1);
  auto const later = bench.host_.events(id, 1);
  REQUIRE(later.has_value());
  CHECK(later->size() == log.size() - 1);
  CHECK(later->front().seq_ == 2);
  CHECK(bench.host_.events(id, log.back().seq_).value().empty());
}

TEST_CASE("a session that goes quiet is idle once, and again after more output", "[local]") {
  auto bench = ::bench{};
  auto id    = bench.start_probe({"say", "ready", "line", "hold"});
  REQUIRE(has_event(bench.host_, id, session::event_kind::idle));
  auto const first = count_of(events_of(bench.host_, id), session::event_kind::idle);
  CHECK(first == 1);
  REQUIRE(bench.host_.prompt(id, "more").has_value());
  CHECK(wait_until([&] { return count_of(events_of(bench.host_, id), session::event_kind::idle) == 2; }));
}

TEST_CASE("a sink gets the later events in order, on the host's thread, and may call the host", "[local]") {
  auto       bench   = ::bench{};
  auto       id      = bench.start_probe({"line", "say", "done"});
  auto       mutex   = std::mutex{};
  auto       seen    = std::vector<session::event>{};
  auto       reads   = std::atomic<int>{0};
  auto const caller  = std::this_thread::get_id();
  auto       foreign = std::atomic<bool>{true};
  auto const token   = bench.host_.subscribe(id, [&](session::event const& record) {
    if (std::this_thread::get_id() == caller) {
      foreign = false;
    }
    if (bench.host_.read(id, session::read_source::visible, std::nullopt).has_value()) { // no lock is held in a sink
      reads++;
    }
    auto const lock = std::lock_guard{mutex};
    seen.push_back(record);
  });
  REQUIRE(token.has_value());
  REQUIRE(bench.host_.send_text(id, "x\n").has_value());
  REQUIRE(wait_until([&] {
    auto const lock = std::lock_guard{mutex};
    return std::ranges::any_of(seen, [](session::event const& record) { return record.kind_ == session::event_kind::exited; });
  }));
  REQUIRE(bench.host_.unsubscribe(*token).has_value());
  auto const lock = std::lock_guard{mutex};
  CHECK(foreign.load());
  CHECK(reads.load() > 0);
  REQUIRE_FALSE(seen.empty());
  CHECK(seen.front().kind_ == session::event_kind::input);
  for (std::size_t at = 1; at < seen.size(); ++at) {
    CHECK(seen[at].seq_ == seen[at - 1].seq_ + 1);
  }
  CHECK_FALSE(bench.host_.unsubscribe(*token).has_value());
  CHECK(bench.host_.unsubscribe(9999).error().kind_ == session::error_kind::rejected);
  CHECK(bench.host_.subscribe("s-99", [](session::event const&) {}).error().kind_ == session::error_kind::not_owned);
}

TEST_CASE("a watched text emits matched when it appears, at once if it is there, and again after it went away", "[local]") {
  // The text is copied from the driver's overlay list (R3); the probe prints it from its arguments.
  constexpr auto overlay = std::string_view{"Would you like to run the following command?"};
  auto           bench   = ::bench{};
  auto           id      = bench.start_probe(
      {"line", "say", std::string{overlay}, "line", "put", "\x1b[2J\x1b[H", "line", "say", std::string{overlay}, "hold"});
  REQUIRE(bench.host_.watch(id, overlay).has_value());
  CHECK(count_of(events_of(bench.host_, id), session::event_kind::matched) == 0);
  CHECK_FALSE(bench.host_.watch(id, "").has_value());
  CHECK(bench.host_.watch("s-99", "x").error().kind_ == session::error_kind::not_owned);

  auto const matches = [&] { return count_of(events_of(bench.host_, id), session::event_kind::matched); };
  REQUIRE(bench.host_.send_text(id, "a\n").has_value());
  REQUIRE(wait_until([&] { return matches() == 1; }));
  REQUIRE(bench.host_.send_text(id, "b\n").has_value()); // the next step clears the screen: the text goes away
  REQUIRE(wait_until([&] { return !screen_of(bench.host_, id).contains(overlay); }));
  REQUIRE(bench.host_.send_text(id, "c\n").has_value()); // and the last prints it again
  CHECK(wait_until([&] { return matches() == 2; }));
  auto const log = events_of(bench.host_, id);
  CHECK(std::ranges::all_of(log, [&](session::event const& record) {
    return record.kind_ != session::event_kind::matched || record.data_ == overlay;
  }));

  auto const there = bench.host_.watch(id, "holding");
  REQUIRE(there.has_value());
  CHECK(wait_until([&] {
    return std::ranges::count_if(events_of(bench.host_, id), [](session::event const& record) {
             return record.kind_ == session::event_kind::matched && record.data_ == "holding";
           }) == 1;
  }));
}

TEST_CASE("the terminal answers a program's questions, and those answers are not input (ADR 0002)", "[local][safety]") {
  auto bench = ::bench{};
  // Raw mode first, so the cursor-position report arrives as bytes: the program asked at column 3 of row 1.
  auto id = bench.start(std::format("stty raw -echo; printf 'ab\\033[6n'; {}", probe({"bytes", "6"})));
  REQUIRE(screen_shows(bench.host_, id, "bytes:1b5b313b3352"));
  auto const log = events_of(bench.host_, id);
  CHECK(std::ranges::any_of(log, [](session::event const& record) {
    return record.kind_ == session::event_kind::query && record.data_ == "\x1b[1;3R";
  }));
  CHECK(count_of(log, session::event_kind::input) == 0);
}

TEST_CASE("an approval prompt on the screen is only output: nothing is sent and the status is never blocked (ADR 0002)",
          "[local][safety]") {
  constexpr auto overlay = std::string_view{"Would you like to run the following command?"};
  auto           bench   = ::bench{};
  auto           id      = bench.start_probe({"say", std::string{overlay}, "line"});
  REQUIRE(screen_shows(bench.host_, id, overlay));
  REQUIRE(has_event(bench.host_, id, session::event_kind::idle));
  auto const state = bench.host_.status(id);
  REQUIRE(state.has_value());
  CHECK(state->status_ == session::agent_status::idle);
  CHECK(state->status_ != session::agent_status::blocked);
  auto const log = events_of(bench.host_, id);
  CHECK(count_of(log, session::event_kind::input) == 0);
  CHECK_FALSE(screen_of(bench.host_, id).contains("line:"));
  CHECK_FALSE(screen_of(bench.host_, id).contains("eof"));
  CHECK_FALSE(bench.host_.exit_status_of(id).value().has_value());
}

TEST_CASE("the agent is the foreground process named in agent_names_, working while it prints and idle after", "[local]") {
  auto bench = ::bench{};
  auto id    = bench.start_probe({"say", "ready", "hold"});
  REQUIRE(screen_shows(bench.host_, id, "holding"));
  auto const early = bench.host_.status(id);
  REQUIRE(early.has_value());
  CHECK(early->pane_id_ == id);
  CHECK(early->agent_ == probe_name);
  CHECK(wait_until([&] { return bench.host_.status(id).value().status_ == session::agent_status::idle; }));
  CHECK(bench.host_.status(id).value().agent_ == probe_name);
}

TEST_CASE("a process that is not in agent_names_ is no agent, and the default names are codex and claude", "[local]") {
  auto other = ::bench{{.quiet_ = quiet, .shell_ = "/bin/sh", .agent_names_ = {"codex"}}};
  auto id    = other.start_probe({"say", "ready", "hold"});
  REQUIRE(screen_shows(other.host_, id, "holding"));
  auto const state = other.host_.status(id);
  REQUIRE(state.has_value());
  CHECK_FALSE(state->agent_.has_value());
  CHECK(state->status_ == session::agent_status::unknown);
  CHECK(local::options{}.agent_names_ == std::vector<std::string>{"codex", "claude"});
  CHECK(local::options{}.quiet_ == 750ms);
  CHECK(local::options{}.shell_ == "/bin/sh");
}

TEST_CASE("an agent is matched by the file name of argv[0] too", "[local]") {
  auto bench = ::bench{{.quiet_ = quiet, .shell_ = "/bin/sh", .agent_names_ = {"renamed-agent"}}};
  auto id    = bench.start(std::format("exec -a renamed-agent '{}' say ready hold", IMPULSOR_SESSION_PROBE));
  REQUIRE(screen_shows(bench.host_, id, "holding"));
  auto const state = bench.host_.status(id);
  REQUIRE(state.has_value());
  CHECK(state->agent_ == "renamed-agent");
}

TEST_CASE("a session whose program ended has no agent and no processes", "[local]") {
  auto bench = ::bench{};
  auto id    = bench.start_probe({"say", "bye"});
  REQUIRE(has_event(bench.host_, id, session::event_kind::exited));
  auto const state = bench.host_.status(id);
  REQUIRE(state.has_value());
  CHECK_FALSE(state->agent_.has_value());
  CHECK(state->status_ == session::agent_status::unknown);
  auto const info = bench.host_.list_processes(id);
  REQUIRE(info.has_value());
  CHECK(info->foreground_.empty());
  CHECK_FALSE(info->shell_pid_.has_value());
}

TEST_CASE("the foreground process list names the running program with its arguments", "[local]") {
  auto bench = ::bench{};
  auto id    = bench.start_probe({"say", "ready", "hold"});
  REQUIRE(screen_shows(bench.host_, id, "holding"));
  auto const info = bench.host_.list_processes(id);
  REQUIRE(info.has_value());
  CHECK(info->pane_id_ == id);
  REQUIRE(info->shell_pid_.has_value());
  auto const agents =
      std::ranges::count_if(info->foreground_, [](session::process const& entry) { return entry.name_ == probe_name; });
  REQUIRE(agents == 1);
  auto const& entry =
      *std::ranges::find_if(info->foreground_, [](session::process const& found) { return found.name_ == probe_name; });
  CHECK(entry.argv_.front() == IMPULSOR_SESSION_PROBE);
  CHECK(entry.argv_.size() == 4);
  CHECK(entry.argv_.back() == "hold");
  REQUIRE(entry.cwd_.has_value());
  // A spawn with no directory runs where the host's process is.
  CHECK(std::filesystem::canonical(*entry.cwd_) == std::filesystem::canonical(std::filesystem::current_path()));
}

TEST_CASE("the environment is the parent's with TERM forced and the request's variables over it", "[local]") {
  auto bench = ::bench{};
  auto id    = bench.start(probe({"env", "TERM", "env", "IMPULSOR_LOCAL_VAR", "env", "PATH", "env", "IMPULSOR_LOCAL_ABSENT"}),
                           {{"TERM", "dumb"}, {"IMPULSOR_LOCAL_VAR", "first"}, {"IMPULSOR_LOCAL_VAR", "second"}});
  REQUIRE(has_event(bench.host_, id, session::event_kind::exited));
  auto text = std::string{};
  for (auto const& event : events_of(bench.host_, id)) {
    if (event.kind_ == session::event_kind::output) {
      text += event.data_;
    }
  }
  CHECK(text.contains("TERM=xterm-256color\r\n"));
  CHECK(text.contains("IMPULSOR_LOCAL_VAR=second\r\n"));
  CHECK(text.contains("PATH="));
  CHECK(text.contains("IMPULSOR_LOCAL_ABSENT unset"));
}

TEST_CASE("the command runs in the requested directory", "[local]") {
  auto       bench = ::bench{};
  auto const dir   = std::filesystem::canonical(std::filesystem::temp_directory_path());
  auto       made  = bench.host_.spawn({.group_id_ = bench.group_.group_id_,
                                        .label_    = "A",
                                        .cwd_      = dir,
                                        .command_  = probe({"cwd"}),
                                        .env_      = {},
                                        .size_     = std::nullopt});
  REQUIRE(made.has_value());
  CHECK(screen_shows(bench.host_, made->session_id_, std::format("cwd:{}", dir.string())));
}

TEST_CASE("Ctrl-C typed into a session interrupts its foreground program", "[local]") {
  auto bench = ::bench{};
  auto id    = bench.start_probe({"catch"});
  REQUIRE(screen_shows(bench.host_, id, "catching"));
  REQUIRE(bench.host_.kill(id, session::stop_signal::interrupt).has_value());
  CHECK(screen_shows(bench.host_, id, "signal:SIGINT"));
  CHECK(exit_of(bench.host_, id).code_ == 0);
  CHECK(count_of(events_of(bench.host_, id), session::event_kind::input) == 1);
}

TEST_CASE("terminate and kill end a program with the signal", "[local]") {
  auto bench  = ::bench{};
  auto polite = bench.start_probe({"hold"});
  auto rude   = bench.start_probe({"hold"});
  REQUIRE(screen_shows(bench.host_, polite, "holding"));
  REQUIRE(screen_shows(bench.host_, rude, "holding"));
  REQUIRE(bench.host_.kill(polite, session::stop_signal::terminate).has_value());
  REQUIRE(bench.host_.kill(rude, session::stop_signal::kill).has_value());
  CHECK(exit_of(bench.host_, polite).signal_ == SIGTERM);
  CHECK(exit_of(bench.host_, rude).signal_ == SIGKILL);
  CHECK(has_event(bench.host_, rude, session::event_kind::exited));
  CHECK(events_of(bench.host_, rude).back().data_ == std::format("signal {}", SIGKILL));
  CHECK(bench.host_.kill(polite, session::stop_signal::kill).error().kind_ == session::error_kind::rejected);
}

TEST_CASE("input to a session that ended is refused", "[local]") {
  auto bench = ::bench{};
  auto id    = bench.start_probe({"say", "bye"});
  REQUIRE(has_event(bench.host_, id, session::event_kind::exited));
  CHECK(bench.host_.send_text(id, "x").error().kind_ == session::error_kind::rejected);
  CHECK(bench.host_.prompt(id, "x").error().kind_ == session::error_kind::rejected);
  CHECK(bench.host_.resize(id, {.cols_ = 10, .rows_ = 10}).error().kind_ == session::error_kind::rejected);
}

TEST_CASE("a flood of output is drained and shown", "[local]") {
  auto bench = ::bench{};
  auto id    = bench.start_probe({"flood", "300000", "say", "end"});
  REQUIRE(screen_shows(bench.host_, id, "end"));
  CHECK(exit_of(bench.host_, id).code_ == 0);
  auto const recent = bench.host_.read(id, session::read_source::recent, std::nullopt);
  REQUIRE(recent.has_value());
  CHECK(recent->text_.size() > 24 * 64);
}

TEST_CASE("closing a session kills its program and forgets it", "[local]") {
  auto bench = ::bench{};
  auto id    = bench.start_probe({"hold"});
  REQUIRE(screen_shows(bench.host_, id, "holding"));
  auto const info = bench.host_.list_processes(id);
  REQUIRE(info.has_value());
  REQUIRE(info->shell_pid_.has_value());
  auto const pid = static_cast<int>(*info->shell_pid_);
  REQUIRE(alive(pid));
  REQUIRE(bench.host_.close(id).has_value());
  CHECK_FALSE(alive(pid));
  CHECK(bench.host_.read(id, session::read_source::visible, std::nullopt).error().kind_ == session::error_kind::not_owned);
  CHECK(bench.host_.close(id).error().kind_ == session::error_kind::not_owned);
  CHECK(bench.host_.group_label(bench.group_.group_id_).has_value());
}

TEST_CASE("closing a group closes every session in it, a job in a shell included", "[local]") {
  auto host   = local::local_host{settings()};
  auto opened = host.open_group("g", std::filesystem::temp_directory_path());
  REQUIRE(opened.has_value());
  auto made = host.spawn({.group_id_ = opened->group_id_,
                          .label_    = "A",
                          .cwd_      = {},
                          .command_  = probe({"hold"}),
                          .env_      = {},
                          .size_     = std::nullopt});
  REQUIRE(made.has_value());
  // A job in the first session's interactive shell is in a group of its own, apart from the shell's.
  REQUIRE(host.send_text(opened->session_id_, probe({"pid", "hold"})).has_value());
  std::array<std::string, 1> const enter{"enter"};
  REQUIRE(host.send_keys(opened->session_id_, enter).has_value());
  REQUIRE(screen_shows(host, opened->session_id_, "holding"));
  auto const job = host.list_processes(opened->session_id_);
  REQUIRE(job.has_value());
  REQUIRE_FALSE(job->foreground_.empty());
  auto const job_pid = static_cast<int>(job->foreground_.front().pid_);
  REQUIRE(job_pid != static_cast<int>(*job->shell_pid_));
  auto const program = static_cast<int>(*host.list_processes(made->session_id_).value().shell_pid_);
  REQUIRE(host.close_group(opened->group_id_).has_value());
  CHECK(wait_until([&] { return !alive(job_pid); }));
  CHECK_FALSE(alive(program));
  CHECK(host.read(made->session_id_, session::read_source::visible, std::nullopt).error().kind_ ==
        session::error_kind::not_owned);
}

TEST_CASE("destroying the host kills and reaps what runs", "[local]") {
  auto pid = 0;
  {
    auto bench = ::bench{};
    auto id    = bench.start_probe({"hold"});
    REQUIRE(screen_shows(bench.host_, id, "holding"));
    pid = static_cast<int>(*bench.host_.list_processes(id).value().shell_pid_);
    REQUIRE(alive(pid));
  }
  CHECK_FALSE(alive(pid));
}

TEST_CASE("every operation on a session this host did not start is not_owned", "[local]") {
  auto       host      = local::local_host{settings()};
  auto const not_owned = [](auto const& outcome) {
    return !outcome.has_value() && outcome.error().kind_ == session::error_kind::not_owned;
  };
  std::array<std::string, 1> const keys{"enter"};
  CHECK(not_owned(host.send_text("s-1", "x")));
  CHECK(not_owned(host.send_keys("s-1", keys)));
  CHECK(not_owned(host.prompt("s-1", "x")));
  CHECK(not_owned(host.resize("s-1", {})));
  CHECK(not_owned(host.read("s-1", session::read_source::visible, std::nullopt)));
  CHECK(not_owned(host.take_snapshot("s-1")));
  CHECK(not_owned(host.status("s-1")));
  CHECK(not_owned(host.list_processes("s-1")));
  CHECK(not_owned(host.events("s-1", 0)));
  CHECK(not_owned(host.kill("s-1", session::stop_signal::kill)));
  CHECK(not_owned(host.exit_status_of("s-1")));
  CHECK(not_owned(host.close("s-1")));
  CHECK(not_owned(host.group_label("g-1")));
  CHECK(not_owned(host.close_group("g-1")));
}

TEST_CASE("an empty group records guarded PTY output separately from captured stdout", "[local][recording][policy]") {
  auto const cast = cast_directory{};
  auto       opts = settings();
  opts.shell_     = "/missing-test-shell";
  auto host       = local::local_host{opts};
  auto group      = host.open_empty_group("no shell");
  REQUIRE(group.has_value());
  CHECK(group->tab_id_.empty());
  CHECK(group->session_id_.empty());
  CHECK(host.group_label(group->group_id_).value_or("") == "no shell");

  auto request = session::spawn_request{
      .group_id_       = group->group_id_,
      .label_          = "guarded",
      .cwd_            = {},
      .command_        = {},
      .env_            = {},
      .size_           = {},
      .recording_path_ = cast.path(),
      .argv_ = {IMPULSOR_SESSION_PROBE, "say", "private stdout", "err", "private echo", "err", "visible diagnostic", "exit", "0"},
      .stdout_limit_     = 1024,
      .recording_policy_ = session::recording_policy{.max_bytes_ = 8192, .keep_output_ = true, .redact_ = {"private echo"}}};
  auto started = host.spawn(request);
  REQUIRE(started.has_value());
  CHECK(exit_of(host, started->session_id_).code_ == 0);
  REQUIRE(host.recording_status(started->session_id_).has_value());
  auto captured = host.take_stdout(started->session_id_);
  REQUIRE(captured.has_value());
  REQUIRE(captured->state_ == session::stdout_state::complete);
  CHECK(captured->bytes_ == "private stdout\n");
  CHECK(screen_of(host, started->session_id_).contains("private echo"));

  auto       file  = std::ifstream{cast.path(), std::ios::binary};
  auto const bytes = std::string(std::istreambuf_iterator<char>{file}, {});
  CHECK_FALSE(bytes.contains("private"));
  auto const replayed = recording::replay(cast.path());
  REQUIRE(replayed.has_value());
  CHECK_FALSE(replayed->text_.contains("private"));
  CHECK(replayed->text_.contains("[redacted]"));
  CHECK(replayed->text_.contains("visible diagnostic"));
  REQUIRE(host.close_group(group->group_id_).has_value());
}

TEST_CASE("automatic terminal query replies can be switched off at spawn", "[local][safety]") {
  auto       bench   = ::bench{};
  auto const command = std::format("stty raw -echo; printf 'ab\\033[6n'; {}", probe({"bytes", "6"}));
  auto       started = bench.host_.spawn({.group_id_         = bench.group_.group_id_,
                                          .label_            = "no terminal replies",
                                          .cwd_              = {},
                                          .command_          = command,
                                          .env_              = {},
                                          .size_             = {},
                                          .terminal_replies_ = false});
  REQUIRE(started.has_value());
  auto const& id = started->session_id_;
  REQUIRE(screen_shows(bench.host_, id, "raw"));
  REQUIRE(has_event(bench.host_, id, session::event_kind::idle));
  CHECK_FALSE(screen_of(bench.host_, id).contains("bytes:"));
  CHECK(count_of(events_of(bench.host_, id), session::event_kind::query) == 0);
  REQUIRE(bench.host_.send_text(id, "ABCDEF").has_value());
  REQUIRE(screen_shows(bench.host_, id, "bytes:414243444546"));
  CHECK(exit_of(bench.host_, id).code_ == 0);
}
