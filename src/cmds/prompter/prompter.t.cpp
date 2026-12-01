// The prompter binary's commands. `run` is exercised end to end: real activities over the fake backend, a synthetic
// Codex rollout, the engine runtime and prompter's tables, with outcomes as exit codes (design 3.5, R8, R13, R22).
#include <catch2/catch_test_macros.hpp>

import centurion.engine.runtime;
import centurion.engine.store;
import centurion.engine.workflow;
import prompter.backend;
import prompter.cmd.prompter.application;
import prompter.store;
import std;

namespace {

namespace app     = prompter::cmd::prompter;
namespace rt      = centurion::engine::runtime;
namespace backend = prompter::backend;
namespace store   = prompter::store;
namespace engine  = centurion::engine::store;

auto run_app(app::environment env, std::vector<std::string> words) -> std::tuple<int, std::string, std::string> {
  auto application = app::make_application(std::move(env));
  REQUIRE(application.has_value());
  auto argv = std::vector<char const*>{"prompter"};
  for (auto const& word : words) {
    argv.push_back(word.c_str());
  }
  auto out  = std::ostringstream{};
  auto err  = std::ostringstream{};
  auto code = application->run(std::span<char const* const>(argv), out, err);
  return {code, out.str(), err.str()};
}

// A UUIDv7 created now: a thread Codex would have created at launch.
auto thread_now() -> std::string {
  auto const ms = static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
  return std::format("{:08x}-{:04x}-7000-8000-{:012x}", ms >> 16U, ms & 0xffffU, ms);
}

auto stamp(std::chrono::system_clock::time_point at) -> std::string {
  return std::format("{:%Y-%m-%dT%H:%M:%S}Z", std::chrono::floor<std::chrono::milliseconds>(at));
}

// A folder with scenarios, their configuration, a sessions folder and a database, and a fake herdr.
class workspace {
  std::filesystem::path _root;

public:
  std::shared_ptr<backend::fake> fake = std::make_shared<backend::fake>();

  workspace()
      : _root(std::filesystem::temp_directory_path() /
              std::format("prompter-app-{}", std::chrono::steady_clock::now().time_since_epoch().count())) {
    std::filesystem::create_directories(_root / "e2e");
    std::filesystem::create_directories(_root / "sessions" / "2026" / "11" / "29");
    write("e2e/config.json",
          R"({"campaign":"${CAMPAIGN}","fixture":{"dir":"/FIXTURE","launch":"codex -s workspace-write -a on-request"},)"
          R"("host":{"kind":"codex","require":{"source":"vscode","originator":"codex-tui","cli_version":"0.172.0"}},)"
          R"json("precheck":{"status":{"server":"Local background server","permissions":"Workspace (Ask for approval)"}},)json"
          R"("isolation":{"opening_context_excludes":[]},"vars":{},"resume":null})");
    write("e2e/first.lua", R"(local A = chat("A")
A:launch()
local t = A:turn(A:send("Hello.", { step = "A1" }))
expect_kind(t, "run-idle")
workflow.complete(json.encode({ outcome = "completed" }))
)");
    write("e2e/second.lua", R"(precondition({ scenario = "e2e/first", outcome = "completed" })
workflow.complete(json.encode({ outcome = "completed" }))
)");
  }
  ~workspace() {
    auto error = std::error_code{};
    std::filesystem::remove_all(_root, error);
  }
  workspace(workspace const&)                    = delete;
  auto operator=(workspace const&) -> workspace& = delete;
  workspace(workspace&&)                         = delete;
  auto operator=(workspace&&) -> workspace&      = delete;

  auto write(std::string_view relative, std::string_view text) const -> void {
    std::ofstream(_root / relative, std::ios::binary) << text;
  }
  [[nodiscard]] auto path(std::string_view relative) const -> std::string {
    return (_root / relative).string();
  }
  [[nodiscard]] auto database() const -> std::string {
    return path("prompter.db");
  }

  [[nodiscard]] auto environment() const -> app::environment {
    auto env              = app::environment{};
    env.open_terminal_    = [fake = fake]() -> std::expected<std::shared_ptr<backend::terminal>, std::string> { return fake; };
    env.sessions_         = _root / "sessions";
    env.sessions_max_age_ = std::nullopt;
    env.timing_.poll_     = std::chrono::milliseconds{10};
    env.timing_.status_settle_   = std::chrono::milliseconds{10};
    env.timing_.status_keys_     = std::chrono::milliseconds{10};
    env.timing_.status_render_   = std::chrono::milliseconds{10};
    env.timing_.ready_timeout_   = std::chrono::seconds{5};
    env.timing_.confirm_timeout_ = std::chrono::seconds{5};
    env.variable_                = [](std::string_view) -> std::optional<std::string> { return std::nullopt; };
    return env;
  }

  // Scripts pane @p pane as a Codex chat that becomes ready, and writes its thread's rollout with one turn that
  // starts a moment from now, so the first send opens it.
  auto ready_chat(std::string_view pane, bool overlay = false) const -> void {
    auto const thread = thread_now();
    fake->script_agent(pane, "codex", {backend::agent_status::working, backend::agent_status::idle});
    fake->script_screens(pane, backend::read_source::visible,
                         {overlay ? "Would you like to run the following command?\n› 1. Yes, just this once" : "› "});
    fake->script_screens(
        pane, backend::read_source::recent,
        {std::format("› /status\n  >_ OpenAI Codex (v0.172.0)\n  Server:       Local background server\n"
                     "  Directory:    /FIXTURE\n  Permissions:  Workspace (Ask for approval)\n  Session:      {}\n",
                     thread)});
    fake->script_processes(backend::processes{
        .pane_id_    = std::string(pane),
        .shell_pid_  = 100,
        .foreground_ = {backend::process{.pid_ = 4242, .name_ = "codex", .argv_ = {"codex"}, .cwd_ = "/FIXTURE"}}});
    auto const wall = std::chrono::system_clock::now();
    write(
        std::format("sessions/2026/11/29/rollout-2026-11-29T05-00-00-{}.jsonl", thread),
        std::format(
            R"({{"timestamp":"{}","type":"session_meta","payload":{{"id":"{}","source":"vscode","originator":"codex-tui","cli_version":"0.172.0","cwd":"/FIXTURE"}}}}
{{"timestamp":"{}","type":"event_msg","payload":{{"type":"task_started","turn_id":"t1"}}}}
{{"timestamp":"{}","type":"event_msg","payload":{{"type":"task_complete","turn_id":"t1","last_agent_message":"Hi."}}}}
)",
            stamp(wall), thread, stamp(wall + std::chrono::seconds{2}), stamp(wall + std::chrono::milliseconds{2500})));
  }

  auto run(std::string_view scenario, std::string_view campaign) const -> std::tuple<int, std::string, std::string> {
    return run_app(environment(),
                   {"--database", database(), "run", path(scenario), "--set", std::format("CAMPAIGN={}", campaign)});
  }
};

auto latest(workspace const& space, std::string_view campaign, std::string_view scenario) -> std::optional<store::run_record> {
  auto tables = store::tables::open(space.database());
  REQUIRE(tables.has_value());
  auto found = tables->latest_run(campaign, scenario, "");
  REQUIRE(found.has_value());
  return *found;
}

auto failed_with(std::string error_json) -> engine::workflow_run {
  auto run        = engine::workflow_run{};
  run.status_     = engine::run_status::failed;
  run.error_json_ = std::move(error_json);
  return run;
}

} // namespace

TEST_CASE("prompter version names this build and the engine it links", "[prompter][version]") {
  auto const [code, out, err] = run_app(app::environment{}, {"version"});
  CHECK(code == 0);
  CHECK(out.starts_with(std::format("prompter {}\n", app::version())));
  CHECK(out.contains("\ncenturion-engine "));
  CHECK(out.contains(std::format("\nscenarios {}\n", app::scenario_engine_version)));
}

TEST_CASE("the linked engine serves the scenario surface, with json and regex", "[prompter][engine]") {
  auto host = rt::runtime::open(rt::runtime_options{.database_ = {.path_ = ":memory:"}});
  REQUIRE(host.has_value());
  auto const checked = rt::check_script(*host,
                                        R"(local input = json.decode(workflow.input())
workflow.complete(json.encode({found = regex.find(input.text, "b+") ~= nil, keys = input.keys})))",
                                        app::scenario_engine_version, R"({"text":"abbbc","keys":[2,1]})");
  REQUIRE(checked.has_value());
  CHECK(checked->status_ == centurion::engine::workflow::evaluation_status::completed);
  CHECK(checked->result_json_ == R"({"found":true,"keys":[2,1]})");
}

TEST_CASE("a run's outcome comes from its engine record (design 3.5)", "[prompter][outcome]") {
  auto completed         = engine::workflow_run{};
  completed.status_      = engine::run_status::completed;
  completed.result_json_ = R"({"outcome":"completed"})";
  CHECK(app::run_outcome(completed).first == store::outcome::completed);
  completed.result_json_ = R"({"done":true})";
  CHECK(app::run_outcome(completed).first == store::outcome::crash);

  auto const stopped =
      app::run_outcome(failed_with(R"({"code":"stopped","outcome":"blocked","reason":"A2: approval","retryable":false})"));
  CHECK(stopped.first == store::outcome::blocked);
  CHECK(stopped.second == "A2: approval");
  CHECK(app::run_outcome(failed_with(R"({"code":"resource_exhausted","ceiling":"attempt_ceiling","limit":16,"message":"m"})"))
            .first == store::outcome::driver_error);
  CHECK(app::run_outcome(failed_with(R"({"code":"lua_runtime_error","message":"Lua workflow evaluation failed"})")).first ==
        store::outcome::crash);
  auto diverged    = engine::workflow_run{};
  diverged.status_ = engine::run_status::nondeterministic;
  CHECK(app::run_outcome(diverged).first == store::outcome::nondeterministic);
}

TEST_CASE("configuration placeholders come from --set, then the environment, escaped for JSON", "[prompter][config]") {
  auto const env = [](std::string_view name) -> std::optional<std::string> {
    return name == "HOME_DIR" ? std::optional<std::string>{"/home/x"} : std::nullopt;
  };
  auto const filled = app::fill_placeholders(R"({"a":"${A}","b":"${HOME_DIR}/f"})", {{"A", R"(say "hi")"}}, env);
  REQUIRE(filled.has_value());
  CHECK(*filled == R"({"a":"say \"hi\"","b":"/home/x/f"})");
  auto const missing = app::fill_placeholders(R"({"a":"${NOPE}"})", {}, env);
  REQUIRE_FALSE(missing.has_value());
  CHECK(missing.error() == "NOPE");
}

TEST_CASE("prompter run drives a scenario on the fake backend, records it, and exits with its outcome", "[prompter][run]") {
  auto const space = workspace{};
  // Run 1 opens workspace w1 and the chat's tab, pane p2.
  space.ready_chat("p2");
  auto const [code, out, err] = space.run("e2e/first.lua", "c1");
  INFO(out << err);
  CHECK(code == 0);
  CHECK(out.contains(" completed\n"));
  auto const first = latest(space, "c1", "e2e/first");
  REQUIRE(first.has_value());
  CHECK(first->outcome_ == store::outcome::completed);
  {
    auto tables = store::tables::open(space.database());
    REQUIRE(tables.has_value());
    auto const chats = tables->chats(first->run_id_);
    REQUIRE(chats.has_value());
    REQUIRE(chats->size() == 1U);
    CHECK(chats->front().chat_ == "A");
    CHECK(chats->front().pane_id_ == "p2");
    CHECK(chats->front().pid_ == 4242);
  }
  // R8: the chat is left running.
  CHECK(std::ranges::none_of(space.fake->calls(), [](auto const& call) { return call.starts_with("close"); }));

  // A scenario that requires it runs (R22).
  auto const [second, second_out, second_err] = space.run("e2e/second.lua", "c1");
  INFO(second_out << second_err);
  CHECK(second == 0);

  // A later, blocked run of the first scenario revokes the precondition. It opens w3 and p4.
  space.ready_chat("p4", true);
  auto const [blocked, blocked_out, blocked_err] = space.run("e2e/first.lua", "c1");
  INFO(blocked_out << blocked_err);
  CHECK(blocked == 4);
  CHECK(blocked_out.contains(" blocked: A.launch: blocked"));
  CHECK(latest(space, "c1", "e2e/first")->outcome_ == store::outcome::blocked);
  auto const [revoked, revoked_out, revoked_err] = space.run("e2e/second.lua", "c1");
  CHECK(revoked == 3);
  CHECK(revoked_out.contains("needs_session: pre.e2e/first: needs_session: the latest run of e2e/first"));
}

TEST_CASE("a fixture held by another campaign isn't run until that campaign is released (R13)", "[prompter][run]") {
  auto const space = workspace{};
  space.ready_chat("p2");
  REQUIRE(std::get<0>(space.run("e2e/first.lua", "c1")) == 0);
  auto const [locked, locked_out, locked_err] = space.run("e2e/second.lua", "c2");
  CHECK(locked == 3);
  CHECK(locked_err.contains("fixture /FIXTURE is locked by campaign c1"));
  CHECK_FALSE(latest(space, "c2", "e2e/second").has_value()); // nothing was started

  auto const [released, released_out, released_err] =
      run_app(space.environment(), {"--database", space.database(), "release", "c1"});
  CHECK(released == 0);
  CHECK(released_out.contains("released campaign c1: 1 chat(s)"));
  // Now c2 may use the fixture; its precondition has no run of e2e/first in c2.
  auto const [after, after_out, after_err] = space.run("e2e/second.lua", "c2");
  CHECK(after == 3);
  CHECK(after_out.contains("no run of e2e/first in campaign c2"));
}

TEST_CASE("prompter run refuses a configuration with a placeholder it can't fill", "[prompter][run]") {
  auto const space = workspace{};
  auto const [code, out, err] =
      run_app(space.environment(), {"--database", space.database(), "run", space.path("e2e/first.lua")});
  CHECK(code == 2);
  CHECK(err.contains("needs CAMPAIGN"));
}

TEST_CASE("prompter doctor checks the engine, the tables, the backend and the sessions folder", "[prompter][doctor]") {
  auto const space            = workspace{};
  auto const [code, out, err] = run_app(space.environment(), {"--database", space.database(), "doctor"});
  INFO(out);
  CHECK(code == 0);
  CHECK(out.contains("ok   engine serves the scenario surface: lua-5.5-v5"));
  CHECK(out.contains("ok   terminal backend: fake protocol 0"));
  CHECK(out.contains("ok   registered chats: 0"));

  auto env           = space.environment();
  env.open_terminal_ = []() -> std::expected<std::shared_ptr<backend::terminal>, std::string> {
    return std::unexpected("no herdr socket");
  };
  env.sessions_                                  = space.path("missing");
  auto const [failing, failing_out, failing_err] = run_app(env, {"--database", space.database(), "doctor"});
  CHECK(failing == 2);
  CHECK(failing_out.contains("FAIL terminal backend: no herdr socket"));
  CHECK(failing_out.contains("FAIL codex sessions"));
}
