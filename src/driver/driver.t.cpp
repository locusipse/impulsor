// The terminal and host work of the impulsor activities on the fake backend and the redacted T-071 rollouts
// (src/host/codex/testdata), grown line by line in a temporary sessions folder as Codex writes them. Each case names the
// requirement it guards. Operations are driven round by round with a manual clock. Nothing here names the engine.
#include <catch2/catch_test_macros.hpp>
#include <glaze/json.hpp>

import impulsor.driver;
import impulsor.backend;
import impulsor.host.claude;
import impulsor.host.codex;
import impulsor.host.machine;
import impulsor.session;
import std;

namespace {

namespace driver  = impulsor::driver;
namespace backend = impulsor::backend;
namespace session = impulsor::session;
namespace codex   = impulsor::host::codex;

using node        = glz::generic;
using clock_point = std::chrono::system_clock::time_point;

auto const fixtures       = std::filesystem::path{IMPULSOR_CODEX_TESTDATA} / "sessions";
auto const installed_root = std::string{"plugins/cache/planar/"};
auto const fixture_dir    = std::string{"/FIXTURE"};

// rerun 3 chat B: its first turn (B1) is pre-yield; its opening context doesn't list the installed root.
constexpr auto rerun3_b       = std::string_view{"01a2295e-f25d-7ea3-9bfe-a649bcff0196"};
constexpr auto rerun3_b_first = std::string_view{"01a2295f-214a-7300-9240-dd105d179bb5"};
// run 1 chat B: its opening context lists the installed root (finding 19).
constexpr auto run1_b = std::string_view{"01a22851-e500-7602-b6f6-6daf8829db47"};

auto at(std::string_view text) -> clock_point {
  auto const parsed = codex::parse_time(text);
  REQUIRE(parsed.has_value());
  return std::chrono::time_point_cast<clock_point::duration>(*parsed);
}

auto epoch_ms(clock_point when) -> std::int64_t {
  return std::chrono::duration_cast<std::chrono::milliseconds>(when.time_since_epoch()).count();
}

auto read_text(std::filesystem::path const& path) -> std::string {
  auto file = std::ifstream(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

// A sessions folder under the temporary directory, removed afterwards. Fixture rollouts are copied in whole or
// written a few lines at a time.
class sessions_folder {
  static inline auto    next_folder = std::atomic_uint64_t{};
  std::filesystem::path _root;

  static auto fixture(std::string_view thread_id) -> std::filesystem::path {
    for (auto const& entry : std::filesystem::recursive_directory_iterator(fixtures)) {
      if (entry.path().filename().string().ends_with(std::format("-{}.jsonl", thread_id))) {
        return entry.path();
      }
    }
    FAIL("no fixture for " << thread_id);
    return {};
  }

public:
  sessions_folder()
      : _root(std::filesystem::temp_directory_path() / std::format("impulsor-driver-{}-{}",
                                                                   std::chrono::steady_clock::now().time_since_epoch().count(),
                                                                   next_folder.fetch_add(1))) {
    std::filesystem::create_directories(_root);
  }
  ~sessions_folder() {
    auto error = std::error_code{};
    std::filesystem::remove_all(_root, error);
  }
  sessions_folder(sessions_folder const&)                    = delete;
  auto operator=(sessions_folder const&) -> sessions_folder& = delete;
  sessions_folder(sessions_folder&&)                         = delete;
  auto operator=(sessions_folder&&) -> sessions_folder&      = delete;

  [[nodiscard]] auto root() const -> std::filesystem::path const& {
    return _root;
  }

  // Copies every fixture rollout except @p thread_id's, so its children are there.
  auto copy_others(std::string_view thread_id) -> void {
    for (auto const& entry : std::filesystem::recursive_directory_iterator(fixtures)) {
      auto const name = entry.path().filename().string();
      if (entry.is_regular_file() && name.ends_with(".jsonl") && !name.contains(thread_id)) {
        auto const target = _root / std::filesystem::relative(entry.path(), fixtures);
        std::filesystem::create_directories(target.parent_path());
        std::filesystem::copy_file(entry.path(), target, std::filesystem::copy_options::overwrite_existing);
      }
    }
  }

  // Writes @p thread_id's fixture up to and including line @p lines, as Codex would have by then.
  auto write_lines(std::string_view thread_id, std::size_t lines) -> void {
    auto const source = fixture(thread_id);
    auto const text   = read_text(source);
    auto       cut    = std::size_t{};
    for (auto count = std::size_t{}; count < lines && cut < text.size(); ++count) {
      auto const newline = text.find('\n', cut);
      cut                = newline == std::string::npos ? text.size() : newline + 1;
    }
    auto const target = _root / std::filesystem::relative(source, fixtures);
    std::filesystem::create_directories(target.parent_path());
    auto file = std::ofstream(target, std::ios::binary | std::ios::trunc);
    file << text.substr(0, cut);
  }

  // Writes a synthetic rollout for @p thread_id.
  auto write_synthetic(std::string_view thread_id, std::string_view text) -> void {
    auto const folder = _root / "2026" / "11" / "29";
    std::filesystem::create_directories(folder);
    auto file = std::ofstream(folder / std::format("rollout-2026-11-29T05-00-00-{}.jsonl", thread_id),
                              std::ios::binary | std::ios::trunc);
    file << text;
  }
};

// One chat on the fake backend, behind the guard, with services over a sessions folder and a manual clock.
struct stage {
  sessions_folder        folder_;
  backend::fake          fake_;
  backend::owned         guard_{fake_};
  session::terminal_host adapter_{guard_};
  codex::session_index   sessions_{folder_.root(), std::nullopt};
  clock_point            now_{};
  driver::services       services_;
  std::string            pane_;

  explicit stage(clock_point start) : now_(start) {
    services_.terminal_ = &adapter_;
    services_.sessions_ = &sessions_;
    services_.now_      = [this] { return now_; };
    auto const ws       = guard_.create_workspace("impulsor-test", fixture_dir);
    REQUIRE(ws.has_value());
    pane_ = ws->pane_id_;
  }

  auto start(driver::kind which, std::string input, driver::evidence_hooks hooks = {}) -> std::unique_ptr<driver::operation> {
    return driver::start(which, driver::request{.run_id_ = "run-1", .command_key_ = "A1", .input_json_ = std::move(input)},
                         services_, std::move(hooks));
  }

  // Advances @p operation until it finishes, moving the clock by each requested delay and calling @p between after
  // each round. Gives up after @p rounds.
  auto drive(driver::operation& operation, std::function<void(std::size_t)> const& between = {}, std::size_t rounds = 20'000)
      -> driver::result {
    for (auto round = std::size_t{}; round < rounds; ++round) {
      auto next = operation.advance();
      if (next.done_) {
        return std::move(*next.done_);
      }
      now_ += next.wait_;
      if (between) {
        between(round);
      }
    }
    FAIL("the operation didn't finish in " << rounds << " rounds");
    return {};
  }

  [[nodiscard]] auto called(std::string_view prefix) const -> bool {
    return std::ranges::any_of(fake_.calls(), [&](auto const& call) { return call.starts_with(prefix); });
  }

  [[nodiscard]] auto count(std::string_view prefix) const -> std::size_t {
    return static_cast<std::size_t>(
        std::ranges::count_if(fake_.calls(), [&](auto const& call) { return call.starts_with(prefix); }));
  }
};

auto member(node const& value, std::string_view path) -> node const* {
  auto const* at = &value;
  for (auto const part : std::views::split(path, '.')) {
    if (!at->is_object()) {
      return nullptr;
    }
    auto const& members = at->get_object();
    auto const  found   = members.find(std::string_view(part.begin(), part.end()));
    if (found == members.end()) {
      return nullptr;
    }
    at = &found->second;
  }
  return at;
}

auto text(node const& value, std::string_view path) -> std::string {
  auto const* found = member(value, path);
  return found != nullptr && found->is_string() ? found->get_string() : std::string{"<absent>"};
}

auto number(node const& value, std::string_view path) -> std::optional<double> {
  auto const* found = member(value, path);
  return found != nullptr && found->is_number() ? std::optional{found->get_number()} : std::nullopt;
}

auto flag(node const& value, std::string_view path) -> std::optional<bool> {
  auto const* found = member(value, path);
  return found != nullptr && found->is_boolean() ? std::optional{found->get_boolean()} : std::nullopt;
}

auto size_of(node const& value, std::string_view path) -> std::size_t {
  auto const* found = member(value, path);
  return found != nullptr && found->is_array() ? found->get_array().size() : 0U;
}

auto parsed(driver::result const& result) -> node {
  INFO(result.error_message_);
  REQUIRE(result.status_ == driver::result_status::succeeded);
  REQUIRE(result.result_json_.has_value());
  auto value = node{};
  REQUIRE_FALSE(glz::read_json(value, *result.result_json_));
  return value;
}

auto status_screen(std::string_view session) -> std::string {
  return std::format(R"(› /status

╭──────────────────────────────────────────────────╮
│  >_ OpenAI Codex (v0.172.0)                      │
│                                                  │
│  Server:       Local background server           │
│  Model:        gpt-5.5 (reasoning high)          │
│  Directory:    {}                          │
│  Permissions:  Workspace (Ask for approval)      │
│  Account:      someone@example.com (Pro)         │
│  Session:      {}                                │
╰──────────────────────────────────────────────────╯
)",
                     fixture_dir, session);
}

auto launch_input() -> std::string {
  return std::format(R"({{"label":"A","cwd":"{}","command":"codex -s workspace-write -a on-request"}})", fixture_dir);
}

// A UUIDv7 thread ID created at @p when.
auto thread_created_at(clock_point when) -> std::string {
  auto const ms = static_cast<std::uint64_t>(epoch_ms(when));
  return std::format("{:08x}-{:04x}-7000-8000-000000000001", ms >> 16U, ms & 0xffffU);
}

} // namespace

// ---- Pure parts --------------------------------------------------------------------------------------------------

TEST_CASE("overlay texts are matched exactly", "[activities][overlay]") {
  CHECK(driver::find_overlay("  Would you like to run the following command?\n  › 1. Yes, just this once") ==
        "Would you like to run the following command?");
  CHECK(driver::find_overlay("Yes, and don't ask again for this command") == "Yes, and don't ask again for");
  CHECK_FALSE(driver::find_overlay("would you like to run the following command?").has_value());
  CHECK_FALSE(driver::find_overlay("The prompt says: Trust this folder?").has_value());
  CHECK_FALSE(driver::find_overlay("Use the Trust and continue option.").has_value());
  CHECK_FALSE(driver::find_overlay("› ").has_value());
}

TEST_CASE("the /status screen gives the session and the precheck lines, never the account", "[activities][status]") {
  auto const session = std::string{"01a22851-e500-7602-b6f6-6daf8829db47"};
  auto const shown   = driver::parse_status_screen(std::format("old\n{}", status_screen(session)), fixture_dir,
                                                   "Local background server", "Workspace (Ask for approval)");
  CHECK(shown.found_);
  CHECK(shown.server_);
  CHECK(shown.directory_);
  CHECK(shown.permissions_);
  CHECK(shown.session_ == session);
  CHECK(shown.lines_.size() == 5U);
  CHECK(std::ranges::none_of(shown.lines_, [](auto const& line) { return line.contains("Account") || line.contains("@"); }));

  CHECK_FALSE(driver::parse_status_screen("› /status\n", fixture_dir, "Local background server", "x").found_);
  auto const other = driver::parse_status_screen(status_screen(session), "/elsewhere", "Remote server", "Full access");
  CHECK_FALSE(other.server_);
  CHECK_FALSE(other.directory_);
  CHECK_FALSE(other.permissions_);
}

TEST_CASE("a thread ID's UUIDv7 time is the thread's creation time", "[activities][bind]") {
  // run 1 chat B: session_meta.payload.timestamp is 17:19:45.410Z; the ID carries 17:19:45.408Z.
  CHECK(driver::uuid_v7_time(run1_b) == at("2026-11-29T17:19:45.408Z"));
  CHECK_FALSE(driver::uuid_v7_time("01a22851-e500-4602-b6f6-6daf8829db47").has_value()); // version 4
  CHECK_FALSE(driver::uuid_v7_time("not-a-uuid").has_value());
  CHECK(driver::uuid_v7_time(thread_created_at(at("2026-11-29T10:00:01.500Z"))) == at("2026-11-29T10:00:01.500Z"));
}

// ---- impulsor.capture ------------------------------------------------------------------------------------------

TEST_CASE("capture reads the screen, status and processes of an owned pane, and refuses another", "[activities][capture]") {
  auto bench = stage(at("2026-11-29T10:00:00.000Z"));
  bench.fake_.script_agent(bench.pane_, "codex", {backend::agent_status::done});
  bench.fake_.script_screens(bench.pane_, backend::read_source::visible, {"the screen"});
  bench.fake_.script_processes(backend::processes{
      .pane_id_    = bench.pane_,
      .shell_pid_  = 100,
      .foreground_ = {backend::process{.pid_ = 7, .name_ = "codex", .argv_ = {"codex"}, .cwd_ = fixture_dir}}});
  auto const result = parsed(bench.drive(*bench.start(driver::kind::capture, std::format(R"({{"pane_id":"{}"}})", bench.pane_))));
  CHECK(text(result, "outcome") == "ok");
  CHECK(text(result, "status") == "done");
  CHECK(text(result, "screen") == "the screen");
  CHECK(text(result, "screen_sha256").size() == 64U);
  CHECK(size_of(result, "foreground") == 1U);

  auto const foreign = bench.fake_.create_tab("w9", "t071-A", fixture_dir);
  REQUIRE(foreign.has_value());
  auto const refused =
      parsed(bench.drive(*bench.start(driver::kind::capture, std::format(R"({{"pane_id":"{}"}})", foreign->pane_id_))));
  CHECK(text(refused, "outcome") == "driver_error");
  CHECK(text(refused, "reason").contains("not_owned"));
}

// A supervisor reads a chat's screen between its own turns: whether the chat waits at its input box, and whether a
// prompt is showing, which it reports and never answers.
TEST_CASE("capture says whether a Claude chat waits at its input box, and reports a showing prompt without answering",
          "[activities][capture]") {
  auto bench = stage(at("2026-12-03T10:00:00.000Z"));
  bench.fake_.script_agent(bench.pane_, "claude", {backend::agent_status::idle});
  bench.fake_.script_screens(bench.pane_, backend::read_source::visible, {"──────\n❯ \n──────\n"});
  bench.fake_.script_processes(backend::processes{.pane_id_ = bench.pane_, .shell_pid_ = 100, .foreground_ = {}});
  auto const idle = parsed(bench.drive(*bench.start(driver::kind::capture, std::format(R"({{"pane_id":"{}"}})", bench.pane_))));
  CHECK(text(idle, "outcome") == "ok");
  CHECK(flag(idle, "input_ready") == true);
  CHECK(member(idle, "blocked") == nullptr);

  auto other = stage(at("2026-12-03T10:00:00.000Z"));
  other.fake_.script_processes(backend::processes{.pane_id_ = other.pane_, .shell_pid_ = 100, .foreground_ = {}});
  other.fake_.script_agent(other.pane_, "claude", {backend::agent_status::blocked});
  other.fake_.script_screens(other.pane_, backend::read_source::visible,
                             {"Bash command\n  rm -rf build\nDo you want to proceed?\n❯ 1. Yes\n  2. No\n"});
  auto const asked = parsed(other.drive(*other.start(driver::kind::capture, std::format(R"({{"pane_id":"{}"}})", other.pane_))));
  CHECK(text(asked, "outcome") == "ok"); // an observation, not a stop: the caller decides
  CHECK(flag(asked, "input_ready") == false);
  CHECK(text(asked, "blocked.signal") == "status");
  CHECK(text(asked, "blocked.screen").contains("Do you want to proceed?"));
  CHECK_FALSE(other.called("send_text"));
  CHECK_FALSE(other.called("send_keys"));
}

// ---- impulsor.launch -----------------------------------------------------------------------------------------------

namespace {

// Scripts a chat that becomes ready after two `working` checks, one codex process in the fixture, and a /status
// screen with a thread created a second after launch.
auto script_ready_chat(stage& bench, std::string_view pane, std::string_view thread) -> void {
  bench.fake_.script_agent(pane, "codex",
                           {backend::agent_status::unknown, backend::agent_status::working, backend::agent_status::idle});
  bench.fake_.script_screens(pane, backend::read_source::visible, {"› "});
  bench.fake_.script_screens(pane, backend::read_source::recent, {status_screen(thread)});
  bench.fake_.script_processes(
      backend::processes{.pane_id_    = std::string(pane),
                         .shell_pid_  = 100,
                         .foreground_ = {backend::process{.pid_  = 4242,
                                                          .name_ = "codex",
                                                          .argv_ = {"codex", "-s", "workspace-write", "-a", "on-request"},
                                                          .cwd_  = fixture_dir}}});
}

} // namespace

TEST_CASE("launch opens a tab in the run's workspace, waits for ready, prechecks /status and binds the thread",
          "[activities][launch]") {
  auto       bench  = stage(at("2026-11-29T10:00:00.000Z"));
  auto const thread = thread_created_at(at("2026-11-29T10:00:01.000Z"));
  // The run's workspace is w2 (the bench's own is w1); the chat's tab and pane are t3 and p3.
  script_ready_chat(bench, "p3", thread);
  auto const result = parsed(bench.drive(*bench.start(driver::kind::launch, launch_input())));
  INFO(glz::write_json(result).value_or(""));
  CHECK(text(result, "outcome") == "ok");
  CHECK(text(result, "workspace_id") == "w2");
  CHECK(text(result, "pane_id") == "p3");
  CHECK(text(result, "thread_id") == thread);
  CHECK(number(result, "pid") == 4242.0);
  CHECK(flag(result, "precheck.server") == true);
  CHECK(flag(result, "precheck.permissions") == true);
  CHECK(flag(result, "precheck.cwd") == true);
  CHECK(flag(result, "precheck.thread_time") == true);
  CHECK(size_of(result, "precheck.lines") == 5U);
  CHECK_FALSE(glz::write_json(result).value_or("").contains("Account"));
  CHECK(text(result, "backend.name") == "herdr");
  CHECK(bench.called("create_workspace impulsor-run-1"));
  CHECK(bench.called("create_tab w2 A /FIXTURE"));
  CHECK(bench.called("run p3 codex -s workspace-write -a on-request"));
  CHECK(bench.called("send_text p3 /status"));
  CHECK(bench.called("send_keys p3 enter"));
  CHECK(bench.services_.workspaces_.at("run-1") == "w2");

  // A second chat of the same run gets a tab in the same workspace.
  script_ready_chat(bench, "p4", thread_created_at(bench.now_ + std::chrono::seconds{1}));
  auto const second = parsed(bench.drive(*bench.start(driver::kind::launch, launch_input())));
  CHECK(text(second, "outcome") == "ok");
  CHECK(text(second, "workspace_id") == "w2");
  CHECK(bench.count("create_workspace") == 2U); // the bench's and the run's
}

TEST_CASE("Codex tabbed status binds from Configuration and Session after opening and closing the modal",
          "[activities][launch][status]") {
  auto       bench  = stage(at("2026-11-29T10:00:00.000Z"));
  auto const thread = thread_created_at(at("2026-11-29T10:00:01.000Z"));
  script_ready_chat(bench, "p3", "not-a-session");
  auto const modal = [](std::string_view body) {
    return std::format(R"(  >_ Session status                                                     v0.174.0

   Overview   Configuration   Session

{}

  ←/→ tabs · ↑/↓/j/k select · c copy all · u usage settings · esc close

)",
                       body);
  };
  auto const configuration = std::format(R"(  Model:               GPT-5.5
  Model provider:      openai
  Directory:           {}
  Permissions:         Workspace (Ask for approval)
  Server:              Local background server)",
                                         fixture_dir);
  auto const session       = std::format(R"(  Account:             person@example.invalid
  Thread name:         Status test
  Collaboration mode:  Default
  Session:             {})",
                                         thread);
  auto const overview      = modal("  Model:               GPT-5.5");
  auto const composer      = "› Ask Codex to do anything\n\n  GPT-5.5 default · /FIXTURE\n  ? for shortcuts\n";
  auto const sent_commands = [&] {
    return bench.fake_.calls() | std::views::filter([](std::string const& call) {
             return call.starts_with("send_text ") || call.starts_with("send_keys ");
           });
  };
  auto const drive = [&] { return parsed(bench.drive(*bench.start(driver::kind::launch, launch_input()))); };

  SECTION("binds only from the two checked tabs") {
    bench.fake_.script_screens("p3", backend::read_source::visible,
                               {"› ", "› ", "› ", "› ", overview, modal(configuration), modal(session), composer});
    auto const result = drive();
    CHECK(text(result, "outcome") == "ok");
    CHECK(text(result, "thread_id") == thread);
    CHECK(flag(result, "precheck.server") == true);
    CHECK(flag(result, "precheck.directory") == true);
    CHECK(flag(result, "precheck.permissions") == true);
    CHECK(flag(result, "precheck.cwd") == true);
    CHECK(flag(result, "precheck.one_process") == true);
    CHECK(flag(result, "precheck.thread_time") == true);
    CHECK_FALSE(glz::write_json(result).value_or("").contains("person@example.invalid"));
    CHECK(std::ranges::equal(sent_commands(),
                             std::array<std::string_view, 5>{"send_text p3 /status", "send_keys p3 enter", "send_keys p3 right",
                                                             "send_keys p3 right", "send_keys p3 esc"}));
  }

  SECTION("still requires the expected server") {
    auto       different = configuration;
    auto const at        = different.find("Local background server");
    REQUIRE(at != std::string::npos);
    different.replace(at, std::string_view{"Local background server"}.size(), "Remote server");
    bench.fake_.script_screens("p3", backend::read_source::visible,
                               {"› ", "› ", "› ", "› ", overview, modal(different), modal(session), composer});
    auto const result = drive();
    CHECK(text(result, "outcome") == "needs_session");
    CHECK(flag(result, "precheck.server") == false);
    CHECK(text(result, "reason").contains("precheck failed: server"));
    CHECK_FALSE(glz::write_json(result).value_or("").contains("person@example.invalid"));
  }

  SECTION("an approval before Escape stops without capturing the account") {
    auto blocked = modal(session) + "\nWould you like to run the following command?";
    bench.fake_.script_screens("p3", backend::read_source::visible,
                               {"› ", "› ", "› ", "› ", overview, modal(configuration), std::move(blocked)});
    auto const result = drive();
    CHECK(text(result, "outcome") == "blocked");
    CHECK(text(result, "blocked.signal") == "overlay");
    CHECK(text(result, "blocked.matched") == "Would you like to run the following command?");
    CHECK_FALSE(glz::write_json(result).value_or("").contains("person@example.invalid"));
    CHECK(std::ranges::equal(sent_commands(), std::array<std::string_view, 4>{"send_text p3 /status", "send_keys p3 enter",
                                                                              "send_keys p3 right", "send_keys p3 right"}));
  }

  SECTION("an approval in the first cropped status frame omits account data") {
    auto blocked = session + "\nWould you like to run the following command?";
    bench.fake_.script_screens("p3", backend::read_source::visible, {"› ", "› ", "› ", "› ", std::move(blocked)});
    auto const result = drive();
    CHECK(text(result, "outcome") == "blocked");
    CHECK(text(result, "blocked.signal") == "overlay");
    CHECK(text(result, "blocked.matched") == "Would you like to run the following command?");
    CHECK_FALSE(glz::write_json(result).value_or("").contains("person@example.invalid"));
    CHECK(std::ranges::equal(sent_commands(), std::array<std::string_view, 2>{"send_text p3 /status", "send_keys p3 enter"}));
  }

  SECTION("a cropped Session tab after Escape is not the composer") {
    auto const cropped = "› " + session;
    bench.fake_.script_screens("p3", backend::read_source::visible,
                               {"› ", "› ", "› ", "› ", overview, modal(configuration), modal(session), cropped});
    auto bound                 = false;
    bench.services_.bind_chat_ = [&](driver::launched_chat const&) -> std::expected<void, std::string> {
      bound = true;
      return {};
    };
    auto const result = drive();
    CHECK(text(result, "outcome") == "needs_session");
    CHECK(text(result, "reason").contains("cannot confirm the Codex composer"));
    CHECK_FALSE(bound);
    CHECK_FALSE(glz::write_json(result).value_or("").contains("person@example.invalid"));
    CHECK(std::ranges::equal(sent_commands(),
                             std::array<std::string_view, 5>{"send_text p3 /status", "send_keys p3 enter", "send_keys p3 right",
                                                             "send_keys p3 right", "send_keys p3 esc"}));
  }

  SECTION("a cropped modal visible before submission receives no Enter") {
    bench.fake_.script_screens("p3", backend::read_source::visible,
                               {"› ", "› ", "› ", "   Overview   Configuration   Session\n"});
    auto const result = drive();
    CHECK(text(result, "outcome") == "needs_session");
    CHECK(std::ranges::equal(sent_commands(), std::array<std::string_view, 1>{"send_text p3 /status"}));
  }

  SECTION("scrollback alone cannot authorize modal keys") {
    bench.fake_.script_screens("p3", backend::read_source::recent, {overview, modal(configuration), modal(session)});
    auto const result = drive();
    CHECK(text(result, "outcome") == "needs_session");
    CHECK_FALSE(bench.called("send_keys p3 right"));
    CHECK_FALSE(bench.called("send_keys p3 esc"));
  }
}

TEST_CASE("an approval at launch stops with blocked and types nothing (R7)", "[activities][launch][blocked]") {
  auto bench = stage(at("2026-11-29T10:00:00.000Z"));
  script_ready_chat(bench, "p3", thread_created_at(at("2026-11-29T10:00:01.000Z")));
  bench.fake_.script_screens("p3", backend::read_source::visible,
                             {"› ", "Would you like to run the following command?\n› 1. Yes, just this once"});
  auto const result = parsed(bench.drive(*bench.start(driver::kind::launch, launch_input())));
  CHECK(text(result, "outcome") == "blocked");
  CHECK(text(result, "blocked.evidence") == "screen");
  CHECK(text(result, "blocked.signal") == "overlay");
  CHECK(text(result, "capture").contains("Would you like"));
  CHECK_FALSE(bench.called("send_text"));
  CHECK_FALSE(bench.called("send_keys"));
}

TEST_CASE("a Codex folder-trust dialog blocks launch before the status command", "[activities][launch][blocked]") {
  auto bench = stage(at("2026-12-03T10:00:00.000Z"));
  script_ready_chat(bench, "p3", "x");
  // The local host can report idle while the Codex 0.174.0 startup prompt waits for a person.
  bench.fake_.script_agent("p3", "codex", {backend::agent_status::idle});
  bench.fake_.script_screens("p3", backend::read_source::visible, {R"(Folder access
/FIXTURE

Trust this folder? Codex can read, edit, and run files here.
Continue only if you trust these files.

› 1. Trust and continue
  2. Quit

enter continue · esc back
)"});
  auto const result = parsed(bench.drive(*bench.start(driver::kind::launch, launch_input())));
  CHECK(text(result, "outcome") == "blocked");
  CHECK(text(result, "blocked.signal") == "overlay");
  CHECK(text(result, "blocked.matched") == "Trust this folder?");
  CHECK(number(result, "precheck.status_reads") == 0.0);
  CHECK_FALSE(bench.called("send_text"));
  CHECK_FALSE(bench.called("send_keys"));
}

// Claude Code 2.1.335 asks whether to trust a folder it hasn't been told to trust ("Yes, I trust this folder" /
// "No, exit"). A launch never accepts it: it stops with blocked and types nothing.
TEST_CASE("a Claude Code trust dialog at launch stops with blocked and types nothing", "[activities][launch][blocked]") {
  auto bench                           = stage(at("2026-12-03T10:00:00.000Z"));
  bench.services_.claude_dir_          = bench.folder_.root() / "claude";
  bench.services_.claude_hook_command_ = "'/opt/impulsor' claude-hook";
  bench.fake_.script_agent("p3", "claude", {backend::agent_status::idle});
  bench.fake_.script_screens("p3", backend::read_source::visible,
                             {"Accessing workspace:\n/FIXTURE\n\n❯ 1. Yes, I trust this folder\n  2. No, exit\n"});
  auto const input  = std::format(R"({{"label":"A","cwd":"{}","command":"claude","agent":"claude"}})", fixture_dir);
  auto const result = parsed(bench.drive(*bench.start(driver::kind::launch, input)));
  CHECK(text(result, "outcome") == "blocked");
  CHECK(text(result, "blocked.signal") == "overlay");
  CHECK(text(result, "blocked.matched") == "Yes, I trust this folder");
  CHECK_FALSE(bench.called("send_text"));
  CHECK_FALSE(bench.called("send_keys"));
}

TEST_CASE("a chat that isn't ready in time is a driver error", "[activities][launch]") {
  auto bench = stage(at("2026-11-29T10:00:00.000Z"));
  bench.fake_.script_agent("p3", "codex", {backend::agent_status::working});
  auto const result = parsed(bench.drive(*bench.start(driver::kind::launch, launch_input())));
  CHECK(text(result, "outcome") == "driver_error");
  CHECK(text(result, "reason").contains("not ready in 60 s"));
  CHECK(bench.now_ - at("2026-11-29T10:00:00.000Z") >= std::chrono::seconds{60});
}

TEST_CASE("a /status read that never shows a session is retried, then fails the precheck (R2)", "[activities][launch]") {
  auto bench = stage(at("2026-11-29T10:00:00.000Z"));
  script_ready_chat(bench, "p3", "x");
  bench.fake_.script_screens("p3", backend::read_source::recent, {"› /status\n(loading)"});
  auto const result = parsed(bench.drive(*bench.start(driver::kind::launch, launch_input())));
  CHECK(text(result, "outcome") == "needs_session");
  CHECK(number(result, "precheck.status_reads") == 3.0);
  CHECK(bench.count("send_text p3 /status") == 3U);
  CHECK_FALSE(member(result, "thread_id"));
}

TEST_CASE("a thread created outside launch and ready, or a wrong cwd, fails the precheck (R2)", "[activities][launch]") {
  auto bench = stage(at("2026-11-29T10:00:00.000Z"));
  // A thread an hour old: another chat's.
  script_ready_chat(bench, "p3", thread_created_at(at("2026-11-29T09:00:00.000Z")));
  bench.fake_.script_processes(
      backend::processes{.pane_id_    = "p3",
                         .shell_pid_  = 100,
                         .foreground_ = {backend::process{.pid_ = 1, .name_ = "codex", .argv_ = {}, .cwd_ = "/elsewhere"}}});
  auto const result = parsed(bench.drive(*bench.start(driver::kind::launch, launch_input())));
  CHECK(text(result, "outcome") == "needs_session");
  CHECK(text(result, "reason").contains("process cwd"));
  CHECK(text(result, "reason").contains("thread creation time"));
}

// The launch input with the R13 and R21 prechecks a scenario's configuration turns on.
auto launch_with(std::string_view extra) -> std::string {
  auto input = launch_input();
  input.pop_back();
  return std::format("{},{}}}", input, extra);
}

TEST_CASE("an agent no run registered working in the fixture stops the launch before anything opens (R13)",
          "[activities][launch][process]") {
  auto bench = stage(at("2026-11-29T10:00:00.000Z"));
  script_ready_chat(bench, "p3", thread_created_at(at("2026-11-29T10:00:01.000Z")));
  auto registered = std::vector<driver::launched_chat>{};
  auto table      = std::vector<impulsor::host::machine::process>{
      {.pid_ = 900, .ppid_ = 1, .argv_ = {"/opt/bin/codex", "exec"}, .cwd_ = std::filesystem::path{"/FIXTURE/home"}},
      {.pid_ = 901, .ppid_ = 1, .argv_ = {"codex"}, .cwd_ = std::filesystem::path{"/elsewhere"}},     // not in the fixture
      {.pid_ = 902, .ppid_ = 1, .argv_ = {"claude"}, .cwd_ = std::filesystem::path{"/FIXTURE"}},      // another agent
      {.pid_ = 903, .ppid_ = 1, .argv_ = {"codex"}, .cwd_ = std::filesystem::path{"/FIXTURE-other"}}, // only a prefix
  };
  bench.services_.processes_ = [&table] {
    return std::expected<std::vector<impulsor::host::machine::process>, std::string>(table);
  };
  bench.services_.all_registered_chats_ = [&registered] {
    return std::expected<std::vector<driver::launched_chat>, std::string>(registered);
  };
  auto const stray = parsed(bench.drive(*bench.start(driver::kind::launch, launch_with(R"("only_registered":true)"))));
  INFO(glz::write_json(stray).value_or(""));
  CHECK(text(stray, "outcome") == "needs_session");
  CHECK(text(stray, "reason").contains("pid 900"));
  CHECK(size_of(stray, "precheck.strays") == 1U);
  CHECK(size_of(stray, "precheck.fixture_agents") == 1U);
  CHECK(bench.count("create_workspace") == 1U); // only the bench's own: nothing was opened

  // A completed run's chat that is still running is registered, so it doesn't stop a later launch.
  registered.push_back(driver::launched_chat{
      .run_id_ = "probe", .chat_ = "probe", .workspace_id_ = "w9", .pane_id_ = "p9", .pid_ = 900, .launched_at_ = {}});
  auto const ok = parsed(bench.drive(*bench.start(driver::kind::launch, launch_with(R"("only_registered":true)"))));
  CHECK(text(ok, "outcome") == "ok");
  CHECK(size_of(ok, "precheck.registered") == 1U);
  CHECK(size_of(ok, "precheck.strays") == 0U);
}

TEST_CASE("an agent with child processes once ready stops the launch before /status is typed", "[activities][launch][process]") {
  auto bench = stage(at("2026-11-29T10:00:00.000Z"));
  script_ready_chat(bench, "p3", thread_created_at(at("2026-11-29T10:00:01.000Z")));
  auto table = std::vector<impulsor::host::machine::process>{
      {.pid_ = 4242, .ppid_ = 100, .argv_ = {"codex"}, .cwd_ = std::filesystem::path{"/FIXTURE"}},
      {.pid_ = 5000, .ppid_ = 4242, .argv_ = {"node", "mcp-server.js"}, .cwd_ = std::filesystem::path{"/FIXTURE"}},
  };
  bench.services_.processes_ = [&table] {
    return std::expected<std::vector<impulsor::host::machine::process>, std::string>(table);
  };
  auto const result = parsed(bench.drive(*bench.start(driver::kind::launch, launch_with(R"("no_children":true)"))));
  CHECK(text(result, "outcome") == "needs_session");
  CHECK(text(result, "reason").contains("node mcp-server.js"));
  CHECK(size_of(result, "precheck.children") == 1U);
  CHECK_FALSE(bench.called("send_text p3 /status"));

  table.pop_back();
  script_ready_chat(bench, "p4", thread_created_at(bench.now_ + std::chrono::seconds{1}));
  auto const clean = parsed(bench.drive(*bench.start(driver::kind::launch, launch_with(R"("no_children":true)"))));
  CHECK(text(clean, "outcome") == "ok");
}

TEST_CASE("a plugin the precheck requires off but enabled in Codex's settings stops the launch (R21)",
          "[activities][launch][host_config]") {
  auto       bench  = stage(at("2026-11-29T10:00:00.000Z"));
  auto const config = bench.folder_.root() / "config.toml";
  script_ready_chat(bench, "p3", thread_created_at(at("2026-11-29T10:00:01.000Z")));
  bench.services_.codex_config_ = config;
  std::ofstream(config) << "[plugins.\"planar@planar\"]\nenabled = true\n";
  auto const input   = launch_with(R"("plugins_disabled":["planar@planar","absent@x"])");
  auto const enabled = parsed(bench.drive(*bench.start(driver::kind::launch, input)));
  CHECK(text(enabled, "outcome") == "needs_session");
  CHECK(text(enabled, "reason").contains("plugin planar@planar is enabled"));
  CHECK(flag(enabled, "precheck.plugins.planar@planar") == true);
  CHECK(bench.count("create_workspace") == 1U);

  std::ofstream(config, std::ios::trunc) << "[plugins.\"planar@planar\"]\nenabled = false\n";
  auto const disabled = parsed(bench.drive(*bench.start(driver::kind::launch, input)));
  CHECK(text(disabled, "outcome") == "ok");
  CHECK(flag(disabled, "precheck.plugins.planar@planar") == false);
}

TEST_CASE("two codex processes in the pane are a driver error", "[activities][launch]") {
  auto bench = stage(at("2026-11-29T10:00:00.000Z"));
  script_ready_chat(bench, "p3", thread_created_at(at("2026-11-29T10:00:01.000Z")));
  auto const codex_process = backend::process{.pid_ = 1, .name_ = "codex", .argv_ = {}, .cwd_ = fixture_dir};
  bench.fake_.script_processes(
      backend::processes{.pane_id_ = "p3", .shell_pid_ = 100, .foreground_ = {codex_process, codex_process}});
  auto const result = parsed(bench.drive(*bench.start(driver::kind::launch, launch_input())));
  CHECK(text(result, "outcome") == "driver_error");
  CHECK(text(result, "reason").contains("found 2"));
}

// ---- impulsor.send ---------------------------------------------------------------------------------------------

namespace {

auto first_send(std::string_view pane, std::string_view thread, std::string_view extra = "") -> std::string {
  return std::format(R"({{"pane_id":"{}","thread_id":"{}","text":"Start.","first":true,)"
                     R"("host":{{"source":"vscode","originator":"codex-tui","cli_version":"0.172.0"}}{}}})",
                     pane, thread, extra);
}

// Writes @p lines of @p thread's fixture once the prompt has been sent.
auto after_prompt(stage& bench, std::string_view thread, std::size_t lines) -> std::function<void(std::size_t)> {
  return [&bench, thread = std::string(thread), lines, written = false](std::size_t) mutable {
    if (!written && bench.called("prompt")) {
      bench.folder_.write_lines(thread, lines);
      written = true;
    }
  };
}

} // namespace

TEST_CASE("a first send confirms the turn it opened, the host identity and the opening context (R10, R12, R21)",
          "[activities][send]") {
  // rerun 3 chat B: the rollout appears with the first turn, which started at 22:13:50.043Z.
  auto bench = stage(at("2026-11-29T22:13:49.000Z"));
  bench.folder_.copy_others(rerun3_b);
  bench.fake_.script_agent(bench.pane_, "codex", {backend::agent_status::idle});
  auto const input  = first_send(bench.pane_, rerun3_b, std::format(R"(,"isolation":{{"absent":["{}"]}})", installed_root));
  auto const result = parsed(bench.drive(*bench.start(driver::kind::send, input), after_prompt(bench, rerun3_b, 13)));
  INFO(glz::write_json(result).value_or(""));
  CHECK(text(result, "outcome") == "ok");
  CHECK(text(result, "turn_id") == rerun3_b_first);
  CHECK(text(result, "host_started_at") == "2026-11-29T22:13:50.043Z");
  CHECK(number(result, "sent_at_ms") == static_cast<double>(epoch_ms(at("2026-11-29T22:13:49.000Z"))));
  CHECK(number(result, "margin_ms") == 30'000.0);
  CHECK(text(result, "identity.source") == "vscode");
  CHECK(size_of(result, "identity.mismatched") == 0U);
  CHECK(flag(result, "opening.ready") == true);
  CHECK(flag(result, std::format("opening.found.{}", installed_root)) == false);
  CHECK(bench.count("prompt") == 1U);
}

TEST_CASE("an opening context that lists a forbidden root stops the first send (R21)", "[activities][send][isolation]") {
  auto bench = stage(at("2026-11-29T17:19:55.000Z"));
  bench.fake_.script_agent(bench.pane_, "codex", {backend::agent_status::idle});
  auto const input  = first_send(bench.pane_, run1_b, std::format(R"(,"isolation":{{"absent":["{}"]}})", installed_root));
  auto const result = parsed(bench.drive(*bench.start(driver::kind::send, input), after_prompt(bench, run1_b, 13)));
  CHECK(text(result, "outcome") == "needs_session");
  CHECK(text(result, "reason").contains(installed_root));
  CHECK(text(result, "turn_id") == "01a22852-0f7f-70d2-a5ec-c41422d8e986");
}

TEST_CASE("a host identity other than host.require stops the first send (R12)", "[activities][send][identity]") {
  auto bench = stage(at("2026-11-29T17:19:55.000Z"));
  bench.fake_.script_agent(bench.pane_, "codex", {backend::agent_status::idle});
  auto const input  = std::format(R"({{"pane_id":"{}","thread_id":"{}","text":"Start.","first":true,"host":{{"source":"cli"}}}})",
                                  bench.pane_, run1_b);
  auto const result = parsed(bench.drive(*bench.start(driver::kind::send, input), after_prompt(bench, run1_b, 13)));
  CHECK(text(result, "outcome") == "needs_session");
  CHECK(text(result, "reason") == "host identity mismatch: source");
  CHECK(text(result, "identity.source") == "vscode");
}

TEST_CASE("a prompt the host never shows as a turn is a driver error (R10)", "[activities][send]") {
  auto bench = stage(at("2026-11-29T17:19:55.000Z"));
  bench.fake_.script_agent(bench.pane_, "codex", {backend::agent_status::idle});
  auto const result = parsed(bench.drive(*bench.start(driver::kind::send, first_send(bench.pane_, run1_b))));
  CHECK(text(result, "outcome") == "driver_error");
  CHECK(text(result, "reason") == "no new turn 30 s after sending");
  CHECK(member(result, "sent_at_ms") != nullptr);
  CHECK(bench.count("prompt") == 1U);
}

namespace {

constexpr auto synthetic_thread = std::string_view{"01a22800-0000-7000-8000-000000000042"};

auto synthetic_head() -> std::string {
  return std::format(
      R"({{"timestamp":"2026-11-29T10:00:00.000Z","type":"session_meta","payload":{{"id":"{}","source":"vscode","cli_version":"0.172.0","originator":"codex-tui"}}}}
{{"timestamp":"2026-11-29T10:00:01.000Z","type":"event_msg","payload":{{"type":"task_started","turn_id":"a"}}}}
{{"timestamp":"2026-11-29T10:00:01.100Z","type":"response_item","payload":{{"type":"message","role":"user"}}}}
)",
      synthetic_thread);
}

auto later_send(std::string_view pane, std::string_view extra = "") -> std::string {
  return std::format(R"({{"pane_id":"{}","thread_id":"{}","text":"Continue."{}}})", pane, synthetic_thread, extra);
}

} // namespace

TEST_CASE("a send waits for its window to open, and never sends after it closes (R11)", "[activities][send][window]") {
  auto       bench      = stage(at("2026-11-29T10:00:10.000Z"));
  auto const not_before = at("2026-11-29T10:00:20.000Z");
  auto const deadline   = at("2026-11-29T10:00:40.000Z");
  bench.folder_.write_synthetic(synthetic_thread, synthetic_head());
  bench.fake_.script_agent(bench.pane_, "codex", {backend::agent_status::working});
  auto const window = std::format(R"(,"not_before_ms":{},"deadline_ms":{})", epoch_ms(not_before), epoch_ms(deadline));
  auto       early  = false;
  auto const result = parsed(bench.drive(*bench.start(driver::kind::send, later_send(bench.pane_, window)), [&](std::size_t) {
    early = early || (bench.now_ < not_before && bench.called("prompt"));
  }));
  CHECK_FALSE(early);
  CHECK(text(result, "outcome") == "missed_window");
  CHECK(number(result, "window.not_before_ms") == static_cast<double>(epoch_ms(not_before)));
  CHECK(number(result, "window.deadline_ms") == static_cast<double>(epoch_ms(deadline)));
  CHECK_FALSE(bench.called("prompt"));
  CHECK(member(result, "capture") != nullptr);
}

TEST_CASE("the host's turn end wins over a backend still reporting working, and the disagreement is kept (R11)",
          "[activities][send][window]") {
  // Run 1's B4: herdr said `working` at the host's task_complete. The send still goes inside its window.
  auto bench = stage(at("2026-11-29T10:00:10.000Z"));
  bench.folder_.write_synthetic(
      synthetic_thread,
      synthetic_head() +
          R"({"timestamp":"2026-11-29T10:00:09.000Z","type":"event_msg","payload":{"type":"task_complete","turn_id":"a"}}
)");
  bench.fake_.script_agent(bench.pane_, "codex", {backend::agent_status::working});
  auto const result = parsed(bench.drive(*bench.start(driver::kind::send, later_send(bench.pane_)), [&](std::size_t) {
    if (bench.called("prompt")) {
      bench.folder_.write_synthetic(
          synthetic_thread,
          synthetic_head() +
              R"({"timestamp":"2026-11-29T10:00:09.000Z","type":"event_msg","payload":{"type":"task_complete","turn_id":"a"}}
{"timestamp":"2026-11-29T10:00:10.500Z","type":"event_msg","payload":{"type":"task_started","turn_id":"b"}}
)");
    }
  }));
  CHECK(text(result, "outcome") == "ok");
  CHECK(text(result, "turn_id") == "b");
  CHECK(text(result, "disagreement.backend") == "working");
  CHECK(text(result, "disagreement.host") == "turn ended");
}

TEST_CASE("a message folded into a running turn is steered, not confirmed (R1)", "[activities][send]") {
  auto bench = stage(at("2026-11-29T10:00:10.000Z"));
  bench.folder_.write_synthetic(synthetic_thread, synthetic_head());
  bench.fake_.script_agent(bench.pane_, "codex", {backend::agent_status::done}); // herdr thinks it's idle; the host doesn't
  auto const result = parsed(bench.drive(*bench.start(driver::kind::send, later_send(bench.pane_)), [&](std::size_t) {
    if (bench.called("prompt")) {
      bench.folder_.write_synthetic(
          synthetic_thread,
          synthetic_head() +
              R"({"timestamp":"2026-11-29T10:00:10.200Z","type":"response_item","payload":{"type":"message","role":"user"}}
)");
    }
  }));
  CHECK(text(result, "outcome") == "steered");
}

TEST_CASE("a blocked chat is never sent to (R7)", "[activities][send][blocked]") {
  auto bench = stage(at("2026-11-29T10:00:10.000Z"));
  bench.folder_.write_synthetic(synthetic_thread, synthetic_head());
  bench.fake_.script_agent(bench.pane_, "codex", {backend::agent_status::working, backend::agent_status::blocked});
  auto const result = parsed(bench.drive(*bench.start(driver::kind::send, later_send(bench.pane_))));
  CHECK(text(result, "outcome") == "blocked");
  CHECK(text(result, "blocked.signal") == "status");
  CHECK(text(result, "blocked.evidence") == "screen");
  CHECK_FALSE(bench.called("prompt"));
}

TEST_CASE("a reply quoting overlay text stops with screen evidence and the screen attached (R3)", "[activities][send][blocked]") {
  auto bench = stage(at("2026-11-29T10:00:10.000Z"));
  bench.folder_.write_synthetic(synthetic_thread, synthetic_head());
  bench.fake_.script_agent(bench.pane_, "codex", {backend::agent_status::idle});
  bench.fake_.script_screens(bench.pane_, backend::read_source::visible, {"• The overlay says \"Yes, just this once\".\n› "});
  auto const result = parsed(bench.drive(*bench.start(driver::kind::send, later_send(bench.pane_))));
  CHECK(text(result, "outcome") == "blocked");
  CHECK(text(result, "blocked.evidence") == "screen");
  CHECK(text(result, "blocked.matched") == "Yes, just this once");
  CHECK(text(result, "capture").contains("Yes, just this once"));
  CHECK_FALSE(bench.called("prompt"));
}

TEST_CASE("a question in the host log stops with host evidence (R3)", "[activities][send][blocked]") {
  auto bench = stage(at("2026-11-29T10:00:10.000Z"));
  bench.folder_.write_synthetic(
      synthetic_thread,
      synthetic_head() +
          R"({"timestamp":"2026-11-29T10:00:05.000Z","type":"response_item","payload":{"type":"function_call","name":"request_user_input","call_id":"c1","arguments":"{}"}}
)");
  bench.fake_.script_agent(bench.pane_, "codex", {backend::agent_status::working});
  auto const result = parsed(bench.drive(*bench.start(driver::kind::send, later_send(bench.pane_))));
  CHECK(text(result, "outcome") == "blocked");
  CHECK(text(result, "blocked.evidence") == "host");
  CHECK(text(result, "blocked.signal") == "question");
  CHECK_FALSE(bench.called("prompt"));
}

TEST_CASE("a send records its intent before typing and its outcome after; no intent, no send", "[activities][send][evidence]") {
  auto bench = stage(at("2026-11-29T22:13:49.000Z"));
  bench.folder_.copy_others(rerun3_b);
  bench.fake_.script_agent(bench.pane_, "codex", {backend::agent_status::idle});
  auto log   = std::vector<std::string>{};
  auto hooks = driver::evidence_hooks{
      .intent_ = [&](std::string const& content) -> std::expected<void, std::string> {
        log.push_back(std::format("intent {} prompts={}", content, bench.count("prompt")));
        return {};
      },
      .outcome_ = [&](std::string const& content) -> std::expected<void, std::string> {
        log.push_back(std::format("outcome {}", content));
        return {};
      },
  };
  auto const result = parsed(
      bench.drive(*bench.start(driver::kind::send, first_send(bench.pane_, rerun3_b), hooks), after_prompt(bench, rerun3_b, 13)));
  CHECK(text(result, "outcome") == "ok");
  REQUIRE(log.size() == 2U);
  CHECK(log[0].contains(R"("thread_id":"01a2295e-f25d-7ea3-9bfe-a649bcff0196")"));
  CHECK(log[0].ends_with("prompts=0"));
  CHECK_FALSE(log[0].contains("Start.")); // the text's digest, not the text
  CHECK(log[1].contains(R"("turn_id":"01a2295f-214a-7300-9240-dd105d179bb5")"));

  // The settled send reconciles to the turn it opened.
  auto const intent =
      log[0].substr(std::string_view("intent ").size(), log[0].find(" prompts=") - std::string_view("intent ").size());
  auto const found = driver::reconcile_send(intent, bench.sessions_);
  REQUIRE(found.has_value());
  CHECK(found->rollout_);
  CHECK(found->outcome_ == codex::send_outcome::opened);
  CHECK(found->turn_id_ == rerun3_b_first);

  auto refusing = driver::evidence_hooks{
      .intent_  = [](std::string const&) -> std::expected<void, std::string> { return std::unexpected("store down"); },
      .outcome_ = {},
  };
  auto second = stage(at("2026-11-29T22:13:49.000Z"));
  second.fake_.script_agent(second.pane_, "codex", {backend::agent_status::idle});
  auto const stopped = parsed(second.drive(*second.start(driver::kind::send, first_send(second.pane_, rerun3_b), refusing)));
  CHECK(text(stopped, "outcome") == "driver_error");
  CHECK(text(stopped, "reason").contains("store down"));
  CHECK_FALSE(second.called("prompt"));
}

TEST_CASE("an ambiguous send whose turn never appeared reconciles to nothing", "[activities][send][evidence]") {
  auto       folder   = sessions_folder{};
  auto       sessions = codex::session_index(folder.root(), std::nullopt);
  auto const intent  = std::format(R"({{"pane_id":"p1","thread_id":"{}","text_sha256":"x","intent_at_ms":{}}})", synthetic_thread,
                                   epoch_ms(at("2026-11-29T10:00:30.000Z")));
  auto const missing = driver::reconcile_send(intent, sessions);
  REQUIRE(missing.has_value());
  CHECK_FALSE(missing->rollout_);
  folder.write_synthetic(synthetic_thread, synthetic_head());
  auto const none = driver::reconcile_send(intent, sessions);
  REQUIRE(none.has_value());
  CHECK(none->rollout_);
  CHECK(none->outcome_ == codex::send_outcome::pending);
  CHECK_FALSE(driver::reconcile_send("{}", sessions).has_value());
}

// ---- impulsor.await_turn ---------------------------------------------------------------------------------------------

TEST_CASE("await_turn waits for that turn to end and classifies it as of its end (R1)", "[activities][await]") {
  // rerun 3 chat B's first turn ends at line 126 with a subagent it started still running: pre-yield.
  auto bench = stage(at("2026-11-29T22:14:00.000Z"));
  bench.folder_.copy_others(rerun3_b);
  bench.folder_.write_lines(rerun3_b, 13);
  bench.fake_.script_agent(bench.pane_, "codex", {backend::agent_status::working});
  auto       lines  = std::size_t{13};
  auto const input  = std::format(R"({{"pane_id":"{}","thread_id":"{}","turn_id":"{}"}})", bench.pane_, rerun3_b, rerun3_b_first);
  auto const result = parsed(bench.drive(*bench.start(driver::kind::await_turn, input), [&](std::size_t) {
    lines += 7;
    bench.folder_.write_lines(rerun3_b, lines);
  }));
  INFO(glz::write_json(result).value_or(""));
  CHECK(text(result, "outcome") == "ok");
  CHECK(text(result, "kind") == "pre-yield");
  CHECK(text(result, "end_type") == "task_complete");
  CHECK(text(result, "ended_at") == "2026-11-29T22:17:32.599Z");
  CHECK(text(result, "reply_sha256").size() == 64U);
  CHECK(size_of(result, "tool_calls") > 0U);
  CHECK(size_of(result, "subagents") > 0U);
  CHECK(number(result, "watch.status_checks") > 10.0);
  CHECK(text(result, "watch.last_screen_sha256").size() == 64U);
  CHECK_FALSE(bench.called("prompt"));
}

TEST_CASE("an approval in the middle of a wait stops it with blocked (R7, R16)", "[activities][await][blocked]") {
  auto bench = stage(at("2026-11-29T22:14:00.000Z"));
  bench.folder_.copy_others(rerun3_b);
  bench.folder_.write_lines(rerun3_b, 13);
  bench.fake_.script_agent(bench.pane_, "codex",
                           {backend::agent_status::working, backend::agent_status::working, backend::agent_status::blocked});
  auto const input  = std::format(R"({{"pane_id":"{}","thread_id":"{}","turn_id":"{}"}})", bench.pane_, rerun3_b, rerun3_b_first);
  auto const result = parsed(bench.drive(*bench.start(driver::kind::await_turn, input)));
  CHECK(text(result, "outcome") == "blocked");
  CHECK(number(result, "watch.status_checks") == 3.0);
  CHECK(text(result, "final_status") == "blocked");
}

TEST_CASE("await_turn also watches the other panes in scope", "[activities][await][blocked]") {
  auto       bench        = stage(at("2026-11-29T22:14:00.000Z"));
  auto const orchestrator = bench.guard_.create_tab("w1", "C", fixture_dir);
  REQUIRE(orchestrator.has_value());
  bench.folder_.copy_others(rerun3_b);
  bench.folder_.write_lines(rerun3_b, 13);
  bench.fake_.script_agent(bench.pane_, "codex", {backend::agent_status::working});
  bench.fake_.script_agent(orchestrator->pane_id_, "codex", {backend::agent_status::working, backend::agent_status::blocked});
  auto const input  = std::format(R"({{"pane_id":"{}","thread_id":"{}","turn_id":"{}","watch_panes":["{}"]}})", bench.pane_,
                                  rerun3_b, rerun3_b_first, orchestrator->pane_id_);
  auto const result = parsed(bench.drive(*bench.start(driver::kind::await_turn, input)));
  CHECK(text(result, "outcome") == "blocked");
  CHECK(text(result, "blocked.pane_id") == orchestrator->pane_id_);
}

TEST_CASE("a turn that never appears times out as a driver error", "[activities][await]") {
  auto bench = stage(at("2026-11-29T10:00:00.000Z"));
  bench.fake_.script_agent(bench.pane_, "codex", {backend::agent_status::working});
  auto const input =
      std::format(R"({{"pane_id":"{}","thread_id":"{}","turn_id":"z","timeout_ms":5000}})", bench.pane_, synthetic_thread);
  auto const result = parsed(bench.drive(*bench.start(driver::kind::await_turn, input)));
  CHECK(text(result, "outcome") == "driver_error");
  CHECK(text(result, "reason") == "turn z never appeared after 5 s");
}

// ---- impulsor.await_quiet ----------------------------------------------------------------------------------------

namespace {

constexpr auto quiet_parent = std::string_view{"01a22800-0000-7000-8000-0000000000a1"};
constexpr auto quiet_child  = std::string_view{"01a22800-0000-7000-8000-0000000000c1"};

auto child_rollout(bool finished) -> std::string {
  auto text = std::format(
      R"({{"timestamp":"2026-11-29T10:00:02.000Z","type":"session_meta","payload":{{"id":"{}","source":{{"subagent":{{"thread_spawn":{{"parent_thread_id":"{}","depth":1}}}}}}}}}}
{{"timestamp":"2026-11-29T10:00:03.000Z","type":"event_msg","payload":{{"type":"task_started","turn_id":"k"}}}}
)",
      quiet_child, quiet_parent);
  if (finished) {
    text += R"({"timestamp":"2026-11-29T10:04:00.000Z","type":"event_msg","payload":{"type":"task_complete","turn_id":"k"}}
)";
  }
  return text;
}

} // namespace

TEST_CASE("await_quiet waits until no subagent in scope is running, and reports the ones left at its timeout (R23)",
          "[activities][quiet]") {
  auto bench = stage(at("2026-11-29T10:05:00.000Z"));
  bench.fake_.script_agent(bench.pane_, "codex", {backend::agent_status::done});
  bench.folder_.write_synthetic(
      quiet_parent,
      std::format(R"({{"timestamp":"2026-11-29T10:00:00.000Z","type":"session_meta","payload":{{"id":"{}","source":"vscode"}}}}
)",
                  quiet_parent));
  // A child file in another day's folder: write it beside the parent's.
  bench.folder_.write_synthetic(quiet_child, child_rollout(false));
  auto const input = std::format(R"({{"pane_id":"{}","thread_id":"{}","timeout_ms":600000}})", bench.pane_, quiet_parent);

  auto       rounds = std::size_t{};
  auto const quiet  = parsed(bench.drive(*bench.start(driver::kind::await_quiet, input), [&](std::size_t round) {
    rounds = round;
    if (round == 120) {
      bench.folder_.write_synthetic(quiet_child, child_rollout(true));
    }
  }));
  INFO(glz::write_json(quiet).value_or(""));
  CHECK(text(quiet, "outcome") == "ok");
  CHECK(rounds >= 120U);
  CHECK(number(quiet, "children_seen") == 1.0);
  CHECK(size_of(quiet, "running") == 0U);

  bench.folder_.write_synthetic(quiet_child, child_rollout(false));
  auto const timed_out = parsed(
      bench.drive(*bench.start(driver::kind::await_quiet, std::format(R"({{"pane_id":"{}","thread_id":"{}","timeout_ms":5000}})",
                                                                      bench.pane_, quiet_parent))));
  CHECK(text(timed_out, "outcome") == "needs_session");
  CHECK(text(timed_out, "reason") == "1 subagent(s) still running after 5 s");
  CHECK(size_of(timed_out, "running") == 1U);
}

// The Claude command is built before the tab is opened (architecture 3.2): a launch that can't build it opens no tab and
// types nothing. The run's workspace is still opened first.
TEST_CASE("a Claude launch whose command can't be built opens no tab", "[activities][launch][claude]") {
  auto       bench  = stage(at("2026-12-07T10:00:00.000Z")); // no claude_dir_ or hook command: the command can't be built
  auto const input  = std::format(R"({{"label":"A","cwd":"{}","command":"claude","agent":"claude"}})", fixture_dir);
  auto const result = parsed(bench.drive(*bench.start(driver::kind::launch, input)));
  CHECK(text(result, "outcome") == "driver_error");
  CHECK(text(result, "reason").contains("no folder or hook command"));
  CHECK(bench.called("create_workspace impulsor-run-1"));
  CHECK_FALSE(bench.called("create_tab w2"));
  CHECK_FALSE(bench.called("run"));
  CHECK(text(result, "tab_id") == "<absent>");
  CHECK(text(result, "pane_id") == "<absent>");
}

TEST_CASE("a start that fails after the tab opened still records the workspace, tab and pane", "[activities][launch]") {
  auto bench = stage(at("2026-12-07T10:00:00.000Z"));
  bench.fake_.fail_next("run",
                        backend::error{.kind_ = backend::error_kind::rejected, .code_ = "pane_gone", .message_ = "no shell"});
  auto const result = parsed(bench.drive(*bench.start(driver::kind::launch, launch_input())));
  CHECK(text(result, "outcome") == "driver_error");
  CHECK(text(result, "reason").contains("cannot start the agent"));
  CHECK(text(result, "reason").contains("pane_gone"));
  CHECK(text(result, "workspace_id") == "w2");
  CHECK(text(result, "tab_id") == "t3");
  CHECK(text(result, "pane_id") == "p3");
  CHECK(bench.called("create_tab w2 A /FIXTURE"));
  CHECK(bench.called("run p3 codex -s workspace-write -a on-request"));
}

TEST_CASE("a launch records the chat's binding, and a failed record is a driver error", "[activities][launch]") {
  auto       bench  = stage(at("2026-11-29T10:00:00.000Z"));
  auto const thread = thread_created_at(at("2026-11-29T10:00:01.000Z"));
  script_ready_chat(bench, "p3", thread);
  auto bound                 = std::vector<driver::launched_chat>{};
  bench.services_.bind_chat_ = [&](driver::launched_chat const& chat) -> std::expected<void, std::string> {
    bound.push_back(chat);
    return {};
  };
  CHECK(text(parsed(bench.drive(*bench.start(driver::kind::launch, launch_input()))), "outcome") == "ok");
  REQUIRE(bound.size() == 1U);
  CHECK(bound.front().run_id_ == "run-1");
  CHECK(bound.front().chat_ == "A");
  CHECK(bound.front().pane_id_ == "p3");
  CHECK(bound.front().pid_ == 4242);
  CHECK(bound.front().thread_id_ == thread);

  script_ready_chat(bench, "p4", thread_created_at(bench.now_ + std::chrono::seconds{1}));
  bench.services_.bind_chat_ = [](driver::launched_chat const&) -> std::expected<void, std::string> {
    return std::unexpected("store down");
  };
  auto const failed = parsed(bench.drive(*bench.start(driver::kind::launch, launch_input())));
  CHECK(text(failed, "outcome") == "driver_error");
  CHECK(text(failed, "reason").contains("store down"));
}

TEST_CASE("a /status Directory value that Codex wraps over several lines still names the fixture", "[activities][status]") {
  // The layout herdr read from Codex 0.172.0 in a live check: a long path wraps, each piece indented to the value.
  auto const screen  = std::string{R"(› /status

  >_ OpenAI Codex (v0.172.0)

  Server:              Local background server
  Model:               gpt-5.5 (reasoning medium)
  Directory:           /private/tmp/
                       claude-501/-Users-someone-projects-a-very-long-path-that-wraps-in-the-status-pa
                       nel/livecheck/fixture
  Permissions:         Workspace (Ask for approval)
  Agents.md:           <none>
  Session:             01a2315b-f039-72e1-8fda-5e424740d817
)"};
  auto const fixture = std::string{
      "/private/tmp/claude-501/-Users-someone-projects-a-very-long-path-that-wraps-in-the-status-panel/livecheck/fixture"};
  auto const shown = driver::parse_status_screen(screen, fixture, "Local background server", "Workspace (Ask for approval)");
  CHECK(shown.directory_);
  CHECK(shown.server_);
  CHECK(shown.permissions_);
  CHECK(shown.session_ == "01a2315b-f039-72e1-8fda-5e424740d817");
  CHECK(std::ranges::find(shown.lines_, std::format("Directory: {}", fixture)) != shown.lines_.end());
  CHECK_FALSE(
      driver::parse_status_screen(screen, "/private/tmp/claude-501/elsewhere", "Local background server", "x").directory_);
}

// ---- Claude Code chats (architecture 3.4) ------------------------------------------------------------------------

namespace {

constexpr auto claude_session = std::string_view{"5f0c0000-0000-4000-8000-0000000000c1"};

auto spool_line(clock_point at, std::string_view body) -> std::string {
  auto line = impulsor::host::claude::spool_line(body, std::chrono::time_point_cast<std::chrono::milliseconds>(at));
  REQUIRE(line.has_value());
  return *line + "\n";
}

auto hook(std::string_view name, std::string_view extra = "") -> std::string {
  return std::format(R"({{"session_id":"{}","transcript_path":"/FIXTURE/t.jsonl","cwd":"/FIXTURE","hook_event_name":"{}"{}}})",
                     claude_session, name, extra);
}

auto append(std::filesystem::path const& file, std::string_view text) -> void {
  std::ofstream(file, std::ios::binary | std::ios::app) << text;
}

// Claude Code's idle screen: the input box between two rules. A send types only into it.
auto show_input_box(stage& bench) -> void {
  bench.fake_.script_screens(bench.pane_, backend::read_source::visible,
                             {"\u2500\u2500\u2500\u2500\u2500\u2500\n\u276f \n\u2500\u2500\u2500\u2500\u2500\u2500\n"});
}

auto claude_input(std::string_view pane, std::filesystem::path const& spool, std::string_view rest) -> std::string {
  return std::format(R"({{"pane_id":"{}","thread_id":"{}",{}"claude":{{"spool":"{}"}}}})", pane, claude_session, rest,
                     spool.string());
}

} // namespace

TEST_CASE("a Claude Code launch starts with test hooks and binds the session from SessionStart", "[activities][claude]") {
  auto bench                           = stage(at("2026-12-01T10:00:00.000Z"));
  bench.services_.claude_dir_          = bench.folder_.root() / "claude";
  bench.services_.claude_hook_command_ = "'/opt/impulsor' claude-hook";
  bench.fake_.script_agent("p3", "claude", {backend::agent_status::unknown, backend::agent_status::idle});
  bench.fake_.script_processes(
      backend::processes{.pane_id_    = "p3",
                         .shell_pid_  = 100,
                         .foreground_ = {backend::process{
                             .pid_ = 77, .name_ = "2.1.333", .argv_ = {"claude", "--settings", "x"}, .cwd_ = fixture_dir}}});
  auto const spool  = bench.services_.claude_dir_ / "run-1-A.spool.jsonl";
  auto const input  = std::format(R"json({{"label":"A","cwd":"{}","command":"claude","agent":"claude",)json"
                                  R"json("settings":{{"enabledPlugins":{{"planar@planar":false}},)json"
                                  R"json("permissions":{{"allow":["Bash(git:*)"]}}}}}})json",
                                  fixture_dir);
  auto const result = parsed(bench.drive(*bench.start(driver::kind::launch, input), [&](std::size_t round) {
    if (round == 3) {
      append(spool, spool_line(bench.now_, hook("SessionStart", R"(,"source":"startup","model":"claude-opus-5-5")")));
    }
  }));
  INFO(glz::write_json(result).value_or(""));
  CHECK(text(result, "outcome") == "ok");
  CHECK(text(result, "host") == "claude");
  CHECK(text(result, "thread_id") == claude_session);
  CHECK(text(result, "transcript") == "/FIXTURE/t.jsonl");
  CHECK(text(result, "model") == "claude-opus-5-5");
  CHECK(text(result, "spool") == spool.string());
  CHECK(flag(result, "precheck.directory") == true);
  CHECK_FALSE(bench.called("send_text p3 /status")); // no /status for Claude
  auto const settings = bench.services_.claude_dir_ / "run-1-A.settings.json";
  CHECK(bench.called(std::format("run p3 claude --settings '{}'", settings.string())));
  auto       file    = std::ifstream(settings);
  auto const written = std::string{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
  CHECK(written.contains(std::format(R"('/opt/impulsor' claude-hook --spool '{}')", spool.string())));
  // The scenario's settings sit beside the hooks.
  CHECK(written.contains(R"("enabledPlugins":{"planar@planar":false})"));
  CHECK(written.contains(R"json("allow":["Bash(git:*)"])json"));
  CHECK(written.contains(R"("SubagentStart")"));

  // No SessionStart: the launch says where to look.
  bench.fake_.script_agent("p4", "claude", {backend::agent_status::idle});
  bench.fake_.script_processes(
      backend::processes{.pane_id_    = "p4",
                         .shell_pid_  = 100,
                         .foreground_ = {backend::process{.pid_ = 78, .name_ = "claude", .argv_ = {}, .cwd_ = fixture_dir}}});
  auto const silent = parsed(bench.drive(*bench.start(
      driver::kind::launch, std::format(R"({{"label":"B","cwd":"{}","command":"claude","agent":"claude"}})", fixture_dir))));
  CHECK(text(silent, "outcome") == "driver_error");
  CHECK(text(silent, "reason").contains("no SessionStart hook"));

  // A scenario can't replace the hooks.
  auto const hooked = parsed(bench.drive(
      *bench.start(driver::kind::launch,
                   std::format(R"({{"label":"C","cwd":"{}","command":"claude","agent":"claude","settings":{{"hooks":{{}}}}}})",
                               fixture_dir))));
  CHECK(text(hooked, "outcome") == "driver_error");
  CHECK(text(hooked, "reason").contains("can't set hooks"));
}

namespace {

// An earlier run's Claude chat, still open in its own workspace: what a reuse launch finds (architecture 3.9).
struct earlier_chat {
  std::string workspace_;
  std::string pane_;
};

auto stage_earlier_chat(stage& bench, std::uint32_t pid = 77) -> earlier_chat {
  bench.services_.claude_dir_          = bench.folder_.root() / "claude";
  bench.services_.claude_hook_command_ = "'/opt/impulsor' claude-hook";
  bench.services_.campaign_            = "c1";
  std::filesystem::create_directories(bench.services_.claude_dir_);
  auto const made = bench.fake_.create_workspace("impulsor-run-0", fixture_dir); // created by run-0
  REQUIRE(made.has_value());
  bench.fake_.script_agent(made->pane_id_, "claude", {backend::agent_status::idle});
  bench.fake_.script_screens(made->pane_id_, backend::read_source::visible, {"──────\n❯ \n──────\n"});
  bench.fake_.script_processes(
      backend::processes{.pane_id_    = made->pane_id_,
                         .shell_pid_  = 100,
                         .foreground_ = {backend::process{
                             .pid_ = pid, .name_ = "2.1.335", .argv_ = {"claude", "--settings", "x"}, .cwd_ = fixture_dir}}});
  append(bench.services_.claude_dir_ / "run-0-A.spool.jsonl",
         spool_line(at("2026-12-01T09:00:00Z"), hook("SessionStart", R"(,"source":"startup","model":"claude-sonnet-5-5")")));
  bench.services_.campaign_runs_ = [](std::string_view campaign) -> std::expected<std::vector<driver::earlier_run>, std::string> {
    if (campaign != "c1") {
      return std::vector<driver::earlier_run>{};
    }
    return std::vector<driver::earlier_run>{driver::earlier_run{.run_id_ = "run-0", .outcome_ = "completed"}};
  };
  bench.services_.registered_chats_ =
      [made](std::string_view run_id) -> std::expected<std::vector<driver::launched_chat>, std::string> {
    if (run_id != "run-0") {
      return std::vector<driver::launched_chat>{};
    }
    return std::vector<driver::launched_chat>{driver::launched_chat{.run_id_       = "run-0",
                                                                    .chat_         = "A",
                                                                    .workspace_id_ = made->workspace_id_,
                                                                    .pane_id_      = made->pane_id_,
                                                                    .pid_          = 77,
                                                                    .thread_id_    = std::string(claude_session),
                                                                    .launched_at_  = at("2026-12-01T09:00:00Z")}};
  };
  bench.services_.adopt_pane_ = [&bench](std::string_view workspace, std::string_view pane) {
    bench.guard_.adopt_pane(workspace, pane);
  };
  return earlier_chat{.workspace_ = made->workspace_id_, .pane_ = made->pane_id_};
}

auto reuse_input(std::string_view agent = "claude") -> std::string {
  return std::format(
      R"json({{"label":"A","cwd":"{}","command":"claude","agent":"{}","reuse":{{"run_id":"run-0","chat":"A"}}}})json",
      fixture_dir, agent);
}

} // namespace

TEST_CASE(
    "a reuse launch binds an earlier run's Claude chat after checking its workspace, process and session (architecture 3.9)",
    "[activities][launch][reuse]") {
  auto       bench           = stage(at("2026-12-01T10:00:00.000Z"));
  auto const earlier         = stage_earlier_chat(bench);
  auto       bound           = std::vector<driver::launched_chat>{};
  bench.services_.bind_chat_ = [&bound](driver::launched_chat const& chat) -> std::expected<void, std::string> {
    bound.push_back(chat);
    return {};
  };
  auto const result = parsed(bench.drive(*bench.start(driver::kind::launch, reuse_input())));
  INFO(glz::write_json(result).value_or(""));
  CHECK(text(result, "outcome") == "ok");
  CHECK(text(result, "reused_from") == "run-0");
  CHECK(text(result, "pane_id") == earlier.pane_);
  CHECK(text(result, "workspace_id") == earlier.workspace_);
  CHECK(text(result, "host") == "claude");
  CHECK(text(result, "thread_id") == claude_session);
  CHECK(text(result, "transcript") == "/FIXTURE/t.jsonl");
  CHECK(text(result, "spool") == (bench.services_.claude_dir_ / "run-0-A.spool.jsonl").string());
  CHECK(number(result, "pid") == 77);
  CHECK(flag(result, "precheck.cwd") == true);
  CHECK(flag(result, "precheck.directory") == true);
  // Nothing new was opened or started: the chat is the earlier run's.
  CHECK_FALSE(bench.called("create_tab"));
  CHECK_FALSE(bench.called("create_workspace impulsor-run-1"));
  CHECK_FALSE(bench.called(std::format("run {}", earlier.pane_)));
  // The binding is recorded under this run, so its sends, its release and R13 see the chat.
  REQUIRE(bound.size() == 1);
  CHECK(bound.front().run_id_ == "run-1");
  CHECK(bound.front().pane_id_ == earlier.pane_);
  CHECK(bound.front().pid_ == 77);
  CHECK(bound.front().thread_id_ == std::string(claude_session));
  // The pane is now this run's to type into, and the guard still refuses the rest of that workspace.
  CHECK(bench.guard_.owns_pane(earlier.pane_));
}

TEST_CASE("a reuse launch stops with needs_session when the chat isn't the one recorded (architecture 3.9)",
          "[activities][launch][reuse]") {
  SECTION("the pane runs another process") {
    auto bench = stage(at("2026-12-01T10:00:00.000Z"));
    stage_earlier_chat(bench, 88);
    auto const result = parsed(bench.drive(*bench.start(driver::kind::launch, reuse_input())));
    CHECK(text(result, "outcome") == "needs_session");
    CHECK(text(result, "reason").contains("pid 88"));
  }
  SECTION("the workspace was given to someone else") {
    auto       bench   = stage(at("2026-12-01T10:00:00.000Z"));
    auto const earlier = stage_earlier_chat(bench);
    bench.fake_.set_workspace_label(earlier.workspace_, "someone-else");
    auto const result = parsed(bench.drive(*bench.start(driver::kind::launch, reuse_input())));
    CHECK(text(result, "outcome") == "needs_session");
    CHECK(text(result, "reason").contains("impulsor-run-0"));
    CHECK_FALSE(bench.guard_.owns_pane(earlier.pane_));
  }
  SECTION("the chat isn't registered to that run any more") {
    auto bench = stage(at("2026-12-01T10:00:00.000Z"));
    stage_earlier_chat(bench);
    bench.services_.registered_chats_ = [](std::string_view) -> std::expected<std::vector<driver::launched_chat>, std::string> {
      return std::vector<driver::launched_chat>{};
    };
    auto const result = parsed(bench.drive(*bench.start(driver::kind::launch, reuse_input())));
    CHECK(text(result, "outcome") == "needs_session");
    CHECK(text(result, "reason").contains("isn't registered"));
  }
  SECTION("the run isn't in this campaign") {
    auto bench = stage(at("2026-12-01T10:00:00.000Z"));
    stage_earlier_chat(bench);
    bench.services_.campaign_ = "c2";
    auto const result         = parsed(bench.drive(*bench.start(driver::kind::launch, reuse_input())));
    CHECK(text(result, "outcome") == "needs_session");
    CHECK(text(result, "reason").contains("campaign c2"));
  }
  SECTION("its spool names no such session") {
    auto bench = stage(at("2026-12-01T10:00:00.000Z"));
    stage_earlier_chat(bench);
    std::filesystem::remove(bench.services_.claude_dir_ / "run-0-A.spool.jsonl");
    auto const result = parsed(bench.drive(*bench.start(driver::kind::launch, reuse_input())));
    CHECK(text(result, "outcome") == "needs_session");
    CHECK(text(result, "reason").contains("session"));
  }
  SECTION("a Codex chat") {
    auto bench = stage(at("2026-12-01T10:00:00.000Z"));
    stage_earlier_chat(bench);
    auto const result = parsed(bench.drive(*bench.start(driver::kind::launch, reuse_input("codex"))));
    CHECK(text(result, "outcome") == "driver_error");
    CHECK(text(result, "reason").contains("Claude Code"));
  }
}

TEST_CASE("a Claude send is confirmed by its UserPromptSubmit, and never goes to a pending permission (R7, R10)",
          "[activities][claude]") {
  auto       bench = stage(at("2026-12-01T10:00:10.000Z"));
  auto const spool = bench.folder_.root() / "claude.spool.jsonl";
  append(spool, spool_line(at("2026-12-01T10:00:01Z"), hook("SessionStart", R"(,"source":"startup")")));
  append(spool,
         spool_line(at("2026-12-01T10:00:05Z"), hook("Stop", R"(,"stop_hook_active":false,"last_assistant_message":"Ready.")")));
  bench.fake_.script_agent(bench.pane_, "claude", {backend::agent_status::working}); // herdr lags; the Stop says idle
  show_input_box(bench);
  auto const input  = claude_input(bench.pane_, spool, R"("text":"Run T-001.","first":true,)");
  auto const result = parsed(bench.drive(*bench.start(driver::kind::send, input), [&](std::size_t) {
    if (bench.called("prompt") && bench.count("agent") < 100U) {
      append(spool, spool_line(bench.now_, hook("UserPromptSubmit", R"(,"prompt":"Run T-001.","prompt_id":"pr-1")")));
    }
  }));
  INFO(glz::write_json(result).value_or(""));
  CHECK(text(result, "outcome") == "ok");
  CHECK(text(result, "turn_id") == "pr-1");
  CHECK(text(result, "disagreement.host") == "turn ended");
  CHECK(text(result, "identity.source") == "claude");

  SECTION("a background task's notification reaching Claude first isn't taken for the prompt") {
    auto       note       = stage(at("2026-12-01T10:00:10.000Z"));
    auto const note_spool = note.folder_.root() / "note.spool.jsonl";
    note.fake_.script_agent(note.pane_, "claude", {backend::agent_status::idle});
    show_input_box(note);
    auto const sent = parsed(note.drive(
        *note.start(driver::kind::send, claude_input(note.pane_, note_spool, R"("text":"Mine.",)")), [&](std::size_t round) {
          if (round == 0) {
            append(note_spool,
                   spool_line(note.now_, hook("UserPromptSubmit", R"(,"prompt":"<task-notification><task-id>ag-1</task-id>",)"
                                                                  R"("prompt_id":"pr-n")")));
          } else if (round == 2) {
            append(note_spool, spool_line(note.now_, hook("UserPromptSubmit", R"(,"prompt":"Mine.","prompt_id":"pr-m")")));
          }
        }));
    INFO(glz::write_json(sent).value_or(""));
    CHECK(text(sent, "outcome") == "ok");
    CHECK(text(sent, "turn_id") == "pr-m");
  }
  SECTION("a different prompt reaching Claude is a driver error") {
    auto       other       = stage(at("2026-12-01T10:00:10.000Z"));
    auto const other_spool = other.folder_.root() / "other.spool.jsonl";
    other.fake_.script_agent(other.pane_, "claude", {backend::agent_status::idle});
    show_input_box(other);
    auto const failed = parsed(other.drive(
        *other.start(driver::kind::send, claude_input(other.pane_, other_spool, R"("text":"Mine.",)")), [&](std::size_t round) {
          if (round == 0) {
            append(other_spool, spool_line(other.now_, hook("UserPromptSubmit", R"(,"prompt":"Someone else's.")")));
          }
        }));
    CHECK(text(failed, "outcome") == "driver_error");
    CHECK(text(failed, "reason") == "Claude received a different prompt than the one sent");
  }
  SECTION("a dialog of Claude Code's own over the input box stops the send before anything is typed") {
    auto       held       = stage(at("2026-12-01T10:00:10.000Z"));
    auto const held_spool = held.folder_.root() / "dialog.spool.jsonl";
    append(held_spool, spool_line(at("2026-12-01T10:00:05Z"), hook("Stop", R"(,"stop_hook_active":false)")));
    held.fake_.script_agent(held.pane_, "claude", {backend::agent_status::done});
    held.fake_.script_screens(held.pane_, backend::read_source::visible,
                              {"  Teach auto mode about your environment?\n  \u276f Also scan shell history     on\n"
                               "  \u2191/\u2193 to navigate \u00b7 Space to toggle \u00b7 Esc to cancel\n"});
    auto const stopped =
        parsed(held.drive(*held.start(driver::kind::send, claude_input(held.pane_, held_spool, R"("text":"Go on.",)"))));
    CHECK(text(stopped, "outcome") == "blocked");
    CHECK(text(stopped, "blocked.evidence") == "screen");
    CHECK(text(stopped, "blocked.signal") == "dialog");
    CHECK_FALSE(held.called("prompt"));
  }
  SECTION("a pending PermissionRequest stops the send before anything is typed") {
    auto       held       = stage(at("2026-12-01T10:00:10.000Z"));
    auto const held_spool = held.folder_.root() / "held.spool.jsonl";
    append(held_spool, spool_line(at("2026-12-01T10:00:11Z"),
                                  hook("PermissionRequest", R"(,"tool_name":"Bash","tool_input":{"command":"rm -rf x"})")));
    held.fake_.script_agent(held.pane_, "claude", {backend::agent_status::working});
    auto const stopped =
        parsed(held.drive(*held.start(driver::kind::send, claude_input(held.pane_, held_spool, R"("text":"Go.",)"))));
    CHECK(text(stopped, "outcome") == "blocked");
    CHECK(text(stopped, "blocked.evidence") == "host");
    CHECK(text(stopped, "blocked.signal") == "permission_request");
    CHECK(text(stopped, "blocked.matched") == "Bash");
    CHECK_FALSE(held.called("prompt"));
  }
}

TEST_CASE("a queued Claude send types into a working chat and says how Claude delivered it", "[activities][claude][queue]") {
  auto const run = [](bool queue, auto&& react) {
    auto       bench      = stage(at("2026-12-01T10:00:10.000Z"));
    auto const spool      = bench.folder_.root() / "queue.spool.jsonl";
    auto const transcript = bench.folder_.root() / "queue.jsonl";
    append(spool,
           spool_line(at("2026-12-01T10:00:01Z"), hook("UserPromptSubmit", R"(,"prompt":"Run T-001.","prompt_id":"pr-1")")));
    append(transcript, "");
    bench.fake_.script_agent(bench.pane_, "claude", {backend::agent_status::working});
    show_input_box(bench);
    auto const input = std::format(
        R"({{"pane_id":"{}","thread_id":"{}","text":"Amend it.","deadline_ms":{},{}"claude":{{"spool":"{}","transcript":"{}"}}}})",
        bench.pane_, claude_session, epoch_ms(at("2026-12-01T10:00:13.000Z")), queue ? R"("queue":true,)" : "", spool.string(),
        transcript.string());
    auto result = parsed(bench.drive(*bench.start(driver::kind::send, input), [&](std::size_t) {
      if (bench.called("prompt") && bench.count("agent") < 100U) {
        react(bench, spool, transcript);
      }
    }));
    INFO(glz::write_json(result).value_or(""));
    return std::pair{std::move(result), bench.called("prompt")};
  };
  auto const nothing = [](stage&, std::filesystem::path const&, std::filesystem::path const&) {};

  SECTION("handed to the running turn: the transcript's queued_command confirms it, with no turn to wait for") {
    auto written               = false;
    auto const [result, typed] = run(true, [&](stage& bench, auto const&, std::filesystem::path const& transcript) {
      if (!written) {
        append(transcript, std::format(R"({{"type":"attachment","isSidechain":false,"uuid":"q1","sessionId":"{}",)"
                                       R"("timestamp":"{:%Y-%m-%dT%H:%M:%S}Z","attachment":{{"type":"queued_command",)"
                                       R"("prompt":"Amend it.","commandMode":"prompt"}}}})"
                                       "\n",
                                       claude_session, bench.now_));
        written = true;
      }
    });
    CHECK(typed);
    CHECK(text(result, "outcome") == "ok");
    CHECK(text(result, "delivery") == "mid_turn");
    CHECK(member(result, "turn_id") == nullptr);
    CHECK(member(result, "host_started_at_ms") != nullptr);
    CHECK(member(result, "disagreement") == nullptr);
  }
  SECTION("the running turn ended first: the text opened a turn of its own") {
    auto written               = false;
    auto const [result, typed] = run(true, [&](stage& bench, std::filesystem::path const& spool, auto const&) {
      if (!written) {
        append(spool, spool_line(bench.now_, hook("Stop", R"(,"stop_hook_active":false)")));
        append(spool, spool_line(bench.now_ + std::chrono::milliseconds{5},
                                 hook("UserPromptSubmit", R"(,"prompt":"Amend it.","prompt_id":"pr-2")")));
        written = true;
      }
    });
    CHECK(typed);
    CHECK(text(result, "outcome") == "ok");
    CHECK(text(result, "delivery") == "turn");
    CHECK(text(result, "turn_id") == "pr-2");
  }
  SECTION("without queue, a working chat isn't typed into and the window closes") {
    auto const [result, typed] = run(false, nothing);
    CHECK_FALSE(typed);
    CHECK(text(result, "outcome") == "missed_window");
  }
  SECTION("queue is refused for a Codex chat") {
    auto       bench  = stage(at("2026-12-01T10:00:10.000Z"));
    auto const result = bench.drive(*bench.start(
        driver::kind::send, std::format(R"({{"pane_id":"{}","thread_id":"t","text":"x","queue":true}})", bench.pane_)));
    CHECK(result.status_ == driver::result_status::failed);
    CHECK(result.error_class_ == "invalid_input");
    CHECK_FALSE(bench.called("prompt"));
  }
}

TEST_CASE("a Claude turn ends at its Stop, with the reply, the transcript's tools and its subagents", "[activities][claude]") {
  auto       bench      = stage(at("2026-12-01T10:00:30.000Z"));
  auto const spool      = bench.folder_.root() / "turn.spool.jsonl";
  auto const transcript = bench.folder_.root() / "transcript.jsonl";
  append(
      transcript,
      R"({"type":"user","uuid":"u1","sessionId":"s","timestamp":"2026-12-01T10:00:20.000Z","isSidechain":false,"message":{"role":"user","content":"Run T-001."}}
{"type":"assistant","uuid":"a1","sessionId":"s","timestamp":"2026-12-01T10:00:25.000Z","isSidechain":false,"message":{"role":"assistant","stop_reason":"tool_use","content":[{"type":"tool_use","name":"Task","input":{}}]}}
)");
  append(spool, spool_line(at("2026-12-01T10:00:20Z"), hook("UserPromptSubmit", R"(,"prompt":"Run T-001.","prompt_id":"pr-1")")));
  bench.fake_.script_agent(bench.pane_, "claude", {backend::agent_status::working});
  auto const input =
      std::format(R"({{"pane_id":"{}","thread_id":"{}","turn_id":"pr-1","claude":{{"spool":"{}","transcript":"{}"}}}})",
                  bench.pane_, claude_session, spool.string(), transcript.string());
  auto const result = parsed(bench.drive(*bench.start(driver::kind::await_turn, input), [&](std::size_t round) {
    if (round == 4) {
      append(spool, spool_line(bench.now_, hook("SubagentStop", R"(,"agent_id":"ag-1","agent_type":"general-purpose")")));
      append(
          spool,
          spool_line(
              bench.now_,
              hook("Stop",
                   R"(,"stop_hook_active":false,"last_assistant_message":"Round started.","background_tasks":[{"id":"b1"}])")));
    }
  }));
  INFO(glz::write_json(result).value_or(""));
  CHECK(text(result, "outcome") == "ok");
  CHECK(text(result, "kind") == "pre-yield"); // a background task still runs
  CHECK(text(result, "end_type") == "stop");
  CHECK(text(result, "reply") == "Round started.");
  CHECK(size_of(result, "tool_calls") == 1U);
  CHECK(size_of(result, "subagents") == 1U);

  SECTION("a permission asked during the turn stops the wait with host evidence") {
    auto       held       = stage(at("2026-12-01T10:00:30.000Z"));
    auto const held_spool = held.folder_.root() / "held.spool.jsonl";
    append(held_spool, spool_line(at("2026-12-01T10:00:20Z"), hook("UserPromptSubmit", R"(,"prompt":"x","prompt_id":"pr-2")")));
    append(held_spool,
           spool_line(at("2026-12-01T10:00:25Z"),
                      hook("Notification", R"(,"notification_type":"permission_prompt","message":"needs permission")")));
    held.fake_.script_agent(held.pane_, "claude", {backend::agent_status::working});
    auto const stopped = parsed(held.drive(*held.start(
        driver::kind::await_turn, std::format(R"({{"pane_id":"{}","thread_id":"{}","turn_id":"pr-2","claude":{{"spool":"{}"}}}})",
                                              held.pane_, claude_session, held_spool.string()))));
    CHECK(text(stopped, "outcome") == "blocked");
    CHECK(text(stopped, "blocked.signal") == "permission_prompt");
  }
}

TEST_CASE("a first Claude send checks Claude Code's version and entrypoint, then its opening context (R12, R20, R21)",
          "[activities][claude][identity]") {
  auto const run = [](std::string_view entrypoint, std::string_view listing, std::string_view require) {
    auto       bench      = stage(at("2026-12-01T10:00:10.000Z"));
    auto const spool      = bench.folder_.root() / "first.spool.jsonl";
    auto const transcript = bench.folder_.root() / "first.jsonl";
    append(spool, spool_line(at("2026-12-01T10:00:05Z"), hook("Stop", R"(,"stop_hook_active":false)")));
    bench.fake_.script_agent(bench.pane_, "claude", {backend::agent_status::idle});
    show_input_box(bench);
    auto const input = std::format(R"({{"pane_id":"{}","thread_id":"{}","text":"Run T-001.","first":true,"host":{},)"
                                   R"("isolation":{{"absent":["planar:run"]}},"claude":{{"spool":"{}","transcript":"{}"}}}})",
                                   bench.pane_, claude_session, require, spool.string(), transcript.string());
    auto       round = 0;
    return parsed(bench.drive(*bench.start(driver::kind::send, input), [&](std::size_t) {
      if (bench.called("prompt") && ++round == 1) {
        append(spool, spool_line(bench.now_, hook("UserPromptSubmit", R"(,"prompt":"Run T-001.","prompt_id":"pr-1")")));
        append(transcript, std::format(R"({{"type":"user","isSidechain":false,"version":"2.1.333","entrypoint":"{}",)"
                                       R"("message":{{"role":"user","content":"Run T-001."}}}})"
                                       "\n"
                                       R"({{"type":"attachment","isSidechain":false,"attachment":{{"type":"skill_listing",)"
                                       R"("content":"{}"}}}})"
                                       "\n",
                                       entrypoint, listing));
      } else if (round == 3) {
        append(transcript, R"({"type":"assistant","isSidechain":false,"message":{"role":"assistant","content":[]}})"
                           "\n");
      }
      ++round;
    }));
  };
  auto const required = std::string_view{R"({"cli_version":"2.1.333","entrypoint":"cli"})"};

  auto const clean = run("cli", "- project:review", required);
  INFO(glz::write_json(clean).value_or(""));
  CHECK(text(clean, "outcome") == "ok");
  CHECK(text(clean, "identity.cli_version") == "2.1.333");
  CHECK(text(clean, "identity.entrypoint") == "cli");
  CHECK(flag(clean, "opening.ready") == true);
  CHECK(flag(clean, "opening.skill_list") == true);
  CHECK(flag(clean, "opening.found.planar:run") == false);

  auto const listed = run("cli", "- planar:run: run a round", required);
  CHECK(text(listed, "outcome") == "needs_session");
  CHECK(text(listed, "reason") == "isolation: the opening context lists planar:run");

  // The headless entry point isn't the interactive app the scenario requires.
  auto const headless = run("sdk-cli", "- project:review", required);
  CHECK(text(headless, "outcome") == "needs_session");
  CHECK(text(headless, "reason") == "host identity mismatch: entrypoint");
  CHECK_FALSE(member(headless, "opening"));
}

TEST_CASE("a Claude turn stops when a subagent's own transcript lists a forbidden marker (R21)",
          "[activities][claude][isolation]") {
  auto const run = [](std::string_view subagent_listing) {
    auto       bench = stage(at("2026-12-01T10:00:30.000Z"));
    auto const spool = bench.folder_.root() / "sub.spool.jsonl";
    auto const child = bench.folder_.root() / "agent-ag1.jsonl";
    append(child,
           std::format(R"({{"type":"user","isSidechain":true,"message":{{"role":"user","content":"Task."}}}})"
                       "\n"
                       R"({{"type":"attachment","isSidechain":true,"attachment":{{"type":"skill_listing","content":"{}"}}}})"
                       "\n"
                       R"({{"type":"assistant","isSidechain":true,"message":{{"role":"assistant","content":[]}}}})"
                       "\n",
                       subagent_listing));
    append(spool, spool_line(at("2026-12-01T10:00:20Z"), hook("UserPromptSubmit", R"(,"prompt":"Go.","prompt_id":"pr-1")")));
    append(spool, spool_line(at("2026-12-01T10:00:25Z"),
                             hook("SubagentStop",
                                  std::format(R"(,"agent_id":"ag-1","agent_type":"general-purpose","agent_transcript_path":"{}")",
                                              child.string()))));
    append(spool,
           spool_line(at("2026-12-01T10:00:26Z"),
                      hook("Stop", R"(,"stop_hook_active":false,"last_assistant_message":"Done.","background_tasks":[])")));
    bench.fake_.script_agent(bench.pane_, "claude", {backend::agent_status::idle});
    return parsed(bench.drive(
        *bench.start(driver::kind::await_turn,
                     std::format(R"({{"pane_id":"{}","thread_id":"{}","turn_id":"pr-1","isolation":{{"absent":["planar:run"]}},)"
                                 R"("claude":{{"spool":"{}"}}}})",
                                 bench.pane_, claude_session, spool.string()))));
  };
  auto const clean = run("- project:review");
  CHECK(text(clean, "outcome") == "ok");
  REQUIRE(size_of(clean, "descendants") == 1U);
  CHECK(text(member(clean, "descendants")->get_array().front(), "thread_id") == "ag-1");
  auto const listed = run("- planar:run");
  CHECK(text(listed, "outcome") == "needs_session");
  CHECK(text(listed, "reason") == "isolation: subagent ag-1 lists planar:run");
}

TEST_CASE("a Claude turn that started an agent in the background ends with the answer to its notification",
          "[activities][claude][background]") {
  // Seen live (2.1.334): the Agent tool ran in the background, the turn stopped with "still running", then Claude Code
  // submitted a <task-notification> itself and answered it in a turn of its own.
  auto       bench      = stage(at("2026-12-01T10:00:30.000Z"));
  auto const spool      = bench.folder_.root() / "bg.spool.jsonl";
  auto const transcript = bench.folder_.root() / "bg.jsonl";
  append(transcript,
         R"({"type":"user","isSidechain":false,"timestamp":"2026-12-01T10:00:20.000Z","uuid":"u1",)"
         R"("message":{"role":"user","content":"Start one."}})"
         "\n"
         R"({"type":"assistant","isSidechain":false,"timestamp":"2026-12-01T10:00:21.000Z","uuid":"a1","parentUuid":"u1",)"
         R"("message":{"role":"assistant","stop_reason":"tool_use","content":[{"type":"tool_use","name":"Agent","id":"t1"}]}})"
         "\n"
         R"({"type":"user","isSidechain":false,"timestamp":"2026-12-01T10:00:21.500Z","uuid":"u2","parentUuid":"a1",)"
         R"("message":{"role":"user","content":[{"type":"tool_result","tool_use_id":"t1","content":"launched"}]},)"
         R"("toolUseResult":{"isAsync":true,"status":"async_launched","agentId":"ag-1"}})"
         "\n"
         R"({"type":"user","isMeta":true,"isSidechain":false,"timestamp":"2026-12-01T10:00:22.000Z","uuid":"u3",)"
         R"("message":{"role":"user","content":[{"type":"text","text":"Base directory for this skill: /w/skills/run\n"}]}})"
         "\n");
  auto const agent_transcript = bench.folder_.root() / "agent-ag-1.jsonl";
  append(agent_transcript,
         R"({"type":"user","isMeta":true,"isSidechain":true,"timestamp":"2026-12-01T10:00:23.000Z","uuid":"s1",)"
         R"("message":{"role":"user","content":[{"type":"text","text":"Base directory for this skill: /w/skills/loop\n"}]}})"
         "\n");
  append(spool, spool_line(at("2026-12-01T10:00:20Z"), hook("UserPromptSubmit", R"(,"prompt":"Start one.","prompt_id":"pr-1")")));
  append(spool,
         spool_line(at("2026-12-01T10:00:21Z"), hook("SubagentStart", R"(,"agent_id":"ag-1","agent_type":"general-purpose")")));
  append(spool,
         spool_line(at("2026-12-01T10:00:24Z"),
                    hook("SubagentStop", std::format(R"(,"agent_id":"ag-1","agent_type":"general-purpose",)"
                                                     R"("agent_transcript_path":"{}","background_tasks":[{{"id":"ag-1"}}])",
                                                     agent_transcript.string()))));
  append(spool, spool_line(at("2026-12-01T10:00:25Z"),
                           hook("Stop", R"(,"stop_hook_active":false,"last_assistant_message":"The subagent is still running.",)"
                                        R"("background_tasks":[])")));
  bench.fake_.script_agent(bench.pane_, "claude", {backend::agent_status::idle});
  auto const input =
      std::format(R"({{"pane_id":"{}","thread_id":"{}","turn_id":"pr-1","claude":{{"spool":"{}","transcript":"{}"}}}})",
                  bench.pane_, claude_session, spool.string(), transcript.string());
  auto const ended = parsed(bench.drive(*bench.start(driver::kind::await_turn, input), [&](std::size_t round) {
    if (round == 3) {
      append(spool,
             spool_line(bench.now_, hook("UserPromptSubmit",
                                         R"(,"prompt":"<task-notification>\n<task-id>ag-1</task-id>\n</task-notification>",)"
                                         R"("prompt_id":"pr-2")")));
    } else if (round == 4) {
      append(spool, spool_line(bench.now_, hook("SubagentStop", R"(,"agent_id":"in-1","agent_type":"","background_tasks":[])")));
    } else if (round == 5) {
      append(spool, spool_line(bench.now_, hook("Stop", R"(,"stop_hook_active":false,"last_assistant_message":"sub-ok",)"
                                                        R"("background_tasks":[],"effort":{"level":"medium"})")));
    }
  }));
  INFO(glz::write_json(ended).value_or(""));
  CHECK(text(ended, "outcome") == "ok");
  CHECK(text(ended, "reply") == "sub-ok");
  REQUIRE(size_of(ended, "efforts") == 1U);
  CHECK(member(ended, "efforts")->get_array().front().get_string() == "medium");
  REQUIRE(size_of(ended, "continued_by") == 1U);
  CHECK(member(ended, "continued_by")->get_array().front().get_string() == "ag-1");
  REQUIRE(size_of(ended, "subagents") == 1U);
  CHECK(text(member(ended, "subagents")->get_array().front(), "thread_id") == "ag-1");
  REQUIRE(size_of(ended, "internal_subagents") == 1U);
  CHECK(member(ended, "internal_subagents")->get_array().front().get_string() == "in-1");
  // Which copy served each skill: the main conversation's load, then the subagent's.
  REQUIRE(size_of(ended, "skills") == 2U);
  CHECK(member(ended, "skills")->get_array()[0].get_string() == "/w/skills/run");
  CHECK(member(ended, "skills")->get_array()[1].get_string() == "/w/skills/loop");
}

TEST_CASE("a Claude turn not followed ends where it yielded, its background agent still out",
          "[activities][claude][background]") {
  // T-071 B and CD on Claude: the next message goes in while the round's worker runs, as the Codex brief's
  // "within 15 s of the pre-yield report". Run 4's dispatch Stop reported the worker as a background task.
  auto       bench      = stage(at("2026-12-01T10:00:30.000Z"));
  auto const spool      = bench.folder_.root() / "yield.spool.jsonl";
  auto const transcript = bench.folder_.root() / "yield.jsonl";
  append(transcript, R"({"type":"user","isSidechain":false,"timestamp":"2026-12-01T10:00:21.500Z","uuid":"u2",)"
                     R"("message":{"role":"user","content":[{"type":"tool_result","tool_use_id":"t1","content":"launched"}]},)"
                     R"("toolUseResult":{"isAsync":true,"status":"async_launched","agentId":"ag-1"}})"
                     "\n");
  append(spool, spool_line(at("2026-12-01T10:00:20Z"), hook("UserPromptSubmit", R"(,"prompt":"Run it.","prompt_id":"pr-1")")));
  append(spool,
         spool_line(at("2026-12-01T10:00:21Z"), hook("SubagentStart", R"(,"agent_id":"ag-1","agent_type":"planar:worker")")));
  append(spool, spool_line(at("2026-12-01T10:00:25Z"),
                           hook("Stop", R"(,"stop_hook_active":false,"last_assistant_message":"Dispatched the worker.",)"
                                        R"("background_tasks":[{"id":"ag-1"}],"effort":{"level":"medium"})")));
  // The notification turn comes later; a turn not followed has ended already.
  append(spool,
         spool_line(at("2026-12-01T10:00:28Z"),
                    hook("UserPromptSubmit", R"(,"prompt":"<task-notification><task-id>ag-1</task-id></task-notification>",)"
                                             R"("prompt_id":"pr-2")")));
  bench.fake_.script_agent(bench.pane_, "claude", {backend::agent_status::idle});
  auto const input = std::format(
      R"({{"pane_id":"{}","thread_id":"{}","turn_id":"pr-1","follow":false,"claude":{{"spool":"{}","transcript":"{}"}}}})",
      bench.pane_, claude_session, spool.string(), transcript.string());
  auto const ended = parsed(bench.drive(*bench.start(driver::kind::await_turn, input)));
  INFO(glz::write_json(ended).value_or(""));
  CHECK(text(ended, "outcome") == "ok");
  CHECK(text(ended, "kind") == "pre-yield");
  CHECK(text(ended, "reply") == "Dispatched the worker.");
  REQUIRE(size_of(ended, "pending") == 1U);
  CHECK(member(ended, "pending")->get_array().front().get_string() == "ag-1");
  CHECK(size_of(ended, "continued_by") == 0U);
}

TEST_CASE("a Claude turn not followed doesn't hang when its agent delivered before it stopped",
          "[activities][claude][background]") {
  // Campaign t071-claude-20261202-5, C1: the worker's notification came mid-turn, so the turn never yielded with it
  // out. It ends at its Stop with nothing pending: not a pre-yield.
  auto       bench      = stage(at("2026-12-02T10:44:00.000Z"));
  auto const spool      = bench.folder_.root() / "mid.spool.jsonl";
  auto const transcript = bench.folder_.root() / "mid.jsonl";
  append(transcript, R"({"type":"user","isSidechain":false,"timestamp":"2026-12-02T10:42:00.000Z","uuid":"u2",)"
                     R"("message":{"role":"user","content":[{"type":"tool_result","tool_use_id":"t1","content":"launched"}]},)"
                     R"("toolUseResult":{"isAsync":true,"status":"async_launched","agentId":"ag-1"}})"
                     "\n");
  append(spool, spool_line(at("2026-12-02T10:40:32Z"), hook("UserPromptSubmit", R"(,"prompt":"Run it.","prompt_id":"pr-1")")));
  append(spool,
         spool_line(at("2026-12-02T10:42:12Z"),
                    hook("UserPromptSubmit", R"(,"prompt":"<task-notification><task-id>ag-1</task-id></task-notification>",)"
                                             R"("prompt_id":"pr-2")")));
  append(spool,
         spool_line(at("2026-12-02T10:43:25Z"),
                    hook("Stop", R"(,"stop_hook_active":false,"last_assistant_message":"Reviewed.","background_tasks":[])")));
  bench.fake_.script_agent(bench.pane_, "claude", {backend::agent_status::idle});
  auto const input = std::format(
      R"({{"pane_id":"{}","thread_id":"{}","turn_id":"pr-1","follow":false,"claude":{{"spool":"{}","transcript":"{}"}}}})",
      bench.pane_, claude_session, spool.string(), transcript.string());
  auto const ended = parsed(bench.drive(*bench.start(driver::kind::await_turn, input)));
  INFO(glz::write_json(ended).value_or(""));
  CHECK(text(ended, "outcome") == "ok");
  CHECK(text(ended, "kind") == "run-idle");
  CHECK(size_of(ended, "pending") == 0U);
}

TEST_CASE("a Claude turn waited on for its dispatch ends when its agent starts, the turn still running",
          "[activities][claude][background]") {
  // T-071 CD on Claude: D's request goes in while C's run is in flight, whether or not C's turn ever yields with its
  // worker out (campaign t071-claude-20261202-5's C1 didn't). Claude Code's own subagents don't count.
  auto       bench      = stage(at("2026-12-02T10:42:05.000Z"));
  auto const spool      = bench.folder_.root() / "dispatch.spool.jsonl";
  auto const transcript = bench.folder_.root() / "dispatch.jsonl";
  append(transcript,
         R"({"type":"user","isMeta":true,"isSidechain":false,"timestamp":"2026-12-02T10:40:40.000Z","uuid":"u3",)"
         R"("message":{"role":"user","content":[{"type":"text","text":"Base directory for this skill: /w/skills/run\n"}]}})"
         "\n");
  append(spool, spool_line(at("2026-12-02T10:40:32Z"), hook("UserPromptSubmit", R"(,"prompt":"Run it.","prompt_id":"pr-1")")));
  append(spool, spool_line(at("2026-12-02T10:41:00Z"), hook("SubagentStart", R"(,"agent_id":"in-1","agent_type":"")")));
  bench.fake_.script_agent(bench.pane_, "claude", {backend::agent_status::working});
  auto const input = std::format(
      R"({{"pane_id":"{}","thread_id":"{}","turn_id":"pr-1","dispatch":true,"claude":{{"spool":"{}","transcript":"{}"}}}})",
      bench.pane_, claude_session, spool.string(), transcript.string());
  auto const ended = parsed(bench.drive(*bench.start(driver::kind::await_turn, input), [&](std::size_t round) {
    if (round == 2) {
      append(spool,
             spool_line(at("2026-12-02T10:42:02Z"), hook("SubagentStart", R"(,"agent_id":"ag-1","agent_type":"planar:worker")")));
    }
  }));
  INFO(glz::write_json(ended).value_or(""));
  CHECK(text(ended, "outcome") == "ok");
  CHECK(text(ended, "kind") == "dispatched");
  CHECK(text(ended, "end_type") == "dispatch");
  CHECK(number(ended, "ended_at_ms") == static_cast<double>(epoch_ms(at("2026-12-02T10:42:02.000Z"))));
  REQUIRE(size_of(ended, "pending") == 1U);
  CHECK(member(ended, "pending")->get_array().front().get_string() == "ag-1");
  REQUIRE(size_of(ended, "skills") == 1U);
  CHECK(member(ended, "skills")->get_array().front().get_string() == "/w/skills/run");
}

TEST_CASE("a Claude chat isn't quiet while a subagent that started hasn't stopped, Claude Code's own included (R23)",
          "[activities][claude][quiet]") {
  auto       bench = stage(at("2026-12-01T10:01:00.000Z"));
  auto const spool = bench.folder_.root() / "own.spool.jsonl";
  append(spool, spool_line(at("2026-12-01T10:00:20Z"), hook("UserPromptSubmit", R"(,"prompt":"Go.","prompt_id":"pr-1")")));
  append(spool, spool_line(at("2026-12-01T10:00:50Z"), hook("Stop", R"(,"stop_hook_active":false,"background_tasks":[])")));
  append(spool, spool_line(at("2026-12-01T10:00:55Z"), hook("SubagentStart", R"(,"agent_id":"in-1","agent_type":"")")));
  bench.fake_.script_agent(bench.pane_, "claude", {backend::agent_status::idle});
  auto const input = std::format(R"({{"pane_id":"{}","thread_id":"{}","claude":{{"spool":"{}"}}}})", bench.pane_, claude_session,
                                 spool.string());
  auto const quiet = parsed(bench.drive(*bench.start(driver::kind::await_quiet, input), [&](std::size_t round) {
    if (round == 4) {
      append(spool, spool_line(bench.now_, hook("SubagentStop", R"(,"agent_id":"in-1","agent_type":"","background_tasks":[])")));
    }
  }));
  INFO(glz::write_json(quiet).value_or(""));
  CHECK(text(quiet, "outcome") == "ok");
  CHECK(size_of(quiet, "running") == 0U);
  CHECK(number(quiet, "quiet_at_ms") >= static_cast<double>(epoch_ms(at("2026-12-01T10:01:04.000Z"))));
}

TEST_CASE("a Claude chat is quiet only after its hooks have been silent a moment (R23)", "[activities][claude][quiet]") {
  // Seen live (2.1.334): Claude Code's own subagents fire no SubagentStart, and their SubagentStop came up to 0.8 s
  // after the turn's Stop.
  auto       bench = stage(at("2026-12-01T10:01:00.000Z"));
  auto const spool = bench.folder_.root() / "settle.spool.jsonl";
  append(spool, spool_line(at("2026-12-01T10:00:20Z"), hook("UserPromptSubmit", R"(,"prompt":"Go.","prompt_id":"pr-1")")));
  append(spool, spool_line(at("2026-12-01T10:01:00Z"), hook("Stop", R"(,"stop_hook_active":false,"background_tasks":[])")));
  bench.fake_.script_agent(bench.pane_, "claude", {backend::agent_status::idle});
  auto const input = std::format(R"({{"pane_id":"{}","thread_id":"{}","claude":{{"spool":"{}"}}}})", bench.pane_, claude_session,
                                 spool.string());
  auto const quiet = parsed(bench.drive(*bench.start(driver::kind::await_quiet, input), [&](std::size_t round) {
    if (round == 0) {
      append(spool, spool_line(bench.now_, hook("SubagentStop", R"(,"agent_id":"in-1","agent_type":"","background_tasks":[])")));
    }
  }));
  INFO(glz::write_json(quiet).value_or(""));
  CHECK(text(quiet, "outcome") == "ok");
  CHECK(number(quiet, "children_seen") == 1.0);
  CHECK(number(quiet, "quiet_at_ms") >= static_cast<double>(epoch_ms(at("2026-12-01T10:01:02.000Z"))));
}

TEST_CASE("a Claude chat is quiet once no turn runs and its latest stop reports no background task (R23)",
          "[activities][claude][quiet]") {
  auto       bench = stage(at("2026-12-01T10:01:00.000Z"));
  auto const spool = bench.folder_.root() / "quiet.spool.jsonl";
  append(spool, spool_line(at("2026-12-01T10:00:20Z"), hook("UserPromptSubmit", R"(,"prompt":"Go.","prompt_id":"pr-1")")));
  append(spool, spool_line(at("2026-12-01T10:00:50Z"),
                           hook("Stop", R"(,"stop_hook_active":false,"background_tasks":[{"id":"b1"},{"id":"b2"}])")));
  bench.fake_.script_agent(bench.pane_, "claude", {backend::agent_status::idle});
  auto const input = std::format(R"({{"pane_id":"{}","thread_id":"{}","claude":{{"spool":"{}"}}}})", bench.pane_, claude_session,
                                 spool.string());
  auto const quiet = parsed(bench.drive(*bench.start(driver::kind::await_quiet, input), [&](std::size_t round) {
    if (round == 3) {
      append(spool, spool_line(bench.now_, hook("SubagentStop", R"(,"agent_id":"b1","background_tasks":[{"id":"b2"}])")));
    } else if (round == 6) {
      append(spool, spool_line(bench.now_, hook("SubagentStop", R"(,"agent_id":"b2","background_tasks":[])")));
    }
  }));
  INFO(glz::write_json(quiet).value_or(""));
  CHECK(text(quiet, "outcome") == "ok");
  CHECK(number(quiet, "background_tasks") == 0.0);
  CHECK(number(quiet, "children_seen") == 2.0);
  CHECK(number(quiet, "quiet_at_ms") >= static_cast<double>(epoch_ms(at("2026-12-01T10:01:06.000Z"))));

  SECTION("a background task that never ends times out with needs_session") {
    auto       held       = stage(at("2026-12-01T10:01:00.000Z"));
    auto const held_spool = held.folder_.root() / "held.spool.jsonl";
    append(held_spool, spool_line(at("2026-12-01T10:00:50Z"), hook("Stop", R"(,"background_tasks":[{"id":"b1"}])")));
    held.fake_.script_agent(held.pane_, "claude", {backend::agent_status::idle});
    auto const stuck = parsed(
        held.drive(*held.start(driver::kind::await_quiet,
                               std::format(R"({{"pane_id":"{}","thread_id":"{}","timeout_ms":5000,"claude":{{"spool":"{}"}}}})",
                                           held.pane_, claude_session, held_spool.string()))));
    CHECK(text(stuck, "outcome") == "needs_session");
    CHECK(text(stuck, "reason").contains("1 background task(s) still running"));
  }
  SECTION("a Claude Code whose stops don't report background tasks can't be called quiet") {
    auto       old       = stage(at("2026-12-01T10:01:00.000Z"));
    auto const old_spool = old.folder_.root() / "old.spool.jsonl";
    append(old_spool, spool_line(at("2026-12-01T10:00:50Z"), hook("Stop", R"(,"stop_hook_active":false)")));
    old.fake_.script_agent(old.pane_, "claude", {backend::agent_status::idle});
    auto const unknown = parsed(old.drive(
        *old.start(driver::kind::await_quiet, std::format(R"({{"pane_id":"{}","thread_id":"{}","claude":{{"spool":"{}"}}}})",
                                                          old.pane_, claude_session, old_spool.string()))));
    CHECK(text(unknown, "outcome") == "driver_error");
  }
}
