// The campaign's setup and teardown steps (architecture 3.13): restore and archive the locked fixture, trust it in an
// agent's settings and switch a Codex plugin, and release the campaign by closing its chats. Everything runs in a
// temporary folder, on the fake backend and a scripted process table: nothing here touches the real settings files.
#include <catch2/catch_test_macros.hpp>
#include <glaze/json.hpp>

import centurion.engine.activity;
import impulsor.activities;
import impulsor.backend;
import impulsor.host.machine;
import std;

namespace {

namespace activities = impulsor::activities;
namespace backend    = impulsor::backend;
namespace machine    = impulsor::host::machine;

using node = glz::generic;

constexpr auto codex_config = R"(model = "gpt-6"

[projects."/Users/someone"]
trust_level = "trusted"

[plugins."planar@planar"]
enabled = true
)";

auto read_text(std::filesystem::path const& path) -> std::string {
  auto file = std::ifstream(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

auto write_text(std::filesystem::path const& path, std::string_view text) -> void {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
}

// A temporary folder holding a snapshot, the fixture's place, two settings files and the backups; a fake backend
// behind the guard; a scripted process table; and the store's answers as plain containers.
class stage {
  static inline auto next_folder = std::atomic_uint64_t{};

public:
  std::filesystem::path                                                      root;
  backend::fake                                                              fake;
  backend::owned                                                             guard{fake};
  std::chrono::system_clock::time_point                                      now{};
  std::vector<machine::process>                                              table;
  std::vector<activities::earlier_run>                                       runs;
  std::map<std::string, std::vector<activities::launched_chat>, std::less<>> chats;
  std::vector<std::string>                                                   released;
  activities::services                                                       services;

  stage()
      : root(std::filesystem::temp_directory_path() / std::format("impulsor-setup-{}-{}",
                                                                  std::chrono::steady_clock::now().time_since_epoch().count(),
                                                                  next_folder.fetch_add(1))) {
    write_text(root / "snapshot/home/a.md", "alpha\n");
    write_text(root / "snapshot/repos/w/.git/HEAD", "ref: refs/heads/main\n");
    write_text(root / "codex/config.toml", codex_config);
    write_text(root / "claude.json", R"({"numStartups": 3, "projects": {}})");
    services.terminal_      = &guard;
    services.now_           = [this] { return now; };
    services.campaign_      = "c1";
    services.fixture_       = root / "fixture";
    services.codex_config_  = root / "codex/config.toml";
    services.claude_config_ = root / "claude.json";
    services.backups_       = root / "backups";
    services.processes_     = [this] { return std::expected<std::vector<machine::process>, std::string>(table); };
    services.campaign_runs_ = [this](std::string_view) {
      return std::expected<std::vector<activities::earlier_run>, std::string>(runs);
    };
    services.registered_chats_ = [this](std::string_view run) {
      auto const found = chats.find(run);
      return std::expected<std::vector<activities::launched_chat>, std::string>(
          found == chats.end() ? std::vector<activities::launched_chat>{} : found->second);
    };
    services.adopt_workspace_  = [this](std::string_view workspace) { guard.adopt(workspace); };
    services.release_campaign_ = [this](std::string_view campaign) -> std::expected<std::size_t, std::string> {
      released.emplace_back(campaign);
      auto count = std::size_t{};
      for (auto& [run, list] : chats) {
        count += list.size();
        list.clear();
      }
      return count;
    };
  }
  ~stage() {
    auto error = std::error_code{};
    std::filesystem::remove_all(root, error);
  }
  stage(stage const&)                    = delete;
  auto operator=(stage const&) -> stage& = delete;
  stage(stage&&)                         = delete;
  auto operator=(stage&&) -> stage&      = delete;

  // Runs one activity to its end, moving the clock by each delay and calling @p between after each round.
  auto run(activities::kind which, std::string input, std::function<void()> const& between = {}) -> node {
    auto operation = activities::start(
        which, activities::request{.run_id_ = "teardown", .command_key_ = "k", .input_json_ = std::move(input)}, services);
    for (auto round = 0; round < 1000; ++round) {
      auto next = operation->advance();
      if (next.done_) {
        REQUIRE(next.done_->status_ == centurion::engine::activity::execution_status::succeeded);
        auto parsed = node{};
        REQUIRE_FALSE(glz::read_json(parsed, next.done_->result_json_.value_or("")));
        return parsed;
      }
      now += next.wait_;
      if (between) {
        between();
      }
    }
    FAIL("the activity didn't finish");
    return {};
  }

  // A chat an earlier run launched, in a workspace labelled with that run, with its agent's process running.
  auto earlier_chat(std::string const& run, std::int64_t pid) -> std::string {
    auto const ws = fake.create_workspace(std::format("impulsor-{}", run), services.fixture_);
    REQUIRE(ws.has_value());
    chats[run].push_back(activities::launched_chat{.run_id_       = run,
                                                   .chat_         = "A",
                                                   .workspace_id_ = ws->workspace_id_,
                                                   .pane_id_      = ws->pane_id_,
                                                   .pid_          = pid,
                                                   .launched_at_  = {}});
    table.push_back(machine::process{.pid_ = pid, .ppid_ = 1, .argv_ = {"codex"}, .cwd_ = services.fixture_});
    return ws->workspace_id_;
  }
};

auto text(node const& value, std::string_view key) -> std::string {
  auto const& members = value.get_object();
  auto const  found   = members.find(key);
  return found != members.end() && found->second.is_string() ? found->second.get_string() : std::string{"<absent>"};
}

auto number(node const& value, std::string_view key) -> double {
  auto const& members = value.get_object();
  auto const  found   = members.find(key);
  return found != members.end() && found->second.is_number() ? found->second.get_number() : -1.0;
}

} // namespace

TEST_CASE("a fixture is restored from its snapshot and checked against it and its listing", "[activities][fixture]") {
  auto stage = ::stage{};
  write_text(stage.root / "listing.txt",
             "# T-071\n6f6a3d4f0cd3d6a0a6c7e5f4b3b2a1908f7e6d5c4b3a29180706050403020100  home/a.md\n");
  auto const wrong = stage.run(activities::kind::fixture,
                               std::format(R"({{"action":"restore","snapshot":"{}","listing":"{}"}})",
                                           (stage.root / "snapshot").string(), (stage.root / "listing.txt").string()));
  CHECK(text(wrong, "outcome") == "needs_session");
  CHECK(number(wrong, "files") == 2.0);
  CHECK(number(wrong, "listed") == 1.0);

  // The digest of the snapshot's file passes; a second restore never overwrites.
  std::filesystem::remove_all(stage.services.fixture_);
  write_text(stage.root / "listing.txt", "b6a98d9ce9a2d9149288fa3df42d377c3e42737afdcdaf714e33c0a100b51060  home/a.md\n");
  auto const ok = stage.run(activities::kind::fixture,
                            std::format(R"({{"action":"restore","snapshot":"{}","listing":"{}"}})",
                                        (stage.root / "snapshot").string(), (stage.root / "listing.txt").string()));
  CHECK(text(ok, "outcome") == "ok");
  CHECK(read_text(stage.services.fixture_ / "home/a.md") == "alpha\n");
  auto const again = stage.run(activities::kind::fixture,
                               std::format(R"({{"action":"restore","snapshot":"{}"}})", (stage.root / "snapshot").string()));
  CHECK(text(again, "outcome") == "needs_session");
  CHECK(text(again, "reason").contains("never overwritten"));
}

TEST_CASE("a fixture is archived only once no process works in it, and never over an existing folder", "[activities][fixture]") {
  auto stage = ::stage{};
  REQUIRE(machine::copy_tree(stage.root / "snapshot", stage.services.fixture_).has_value());
  auto const input = std::format(R"({{"action":"archive","to":"{}"}})", (stage.root / "archive/fixture").string());
  stage.table.push_back(machine::process{.pid_ = 42, .ppid_ = 1, .argv_ = {"codex"}, .cwd_ = stage.services.fixture_ / "home"});
  auto const busy = stage.run(activities::kind::fixture, input);
  CHECK(text(busy, "outcome") == "needs_session");
  CHECK(busy.get_object().at("processes_inside").get_array().size() == 1U);
  CHECK(std::filesystem::exists(stage.services.fixture_));

  // An agent's own child working there blocks too.
  stage.table = {{.pid_ = 42, .ppid_ = 1, .argv_ = {"/opt/bin/codex"}, .cwd_ = stage.services.fixture_},
                 {.pid_ = 43, .ppid_ = 42, .argv_ = {"bash", "-c", "make"}, .cwd_ = stage.services.fixture_ / "repos"}};
  CHECK(stage.run(activities::kind::fixture, input).get_object().at("processes_inside").get_array().size() == 2U);

  // A shared daemon outside the fixture runs tool helpers there that outlive the chats (live, 2026-12-01: Codex's
  // app-server and its node_repl processes). They are recorded, and the fixture moves.
  stage.table = {
      {.pid_ = 500, .ppid_ = 1, .argv_ = {"/x/bin/codex", "app-server"}, .cwd_ = std::filesystem::path{"/Users/someone"}},
      {.pid_ = 501, .ppid_ = 500, .argv_ = {"/x/node_repl"}, .cwd_ = stage.services.fixture_},
      {.pid_ = 502, .ppid_ = 500, .argv_ = {"/x/node_repl"}, .cwd_ = stage.services.fixture_ / "home"}};
  auto const moved = stage.run(activities::kind::fixture, input);
  CHECK(text(moved, "outcome") == "ok");
  REQUIRE(moved.get_object().at("helpers_inside").get_array().size() == 2U);
  CHECK(moved.get_object().at("helpers_inside").get_array().front().get_string() == "501 /x/node_repl");
  CHECK(number(moved, "files") == 2.0);
  CHECK_FALSE(std::filesystem::exists(stage.services.fixture_));
  CHECK(read_text(stage.root / "archive/fixture/home/a.md") == "alpha\n");

  REQUIRE(machine::copy_tree(stage.root / "snapshot", stage.services.fixture_).has_value());
  auto const taken = stage.run(activities::kind::fixture, input);
  CHECK(text(taken, "outcome") == "needs_session");
  CHECK(std::filesystem::exists(stage.services.fixture_));
}

TEST_CASE("a fixture step acts only on the run's locked fixture", "[activities][fixture]") {
  auto stage              = ::stage{};
  stage.services.fixture_ = std::filesystem::path{};
  auto const refused      = stage.run(activities::kind::fixture, R"({"action":"archive","to":"/tmp/x"})");
  CHECK(text(refused, "outcome") == "driver_error");
  auto operation = activities::start(
      activities::kind::fixture,
      activities::request{.run_id_ = "r", .command_key_ = "k", .input_json_ = R"({"action":"restore","dir":"/"})"},
      stage.services);
  CHECK(operation->advance().done_->status_ != centurion::engine::activity::execution_status::succeeded);
}

TEST_CASE("Codex trusts the fixture and its plugin is switched off, then both are undone to the backup's bytes",
          "[activities][host_config]") {
  auto       stage = ::stage{};
  auto const set =
      stage.run(activities::kind::host_config, R"({"host":"codex","trust":true,"plugin":"planar@planar","enabled":false})");
  CHECK(text(set, "outcome") == "ok");
  auto const& members = set.get_object();
  CHECK(members.at("changed").get_boolean());
  CHECK_FALSE(members.at("before").get_object().at("trusted").get_boolean());
  CHECK(members.at("before").get_object().at("plugin_enabled").get_boolean());
  CHECK(members.at("after").get_object().at("trusted").get_boolean());
  CHECK_FALSE(members.at("after").get_object().at("plugin_enabled").get_boolean());
  CHECK_FALSE(members.at("matches_backup").get_boolean());
  CHECK(read_text(stage.root / "backups/c1/codex-config.toml") == codex_config);

  // A restore puts back what the backup has: the fixture untrusted and the plugin on, to the byte.
  auto const undone = stage.run(activities::kind::host_config, R"({"host":"codex","restore":true})");
  CHECK(text(undone, "outcome") == "ok");
  CHECK(undone.get_object().at("matches_backup").get_boolean());
  CHECK(undone.get_object().at("restored").get_array().size() == 2U);
  CHECK(read_text(stage.services.codex_config_) == codex_config);
  auto const nothing = stage.run(activities::kind::host_config, R"({"host":"codex","restore":true})");
  CHECK_FALSE(nothing.get_object().at("changed").get_boolean());

  auto const unknown = stage.run(activities::kind::host_config, R"({"host":"codex","plugin":"other@x","enabled":false})");
  CHECK(text(unknown, "outcome") == "needs_session");
  CHECK(read_text(stage.services.codex_config_) == codex_config);
}

TEST_CASE("a restore keeps a plugin that was off before the campaign off, and does nothing without a backup",
          "[activities][host_config]") {
  auto stage = ::stage{};
  write_text(stage.services.codex_config_, "[plugins.\"planar@planar\"]\nenabled = false\n");
  auto const nothing = stage.run(activities::kind::host_config, R"({"host":"codex","restore":true})");
  CHECK(text(nothing, "outcome") == "ok");
  CHECK_FALSE(std::filesystem::exists(stage.root / "backups/c1/codex-config.toml"));
  REQUIRE(text(stage.run(activities::kind::host_config, R"({"host":"codex","trust":true})"), "outcome") == "ok");
  REQUIRE(text(stage.run(activities::kind::host_config, R"({"host":"codex","plugin":"planar@planar","enabled":true})"),
               "outcome") == "ok");
  auto const undone = stage.run(activities::kind::host_config, R"({"host":"codex","restore":true})");
  CHECK(undone.get_object().at("matches_backup").get_boolean());
  CHECK(impulsor::host::machine::codex_plugin_enabled(read_text(stage.services.codex_config_), "planar@planar") == false);
}

TEST_CASE("Claude Code trusts the fixture and forgets it again", "[activities][host_config]") {
  auto       stage = ::stage{};
  auto const set   = stage.run(activities::kind::host_config, R"({"host":"claude","trust":true})");
  CHECK(text(set, "outcome") == "ok");
  CHECK(machine::claude_trusted(read_text(stage.services.claude_config_), stage.services.fixture_.string()));
  auto const undone = stage.run(activities::kind::host_config, R"({"host":"claude","restore":true})");
  CHECK(text(undone, "outcome") == "ok");
  CHECK_FALSE(read_text(stage.services.claude_config_).contains(stage.services.fixture_.string()));
  auto operation = activities::start(activities::kind::host_config,
                                     activities::request{.run_id_      = "r",
                                                         .command_key_ = "k",
                                                         .input_json_  = R"({"host":"claude","plugin":"x@y","enabled":false})"},
                                     stage.services);
  CHECK(operation->advance().done_->status_ != centurion::engine::activity::execution_status::succeeded);
}

TEST_CASE("a release closes each earlier run's workspace, waits for its agents to exit, then releases (R23)",
          "[activities][release]") {
  auto stage          = ::stage{};
  stage.runs          = {{.run_id_ = "probe", .outcome_ = "completed"},
                         {.run_id_ = "a", .outcome_ = "needs_session"},
                         {.run_id_ = "teardown", .outcome_ = std::nullopt}};
  auto const probe_ws = stage.earlier_chat("probe", 101);
  auto const a_ws     = stage.earlier_chat("a", 102);
  auto       rounds   = 0;
  auto const result   = stage.run(activities::kind::release, "{}", [&] {
    if (++rounds == 2) {
      stage.table.clear(); // the agents exit a little after their terminals close
    }
  });
  CHECK(text(result, "outcome") == "ok");
  CHECK(number(result, "released_chats") == 2.0);
  CHECK(stage.released == std::vector<std::string>{"c1"});
  CHECK(result.get_object().at("workspaces").get_array().size() == 2U);
  CHECK(result.get_object().at("waited_for").get_array().size() == 2U);
  auto const calls = stage.fake.calls();
  CHECK(std::ranges::count(calls, std::format("close_workspace {}", probe_ws)) == 1);
  CHECK(std::ranges::count(calls, std::format("close_workspace {}", a_ws)) == 1);
  CHECK(std::ranges::none_of(calls, [](auto const& call) { return call.starts_with("kill"); }));
}

TEST_CASE("a release refuses while a run is going, and leaves a workspace whose ID another took", "[activities][release]") {
  auto stage = ::stage{};
  stage.runs = {{.run_id_ = "a", .outcome_ = std::nullopt}, {.run_id_ = "teardown", .outcome_ = std::nullopt}};
  stage.earlier_chat("a", 102);
  auto const going = stage.run(activities::kind::release, "{}");
  CHECK(text(going, "outcome") == "needs_session");
  CHECK(text(going, "reason").contains("hasn't ended"));
  CHECK(stage.released.empty());

  stage.runs.front().outcome_ = "completed";
  stage.fake.set_workspace_label(stage.chats["a"].front().workspace_id_, "someone-else");
  auto const reused = stage.run(activities::kind::release, "{}");
  CHECK(text(reused, "outcome") == "needs_session");
  CHECK(text(reused, "reason").contains("isn't touched"));
  CHECK(std::ranges::none_of(stage.fake.calls(), [](auto const& call) { return call.starts_with("close_workspace"); }));
  CHECK(stage.released.empty());
}

TEST_CASE("a release whose agents outlive their terminals keeps the campaign registered", "[activities][release]") {
  auto stage = ::stage{};
  stage.runs = {{.run_id_ = "a", .outcome_ = "completed"}};
  stage.earlier_chat("a", 102);
  auto const result = stage.run(activities::kind::release, R"({"timeout_ms":3000})");
  CHECK(text(result, "outcome") == "needs_session");
  CHECK(result.get_object().at("still_running").get_array().size() == 1U);
  CHECK(stage.released.empty());

  // Run again once they're gone: the closed workspace reads as closed, and the campaign is released.
  stage.table.clear();
  auto const again = stage.run(activities::kind::release, "{}");
  CHECK(text(again, "outcome") == "ok");
  CHECK(text(again.get_object().at("workspaces").get_array().front(), "state") == "already_closed");
}
