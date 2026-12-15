// The impulsor binary's commands. `run` is exercised end to end: real activities over the fake backend, a synthetic
// Codex rollout, the engine runtime and impulsor's tables, with outcomes as exit codes (docs/cli.md, R8, R13, R22).
#include <catch2/catch_test_macros.hpp>
#include <glaze/json.hpp>

import centurion.engine.runtime;
import centurion.engine.store;
import centurion.engine.workflow;
import impulsor.backend;
import impulsor.host.claude;
import impulsor.host.machine;
import impulsor.cmd.impulsor.application;
import impulsor.session;
import impulsor.store;
import std;

namespace {

namespace app     = impulsor::cmd::impulsor;
namespace rt      = centurion::engine::runtime;
namespace backend = impulsor::backend;
namespace store   = impulsor::store;
namespace engine  = centurion::engine::store;

auto run_app(app::environment env, std::vector<std::string> words) -> std::tuple<int, std::string, std::string> {
  auto application = app::make_application(std::move(env));
  REQUIRE(application.has_value());
  auto argv = std::vector<char const*>{"impulsor"};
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
  std::filesystem::path                               _root;
  std::shared_ptr<std::map<std::string, std::string>> _threads = std::make_shared<std::map<std::string, std::string>>();

public:
  std::shared_ptr<backend::fake> fake_ = std::make_shared<backend::fake>();

  workspace()
      : _root(std::filesystem::temp_directory_path() /
              std::format("impulsor-app-{}", std::chrono::steady_clock::now().time_since_epoch().count())) {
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
    write("e2e/probe.lua", R"(local P = chat("P", { grade = false })
P:launch()
P:turn(P:send("Report PLANAR_HOME.", { step = "P1" }))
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
  [[nodiscard]] auto root() const -> std::filesystem::path const& {
    return _root;
  }
  [[nodiscard]] auto database() const -> std::string {
    return path("impulsor.db");
  }

  [[nodiscard]] auto environment() const -> app::environment {
    auto env              = app::environment{};
    env.open_terminal_    = [fake = fake_]() -> std::expected<std::shared_ptr<backend::terminal>, std::string> { return fake; };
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

  // Scripts pane @p pane as a Codex chat that becomes ready. Like Codex, it creates its thread and rollout when it is
  // launched, and opens a turn starting a moment later when it is sent a prompt, so a run may launch and send any
  // time after this.
  auto ready_chat(std::string_view pane, bool overlay = false, std::string_view directory = "/FIXTURE") const -> void {
    fake_->script_agent(pane, "codex", {backend::agent_status::working, backend::agent_status::idle});
    fake_->script_screens(pane, backend::read_source::visible,
                          {overlay ? "Would you like to run the following command?\n› 1. Yes, just this once" : "› "});
    fake_->script_processes(backend::processes{
        .pane_id_    = std::string(pane),
        .shell_pid_  = 100,
        .foreground_ = {backend::process{.pid_ = 4242, .name_ = "codex", .argv_ = {"codex"}, .cwd_ = std::string(directory)}}});
    auto const rollout = std::make_shared<std::filesystem::path>();
    fake_->on_call("run", pane, [this, pane = std::string(pane), directory = std::string(directory), rollout] {
      auto const thread = thread_now();
      _threads->insert_or_assign(pane, thread);
      fake_->script_screens(pane, backend::read_source::recent,
                            {std::format("› /status\n  >_ OpenAI Codex (v0.172.0)\n  Server:       Local background server\n"
                                         "  Directory:    {}\n  Permissions:  Workspace (Ask for approval)\n  Session:      {}\n",
                                         directory, thread)});
      *rollout = _root / std::format("sessions/2026/11/29/rollout-2026-11-29T05-00-00-{}.jsonl", thread);
      std::ofstream(*rollout, std::ios::binary) << std::format(
          R"({{"timestamp":"{}","type":"session_meta","payload":{{"id":"{}","source":"vscode","originator":"codex-tui","cli_version":"0.172.0","cwd":"{}"}}}}
)",
          stamp(std::chrono::system_clock::now()), thread, directory);
    });
    fake_->on_call("prompt", pane, [rollout] {
      auto const wall = std::chrono::system_clock::now();
      std::ofstream(*rollout, std::ios::binary | std::ios::app) << std::format(
          R"({{"timestamp":"{}","type":"event_msg","payload":{{"type":"task_started","turn_id":"t1"}}}}
{{"timestamp":"{}","type":"event_msg","payload":{{"type":"task_complete","turn_id":"t1","last_agent_message":"Hi."}}}}
)",
          stamp(wall + std::chrono::seconds{2}), stamp(wall + std::chrono::milliseconds{2500}));
    });
  }

  // The thread the chat in @p pane created when it was launched.
  [[nodiscard]] auto thread(std::string_view pane) const -> std::string {
    return _threads->at(std::string(pane));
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

TEST_CASE("impulsor version names this build and the engine it links", "[impulsor][version]") {
  auto const [code, out, err] = run_app(app::environment{}, {"version"});
  CHECK(code == 0);
  CHECK(out.starts_with(std::format("impulsor {}\n", app::version())));
  CHECK(out.contains("\ncenturion-engine "));
  CHECK(out.contains(std::format("\nscenarios {}\n", app::scenario_engine_version)));
}

TEST_CASE("the linked engine serves the scenario surface, with json and regex", "[impulsor][engine]") {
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

TEST_CASE("a run's outcome comes from its engine record (architecture 3.5)", "[impulsor][outcome]") {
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

TEST_CASE("configuration placeholders come from --set, then the environment, escaped for JSON", "[impulsor][config]") {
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

TEST_CASE("impulsor run drives a scenario on the fake backend, records it, and exits with its outcome", "[impulsor][run]") {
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
  CHECK(std::ranges::none_of(space.fake_->calls(), [](auto const& call) { return call.starts_with("close"); }));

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

TEST_CASE("a local run drives a fresh scenario through its selected host and leaves a settled record", "[impulsor][run][local]") {
  auto const space = workspace{};
  space.ready_chat("p2");
  auto env           = space.environment();
  env.database_      = space.path("fixture-registry.db");
  env.open_terminal_ = []() -> std::expected<std::shared_ptr<backend::terminal>, std::string> {
    FAIL("the local command opened herdr");
    return std::unexpected("herdr should be unused");
  };
  env.open_local_             = [&space] { return std::make_unique<impulsor::session::terminal_host>(*space.fake_); };
  auto const [code, out, err] = run_app(
      env, {"--database", space.database(), "run", space.path("e2e/first.lua"), "--backend", "local", "--set", "CAMPAIGN=local"});
  INFO(out << err);
  REQUIRE(code == 0);
  REQUIRE(out.contains(" completed\n"));
  auto const first = latest(space, "local", "e2e/first");
  REQUIRE(first.has_value());
  CHECK(first->outcome_ == store::outcome::completed);
  auto runtime = rt::runtime::open(rt::runtime_options{.database_ = {.path_ = space.database()}});
  REQUIRE(runtime.has_value());
  auto const run = runtime->workflows().run(first->run_id_);
  REQUIRE(run.has_value());
  REQUIRE(run->has_value());
  CHECK_FALSE((*run)->auto_resume_);
  auto const grants = runtime->workflows().grants(first->run_id_);
  REQUIRE(grants.has_value());
  CHECK(std::ranges::none_of(*grants, [](auto const& grant) { return grant.capability_ == "impulsor.machine"; }));
  auto tables = store::tables::open(space.database());
  REQUIRE(tables.has_value());
  auto const registered = tables->registered_chats();
  REQUIRE(registered.has_value());
  CHECK(registered->empty());
  auto fixture_registry = store::tables::open(env.database_);
  REQUIRE(fixture_registry.has_value());
  auto const held = fixture_registry->lock_fixture(
      "/FIXTURE", "next-campaign", std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now()));
  REQUIRE(held.has_value());
  CHECK_FALSE(held->has_value());
  auto const [exported, evidence, export_err] = run_app(env, {"--database", space.database(), "export", first->run_id_});
  INFO(export_err);
  REQUIRE(exported == 0);
  CHECK(evidence.contains(R"("author":"backend:local")"));
}

TEST_CASE("local selections refuse unavailable or incompatible work before opening a database", "[impulsor][run][local]") {
  auto const space   = workspace{};
  auto       env     = space.environment();
  env.open_terminal_ = []() -> std::expected<std::shared_ptr<backend::terminal>, std::string> {
    FAIL("the rejected command opened herdr");
    return std::unexpected("herdr should be unused");
  };
  auto       rejection = std::string_view{};
  auto       words     = std::vector<std::string>{"--database", space.database(), "run",   space.path("e2e/first.lua"),
                                                  "--backend",  "local",          "--set", "CAMPAIGN=local"};
  auto const use_fake  = [&] {
    env.open_local_ = [&] { return std::make_unique<impulsor::session::terminal_host>(*space.fake_); };
  };

  SECTION("unknown backend") {
    words[5]  = "missing";
    rejection = "choose herdr or local";
  }
  SECTION("build lacks the backend") {
    rejection = "does not have a local terminal backend";
  }
  SECTION("database is implicit") {
    use_fake();
    env.database_ = space.database();
    words.erase(words.begin(), words.begin() + 2);
    rejection = "requires --database with a new database path";
  }
  SECTION("configuration reuses another session") {
    use_fake();
    space.write("e2e/config.json", R"({"campaign":"local","fixture":{"dir":"/FIXTURE"},"resume":{"bindings_of":"other"}})");
    rejection = "cannot resume or reuse an earlier session";
  }
  SECTION("campaign command") {
    words     = {"--database", space.database(), "campaign", space.path("e2e"), "--backend", "local"};
    rejection = "cannot run a campaign";
  }

  auto const [code, out, err] = run_app(env, std::move(words));
  INFO(out << err);
  CHECK(code == 2);
  CHECK(err.contains(rejection));
  CHECK_FALSE(std::filesystem::exists(space.database()));
}

TEST_CASE("a local run leaves an existing or interrupted database untouched", "[impulsor][run][local]") {
  auto const space    = workspace{};
  auto       env      = space.environment();
  env.database_       = space.path("fixture-registry.db");
  env.open_local_     = [&space] { return std::make_unique<impulsor::session::terminal_host>(*space.fake_); };
  auto protected_file = std::string_view{"impulsor.db"};
  SECTION("a database already exists") {
  }
  SECTION("an earlier SQLite journal occupies the path") {
    protected_file = "impulsor.db-journal";
  }
  space.write(protected_file, "untouched");
  auto const [code, out, err] = run_app(
      env, {"--database", space.database(), "run", space.path("e2e/first.lua"), "--backend", "local", "--set", "CAMPAIGN=local"});
  INFO(out << err);
  CHECK(code == 2);
  CHECK(err.contains("needs a new database path"));
  auto       input = std::ifstream{space.path(protected_file)};
  auto const text  = std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
  CHECK(text == "untouched");
  auto fixture_registry = store::tables::open(env.database_);
  REQUIRE(fixture_registry.has_value());
  auto const held = fixture_registry->lock_fixture(
      "/FIXTURE", "next-campaign", std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now()));
  REQUIRE(held.has_value());
  CHECK_FALSE(held->has_value());
}

TEST_CASE("a local run respects a herdr campaign's lock in the shared registry", "[impulsor][run][local]") {
  auto const space = workspace{};
  auto       env   = space.environment();
  env.database_    = space.database();
  env.open_local_  = [&space] { return std::make_unique<impulsor::session::terminal_host>(*space.fake_); };
  space.write("e2e/empty.lua", R"(workflow.complete(json.encode({ outcome = "completed" })))");
  auto const [herdr_code, herdr_out, herdr_err] =
      run_app(env, {"run", space.path("e2e/empty.lua"), "--set", "CAMPAIGN=existing-herdr"});
  INFO(herdr_out << herdr_err);
  REQUIRE(herdr_code == 0);
  auto const execution                          = space.path("local-history.db");
  auto const [local_code, local_out, local_err] = run_app(env, {"--database", execution, "run", space.path("e2e/first.lua"),
                                                                "--backend", "local", "--set", "CAMPAIGN=existing-herdr"});
  INFO(local_out << local_err);
  CHECK(local_code == 3);
  CHECK(local_err.contains("fixture /FIXTURE is locked by existing-herdr"));
  CHECK_FALSE(std::filesystem::exists(execution));
  auto fixture_registry = store::tables::open(env.database_);
  REQUIRE(fixture_registry.has_value());
  auto const held = fixture_registry->lock_fixture(
      "/FIXTURE", "next-campaign", std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now()));
  REQUIRE(held.has_value());
  CHECK(*held == "existing-herdr");
}

#if defined(IMPULSOR_VT)
TEST_CASE("doctor reports the real local backend without opening herdr", "[impulsor][local]") {
  auto const space   = workspace{};
  auto       env     = space.environment();
  env.open_local_    = app::production_environment().open_local_;
  env.open_terminal_ = []() -> std::expected<std::shared_ptr<backend::terminal>, std::string> {
    FAIL("local doctor opened herdr");
    return std::unexpected("herdr should be unused");
  };
  auto const [code, out, err] = run_app(env, {"--database", space.database(), "doctor", "--backend", "local"});
  INFO(out << err);
  CHECK(code == 0);
  CHECK(out.contains("terminal backend: libghostty-vt"));
}
#endif

TEST_CASE("a run's captures fit its byte budget: a megabyte of scrollback, read twice, completes (engine ADR-0012)",
          "[impulsor][run][budget]") {
  auto const space = workspace{};
  space.ready_chat("p2");
  // After the launch's /status read, the scrollback holds a megabyte of output above the /status lines. The engine's
  // default budget reserves 256 KiB for each attempt's result and admits 1 MiB of results for the whole run.
  auto const filler = std::string(255, 'x') + "\n";
  space.fake_->on_call("run", "p2", [&space, &filler] {
    auto big = std::string{};
    for (auto line = 0; line < 4096; ++line) {
      big += filler;
    }
    big += std::format("› /status\n  >_ OpenAI Codex (v0.172.0)\n  Server:       Local background server\n"
                       "  Directory:    /FIXTURE\n  Permissions:  Workspace (Ask for approval)\n  Session:      {}\n",
                       space.thread("p2"));
    space.fake_->script_screens("p2", backend::read_source::recent, {std::move(big)});
  });
  space.write("e2e/scrollback.lua", R"(local A = chat("A")
A:launch()
local first = A:capture({ step = "A.scrollback", lines = 5000 })
local second = A:capture({ step = "A.scrollback.again", lines = 5000 })
if #first.recent < 1048576 or #second.recent < 1048576 then
  error("the scrollback came back short", 0)
end
workflow.complete(json.encode({ outcome = "completed" }))
)");
  auto const [code, out, err] = space.run("e2e/scrollback.lua", "c1");
  INFO(out << err);
  CHECK(code == 0);
  CHECK(latest(space, "c1", "e2e/scrollback")->outcome_ == store::outcome::completed);

  auto const budget = app::scenario_budget(1000, std::chrono::minutes{360});
  CHECK(budget.attempt_ceiling_ == 1000U);
  CHECK(budget.run_deadline_ == std::chrono::minutes{360});
  // Each attempt reserves result_bytes / activity_concurrency; it must hold the largest capture herdr can answer.
  REQUIRE(budget.result_bytes_.has_value());
  REQUIRE(budget.activity_concurrency_.has_value());
  CHECK(*budget.result_bytes_ / *budget.activity_concurrency_ >= app::largest_capture_bytes);
}

TEST_CASE("a fixture held by another campaign isn't run until that campaign is released (R13)", "[impulsor][run]") {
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

TEST_CASE("impulsor campaign sets up, runs and tears down a campaign with the real steps (architecture 3.13)",
          "[impulsor][campaign]") {
  auto const space = workspace{};
  auto const root  = space.root();
  // A path holding a process ID the doctor's checks look for: the checks must match its process lines, not the path.
  auto const fixture = (root / "fixture-903").string();
  std::filesystem::create_directories(root / "camp");
  std::filesystem::create_directories(root / "snapshot/home");
  space.write("snapshot/home/a.md", "alpha\n");
  auto const codex_config = std::string{"[plugins.\"planar@planar\"]\nenabled = true\n"};
  space.write("codex.toml", codex_config);
  space.write(
      "camp/config.json",
      std::format(
          R"({{"campaign":"${{CAMPAIGN}}","fixture":{{"dir":"{}","snapshot":"{}","archive":"{}",)"
          R"("launch":"codex -s workspace-write -a on-request"}},)"
          R"("host":{{"kind":"codex","require":{{"source":"vscode","originator":"codex-tui","cli_version":"0.172.0"}}}},)"
          R"json("precheck":{{"status":{{"server":"Local background server","permissions":"Workspace (Ask for approval)"}}}},)json"
          R"("isolation":{{"opening_context_excludes":[]}},"vars":{{}},"resume":null}})",
          fixture, (root / "snapshot").string(), (root / "archive").string()));
  space.write("camp/campaign.json", R"({"runs": ["setup", "chat"], "teardown": "teardown"})");
  space.write("camp/setup.lua", R"(fixture_restore()
trust("codex", true)
plugin("planar@planar", false)
workflow.complete(json.encode({ outcome = "completed" }))
)");
  space.write("camp/chat.lua", R"(precondition({ scenario = "camp/setup", outcome = "completed" })
local A = chat("A")
A:launch()
A:turn(A:send("Hello.", { step = "A1" }))
workflow.complete(json.encode({ outcome = "completed" }))
)");
  space.write("camp/teardown.lua", R"(release_campaign()
restore_settings("codex")
fixture_archive()
workflow.complete(json.encode({ outcome = "completed" }))
)");
  auto env          = space.environment();
  env.codex_config_ = root / "codex.toml";
  // The chat's agent is running until its workspace closes.
  auto fake      = space.fake_;
  env.processes_ = [fake]() -> std::expected<std::vector<impulsor::host::machine::process>, std::string> {
    auto const calls = fake->calls();
    if (std::ranges::any_of(calls, [](auto const& call) { return call.starts_with("close_workspace"); })) {
      return std::vector<impulsor::host::machine::process>{};
    }
    return std::vector<impulsor::host::machine::process>{{.pid_ = 4242, .ppid_ = 1, .argv_ = {"codex"}, .cwd_ = std::nullopt}};
  };
  auto const campaign =
      std::vector<std::string>{"--database", space.database(), "campaign", (root / "camp").string(), "--set", "CAMPAIGN=k1"};

  // setup runs in a workspace of its own and opens none; the chat's run opens w1 and pane p2.
  space.ready_chat("p2", false, fixture);
  // The chat launches only after setup has run, which takes seconds on a loaded machine: its thread and turn must
  // still fall after the launch and the send.
  std::this_thread::sleep_for(std::chrono::milliseconds{2500});
  auto const [code, out, err] = run_app(env, campaign);
  INFO(out << err);
  REQUIRE(code == 0);
  CHECK(out.contains("== setup\n"));
  CHECK(out.contains("campaign completed: 2 run(s)"));
  CHECK(std::filesystem::exists(std::filesystem::path(fixture) / "home/a.md"));
  auto const during = [&] {
    auto in = std::ifstream(root / "codex.toml");
    return std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  }();
  CHECK(during.contains(std::format("[projects.\"{}\"]", fixture)));
  CHECK(during.contains("enabled = false"));

  // Setting up again over a fixture that still exists stops at setup; the chat isn't run again.
  auto const [again, again_out, again_err] = run_app(env, campaign);
  CHECK(again == 3);
  CHECK(again_out.contains("campaign stopped at setup"));
  CHECK_FALSE(again_out.contains("== chat"));

  auto teardown = campaign;
  teardown.emplace_back("--teardown");
  auto const [down, down_out, down_err] = run_app(env, teardown);
  INFO(down_out << down_err);
  CHECK(down == 0);
  CHECK(down_out.contains("campaign torn down"));
  CHECK(std::ranges::count(space.fake_->calls(), std::string{"close_workspace w1"}) == 1);
  auto const after = [&] {
    auto in = std::ifstream(root / "codex.toml");
    return std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  }();
  CHECK(after == codex_config);
  CHECK_FALSE(std::filesystem::exists(fixture));
  CHECK(std::filesystem::exists(root / "archive/home/a.md"));
  auto tables = store::tables::open(space.database());
  REQUIRE(tables.has_value());
  CHECK(tables->registered_chats()->empty());
  CHECK(tables->fixtures() == std::vector<std::string>{fixture});

  // After the campaign, doctor still knows its fixture and looks for processes left working there.
  auto const [clean, clean_out, clean_err] = run_app(env, {"--database", space.database(), "doctor"});
  INFO(clean_out);
  CHECK(clean_out.contains(std::format("ok   fixture {}: no leftover processes", fixture)));

  // A daemon's helper kept after its chat exited, and an agent no chat registered: warnings, not failures.
  auto left       = space.environment();
  left.processes_ = [fixture]() -> std::expected<std::vector<impulsor::host::machine::process>, std::string> {
    return std::vector<impulsor::host::machine::process>{
        {.pid_ = 900, .ppid_ = 1, .argv_ = {"/opt/codex/codex", "app-server"}, .cwd_ = std::filesystem::path("/")},
        {.pid_ = 901, .ppid_ = 900, .argv_ = {"/opt/node/node_repl"}, .cwd_ = std::filesystem::path(fixture) / "repos"},
        {.pid_ = 902, .ppid_ = 1, .argv_ = {"claude"}, .cwd_ = std::filesystem::path(fixture)},
        {.pid_ = 903, .ppid_ = 1, .argv_ = {"node_repl"}, .cwd_ = std::filesystem::path("/elsewhere")}};
  };
  auto const [warned, warned_out, warned_err] = run_app(left, {"--database", space.database(), "doctor"});
  INFO(warned_out);
  CHECK(warned == 0);
  CHECK(warned_out.contains(std::format("warn fixture {}: 2 leftover process(es); impulsor doesn't stop them", fixture)));
  CHECK(warned_out.contains("902 claude (agent's work, no registered chat)"));
  CHECK(warned_out.contains("901 /opt/node/node_repl (helper, parent 900)"));
  CHECK_FALSE(warned_out.contains("903 node_repl"));
  // A folder no recorded run used can be named.
  auto const [named, named_out, named_err] = run_app(left, {"--database", space.database(), "doctor", "--fixture", "/elsewhere"});
  CHECK(named_out.contains("warn fixture /elsewhere: 1 leftover process(es)"));
  CHECK(named_out.contains("903 node_repl (helper, parent 1)"));

  auto blind       = space.environment();
  blind.processes_ = []() -> std::expected<std::vector<impulsor::host::machine::process>, std::string> {
    return std::unexpected(std::string{"no table"});
  };
  auto const [failed, failed_out, failed_err] = run_app(blind, {"--database", space.database(), "doctor"});
  CHECK(failed == 2);
  CHECK(failed_out.contains("FAIL process table: no table"));
}

TEST_CASE("impulsor run refuses a configuration with a placeholder it can't fill", "[impulsor][run]") {
  auto const space = workspace{};
  auto const [code, out, err] =
      run_app(space.environment(), {"--database", space.database(), "run", space.path("e2e/first.lua")});
  CHECK(code == 2);
  CHECK(err.contains("needs CAMPAIGN"));
}

TEST_CASE("impulsor doctor checks the engine, the tables, the backend and the sessions folder", "[impulsor][doctor]") {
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

namespace {

auto json_lines(std::string const& text) -> std::vector<glz::generic> {
  auto result = std::vector<glz::generic>{};
  for (auto const part : std::views::split(text, '\n')) {
    auto const line = std::string(part.begin(), part.end());
    if (line.empty()) {
      continue;
    }
    auto value = glz::generic{};
    REQUIRE_FALSE(glz::read_json(value, line));
    result.push_back(std::move(value));
  }
  return result;
}

auto field(glz::generic const& value, std::string_view name) -> glz::generic const& {
  REQUIRE(value.is_object());
  auto const found = value.get_object().find(name);
  REQUIRE(found != value.get_object().end());
  return found->second;
}

auto run_id_of(std::string const& out) -> std::string {
  auto const at = out.find("run ");
  REQUIRE(at != std::string::npos);
  return out.substr(at + 4, 36);
}

} // namespace

TEST_CASE("impulsor export gives a grader the header and every step in the envelope, with notes (R14)", "[impulsor][export]") {
  auto const space = workspace{};
  space.ready_chat("p2");
  auto const [code, out, err] = space.run("e2e/first.lua", "c1");
  REQUIRE(code == 0);
  auto const run_id = run_id_of(out);

  auto const [noted, note_out, note_err] =
      run_app(space.environment(), {"--database", space.database(), "note", run_id, "A1 felt slow", "--ref", "3"});
  INFO(note_err);
  CHECK(noted == 0);
  CHECK(std::get<0>(run_app(space.environment(), {"--database", space.database(), "note", run_id, "x", "--author", "engine"})) ==
        2);
  CHECK(std::get<0>(run_app(space.environment(), {"--database", space.database(), "note", "no-such-run", "x"})) == 2);

  auto const exported_file = space.path("export.jsonl");
  auto const [exported, export_out, export_err] =
      run_app(space.environment(), {"--database", space.database(), "export", run_id, "--out", exported_file});
  INFO(export_err);
  REQUIRE(exported == 0);
  auto file  = std::ifstream(exported_file, std::ios::binary);
  auto lines = json_lines(std::string{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()});
  REQUIRE(lines.size() > 5U);

  auto const& header = lines.front();
  CHECK(field(header, "kind").get_string() == "header");
  CHECK(field(header, "run").get_string() == run_id);
  CHECK(field(header, "scenario").get_string() == "e2e/first");
  CHECK(field(header, "campaign").get_string() == "c1");
  CHECK(field(header, "outcome").get_string() == "completed");
  CHECK(field(field(header, "definition"), "source_sha256").get_string().size() == 64U);
  CHECK(field(header, "library_sha256").get_string().size() == 64U);
  CHECK(field(field(header, "backend"), "name").get_string() == "herdr");
  CHECK(field(field(field(header, "host"), "identity"), "cli_version").get_string() == "0.172.0");
  CHECK(field(header, "send_method").get_string() == "herdr agent.prompt");
  CHECK(field(header, "excluded_threads").get_array().empty());

  auto kinds = std::vector<std::string>{};
  for (auto const& entry : lines | std::views::drop(1)) {
    kinds.push_back(field(entry, "kind").get_string());
    for (auto const* name : {"seq", "t", "run", "chat", "author", "kind", "step", "refs", "data"}) {
      CHECK(entry.get_object().contains(name));
    }
  }
  for (auto const* expected : {"chat_launched", "sent", "turn_ended", "workflow.completed", "note"}) {
    INFO(expected);
    CHECK(std::ranges::find(kinds, expected) != kinds.end());
  }
  auto const sent = std::ranges::find_if(lines, [](auto const& entry) { return field(entry, "kind").get_string() == "sent"; });
  REQUIRE(sent != lines.end());
  CHECK(field(*sent, "chat").get_string() == "A");
  CHECK(field(*sent, "step").get_string() == "A1");
  CHECK(field(*sent, "author").get_string() == "backend:herdr");
  CHECK(field(field(field(*sent, "data"), "result"), "turn_id").get_string() == "t1");
  CHECK(field(*sent, "refs").get_array().size() == 1U); // the scheduling event
  auto const& note = lines.back();
  CHECK(field(note, "author").get_string() == "operator");
  CHECK(field(field(note, "data"), "text").get_string() == "A1 felt slow");
  CHECK(field(note, "refs").get_array().front().get_number() == 3.0);
}

TEST_CASE("a probe's threads are excluded from grading in its export (architecture 3.6)", "[impulsor][export]") {
  auto const space = workspace{};
  space.ready_chat("p2");
  auto const [code, out, err] = space.run("e2e/probe.lua", "c1");
  auto const thread           = space.thread("p2");
  INFO(out << err);
  REQUIRE(code == 0);
  auto const [exported, export_out, export_err] =
      run_app(space.environment(), {"--database", space.database(), "export", run_id_of(out)});
  REQUIRE(exported == 0);
  auto const lines = json_lines(export_out);
  REQUIRE_FALSE(lines.empty());
  auto const& excluded = field(lines.front(), "excluded_threads").get_array();
  REQUIRE(excluded.size() == 1U);
  CHECK(excluded.front().get_string() == thread);
  auto const sent = std::ranges::find_if(lines, [](auto const& entry) {
    return entry.get_object().contains("kind") && field(entry, "kind").get_string() == "sent";
  });
  REQUIRE(sent != lines.end());
  CHECK(field(*sent, "excluded").get_boolean());
}

TEST_CASE("exporting a run that doesn't exist is a driver error", "[impulsor][export]") {
  auto const space = workspace{};
  auto const [code, out, err] =
      run_app(space.environment(), {"--database", space.database(), "export", "01a22800-0000-7000-8000-000000000000"});
  CHECK(code == 2);
  CHECK(err.contains("no run"));
}

TEST_CASE("claude-hook appends each hook event to the spool, prints nothing and always exits 0 (architecture 3.4)",
          "[impulsor][claude]") {
  auto const space  = workspace{};
  auto       env    = space.environment();
  auto       inputs = std::deque<std::string>{
      R"({"session_id":"s1","hook_event_name":"UserPromptSubmit","prompt":"Hello.","cwd":"/FIXTURE"})",
      R"({"session_id":"s1","hook_event_name":"Stop","stop_hook_active":false,"last_assistant_message":"Hi."})",
      "not json",
  };
  env.read_input_ = [&inputs] {
    auto next = inputs.front();
    inputs.pop_front();
    return next;
  };
  auto const spool = space.path("spool.jsonl");
  for (auto round = 0; round < 3; ++round) {
    auto const [code, out, err] = run_app(env, {"claude-hook", "--spool", spool});
    CHECK(code == 0);
    CHECK(out.empty());
    CHECK(err.empty() == (round < 2));
  }
  auto       file  = std::ifstream(spool, std::ios::binary);
  auto const lines = json_lines(std::string{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()});
  REQUIRE(lines.size() == 2U);
  CHECK(field(field(lines[0], "event"), "hook_event_name").get_string() == "UserPromptSubmit");
  CHECK(field(field(lines[1], "event"), "last_assistant_message").get_string() == "Hi.");
  CHECK(field(lines[1], "received_at").get_string().ends_with("Z"));
}

TEST_CASE("claude-settings prints a settings file whose hooks run claude-hook on the run's spool", "[impulsor][claude]") {
  auto const [code, out, err] = run_app(
      app::environment{}, {"claude-settings", "--spool", "/runs/it's here/spool.jsonl", "--impulsor", "/opt/bin/impulsor"});
  REQUIRE(code == 0);
  auto settings = glz::generic{};
  REQUIRE_FALSE(glz::read_json(settings, out));
  auto const& stop = field(field(settings, "hooks"), "Stop").get_array().front();
  CHECK(field(field(stop, "hooks").get_array().front(), "command").get_string() ==
        R"('/opt/bin/impulsor' claude-hook --spool '/runs/it'\''s here/spool.jsonl')");
}

TEST_CASE("impulsor view --once draws the runs, and a run's lanes from its history (architecture 3.10)", "[impulsor][view]") {
  auto const space = workspace{};
  space.ready_chat("p2");
  auto const [code, out, err] = space.run("e2e/first.lua", "c1");
  REQUIRE(code == 0);
  auto const run_id = run_id_of(out);
  REQUIRE(std::get<0>(run_app(space.environment(), {"--database", space.database(), "note", run_id, "looked fine"})) == 0);

  auto const [listed, list_out, list_err] = run_app(space.environment(), {"--database", space.database(), "view", "--once"});
  REQUIRE(listed == 0);
  CHECK(list_out.contains("e2e/first"));
  CHECK(list_out.contains(run_id));

  auto const [shown, run_out, run_err] = run_app(
      space.environment(), {"--database", space.database(), "view", run_id, "--once", "--width", "160", "--height", "30"});
  INFO(run_out << run_err);
  REQUIRE(shown == 0);
  CHECK(run_out.contains("e2e/first"));
  CHECK(run_out.contains("launched in p2"));
  CHECK(run_out.contains("sent; turn t1"));
  CHECK(run_out.contains("turn ended run-idle"));
  CHECK(run_out.contains("note: looked fine"));
  // An engine event whose payload names an outcome is not a failed step (seen in the first live run).
  CHECK(run_out.contains("workflow.completed"));
  CHECK_FALSE(run_out.contains("[completed]"));
}

TEST_CASE("setup links impulsor onto PATH and creates its data folder, never replacing what it didn't make",
          "[impulsor][setup]") {
  auto const space   = workspace{};
  auto const install = std::filesystem::path(space.path("plugin/bin/impulsor"));
  std::filesystem::create_directories(install.parent_path());
  std::ofstream(install) << "binary";
  auto env        = space.environment();
  env.data_dir_   = space.path("data/impulsor");
  env.bin_dir_    = space.path("home-bin");
  env.executable_ = [install] { return std::optional{install}; };
  env.variable_   = [](std::string_view name) -> std::optional<std::string> {
    return name == "PATH" ? std::optional<std::string>{"/usr/bin:/bin"} : std::nullopt;
  };
  auto const link = env.bin_dir_ / "impulsor";

  auto const [code, out, err] = run_app(env, {"setup"});
  INFO(out << err);
  CHECK(code == 0);
  CHECK(std::filesystem::is_directory(env.data_dir_));
  CHECK(std::filesystem::read_symlink(link) == install);
  CHECK(out.contains("isn't on PATH"));
  CHECK(std::get<1>(run_app(env, {"setup"})).contains("(already)"));

  // An older install's link moves to this one; a foreign link or a file stays.
  std::filesystem::remove(link);
  std::filesystem::create_symlink(space.path("old-plugin/bin/impulsor"), link);
  CHECK(std::get<1>(run_app(env, {"setup"})).contains("(was "));
  CHECK(std::filesystem::read_symlink(link) == install);
  std::filesystem::remove(link);
  std::filesystem::create_symlink("/usr/local/bin/something-else", link);
  CHECK(std::get<1>(run_app(env, {"setup"})).contains("skipped"));
  CHECK(std::filesystem::read_symlink(link) == "/usr/local/bin/something-else");
  std::filesystem::remove(link);
  std::ofstream(link) << "mine";
  CHECK(std::get<1>(run_app(env, {"setup"})).contains("isn't a link"));
}

TEST_CASE("impulsor grade reproduces a real run's export, and refuses a tampered one (R14)", "[impulsor][grade]") {
  auto const space = workspace{};
  space.ready_chat("p2");
  auto const [code, out, err] = space.run("e2e/first.lua", "c1");
  REQUIRE(code == 0);
  auto const exported = space.path("export.jsonl");
  REQUIRE(std::get<0>(
              run_app(space.environment(), {"--database", space.database(), "export", run_id_of(out), "--out", exported})) == 0);

  auto const [graded, graded_out, graded_err] = run_app(space.environment(), {"grade", exported});
  INFO(graded_out << graded_err);
  CHECK(graded == 0);
  CHECK(graded_out.contains("0 failed"));
  CHECK(graded_out.contains("the export reproduces completed"));

  // Claim a different outcome in the header.
  auto text = std::string{};
  {
    auto file = std::ifstream(exported, std::ios::binary);
    text      = std::string{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
  }
  auto const at = text.find(R"("outcome":"completed")");
  REQUIRE(at != std::string::npos);
  text.replace(at, std::string_view(R"("outcome":"completed")").size(), R"("outcome":"blocked")");
  space.write("tampered.jsonl", text);
  auto const [tampered, tampered_out, tampered_err] = run_app(space.environment(), {"grade", space.path("tampered.jsonl")});
  CHECK(tampered == 1);
  CHECK(tampered_out.contains("FAIL run"));
  CHECK(std::get<0>(run_app(space.environment(), {"grade", space.path("missing.jsonl")})) == 2);
}

namespace {

// A herdr whose panes run a simulated Claude Code: it reads the --settings file the launch passes, and writes the
// hook events Claude would to the spool beside it: SessionStart at launch, UserPromptSubmit and Stop for a prompt.
// Its transcript, beside the spool, gets the prompt and the answer, each with Claude Code's version and entrypoint.
class simulated_claude final : public backend::terminal {
  backend::fake         _fake;
  std::filesystem::path _spool;
  std::filesystem::path _transcript;
  std::size_t           _prompts{};

  auto record(std::string_view body) -> void {
    std::ofstream(_transcript, std::ios::binary | std::ios::app) << body << '\n';
  }

  auto hook(std::string_view body) -> void {
    auto const line = impulsor::host::claude::spool_line(
        body, std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now()));
    std::ofstream(_spool, std::ios::binary | std::ios::app) << line.value_or("") << '\n';
  }

public:
  [[nodiscard]] auto fake() -> backend::fake& {
    return _fake;
  }
  auto ping() -> backend::result<backend::server_info> override {
    return _fake.ping();
  }
  auto create_workspace(std::string_view label, std::filesystem::path const& cwd)
      -> backend::result<backend::workspace> override {
    return _fake.create_workspace(label, cwd);
  }
  auto create_tab(std::string_view ws, std::string_view label, std::filesystem::path const& cwd)
      -> backend::result<backend::tab> override {
    return _fake.create_tab(ws, label, cwd);
  }
  auto close_tab(std::string_view tab) -> backend::result<void> override {
    return _fake.close_tab(tab);
  }
  auto close_workspace(std::string_view ws) -> backend::result<void> override {
    return _fake.close_workspace(ws);
  }
  auto workspace_label(std::string_view ws) -> backend::result<std::string> override {
    return _fake.workspace_label(ws);
  }
  auto run(std::string_view pane, std::string_view command) -> backend::result<void> override {
    auto const mark = command.find("--settings '");
    if (mark != std::string_view::npos) {
      auto settings = std::string(command.substr(mark + 12));
      settings.pop_back(); // the closing quote
      _spool =
          std::filesystem::path(settings.substr(0, settings.size() - std::string_view(".settings.json").size()) + ".spool.jsonl");
      _transcript = _spool.parent_path() / "claude-session-1.jsonl";
      hook(std::format(
          R"({{"session_id":"claude-session-1","transcript_path":"{}","cwd":"/FIXTURE","hook_event_name":"SessionStart",)"
          R"("source":"startup","model":"claude-opus-5-5"}})",
          _transcript.string()));
    }
    return _fake.run(pane, command);
  }
  auto send_text(std::string_view pane, std::string_view text) -> backend::result<void> override {
    return _fake.send_text(pane, text);
  }
  auto send_keys(std::string_view pane, std::span<std::string const> keys) -> backend::result<void> override {
    return _fake.send_keys(pane, keys);
  }
  auto prompt(std::string_view pane, std::string_view text) -> backend::result<void> override {
    ++_prompts;
    auto const quoted = std::format("\"{}\"", text);
    hook(std::format(
        R"({{"session_id":"claude-session-1","cwd":"/FIXTURE","hook_event_name":"UserPromptSubmit","prompt":{},"prompt_id":"pr-{}"}})",
        quoted, _prompts));
    record(std::format(R"({{"type":"user","isSidechain":false,"version":"2.1.333","entrypoint":"cli",)"
                       R"("message":{{"role":"user","content":{}}}}})",
                       quoted));
    record(R"({"type":"assistant","isSidechain":false,"version":"2.1.333","entrypoint":"cli",)"
           R"("message":{"role":"assistant","stop_reason":"end_turn","content":[{"type":"text","text":"Done."}]}})");
    hook(
        R"({"session_id":"claude-session-1","hook_event_name":"Stop","stop_hook_active":false,"last_assistant_message":"Done.","background_tasks":[]})");
    return _fake.prompt(pane, text);
  }
  auto read(std::string_view pane, backend::read_source source, std::optional<std::uint32_t> lines)
      -> backend::result<backend::screen> override {
    return _fake.read(pane, source, lines);
  }
  auto agent(std::string_view pane) -> backend::result<backend::agent_state> override {
    return _fake.agent(pane);
  }
  auto process_info(std::string_view pane) -> backend::result<backend::processes> override {
    return _fake.process_info(pane);
  }
};

} // namespace

TEST_CASE("impulsor run drives a Claude Code chat through its hooks, and the export grades (architecture 3.4)",
          "[impulsor][claude]") {
  auto const space = workspace{};
  std::filesystem::create_directories(space.path("claude-e2e"));
  space.write("claude-e2e/config.json",
              R"json({"campaign":"c1","fixture":{"dir":"/FIXTURE","launch":"claude"},)json"
              R"json("host":{"kind":"claude","require":{"cli_version":"2.1.333","entrypoint":"cli"}},)json"
              R"json("precheck":{},"isolation":{"opening_context_excludes":["planar:run"],"scope":"descendants"},)json"
              R"json("vars":{},"resume":null})json");
  space.write("claude-e2e/hello.lua", R"(local A = chat("A")
A:launch()
local t = A:turn(A:send("Hello, Claude.", { step = "A1" }))
expect_kind(t, "run-idle")
expect(t.reply == "Done.", "the reply is Claude's last message")
workflow.complete(json.encode({ outcome = "completed" }))
)");
  auto sim = std::make_shared<simulated_claude>();
  sim->fake().script_agent("p2", "claude", {backend::agent_status::working, backend::agent_status::idle});
  sim->fake().script_screens("p2", backend::read_source::visible,
                             {"\u2500\u2500\u2500\u2500\u2500\u2500\n\u276f \n\u2500\u2500\u2500\u2500\u2500\u2500\n"});
  sim->fake().script_processes(backend::processes{
      .pane_id_    = "p2",
      .shell_pid_  = 100,
      .foreground_ = {backend::process{.pid_ = 7, .name_ = "claude", .argv_ = {"claude"}, .cwd_ = "/FIXTURE"}}});
  auto env           = space.environment();
  env.open_terminal_ = [sim]() -> std::expected<std::shared_ptr<backend::terminal>, std::string> { return sim; };
  env.executable_    = [] { return std::optional<std::filesystem::path>{"/opt/bin/impulsor"}; };

  auto const [code, out, err] = run_app(env, {"--database", space.database(), "run", space.path("claude-e2e/hello.lua")});
  INFO(out << err);
  REQUIRE(code == 0);
  CHECK(
      std::ranges::any_of(sim->fake().calls(), [](auto const& call) { return call.starts_with("run p2 claude --settings '"); }));
  CHECK(std::ranges::none_of(sim->fake().calls(), [](auto const& call) { return call.contains("/status"); }));

  auto const exported = space.path("claude-export.jsonl");
  REQUIRE(std::get<0>(run_app(env, {"--database", space.database(), "export", run_id_of(out), "--out", exported})) == 0);
  auto const [graded, graded_out, graded_err] = run_app(env, {"grade", exported});
  INFO(graded_out);
  CHECK(graded == 0);
  auto       file   = std::ifstream(exported, std::ios::binary);
  auto       lines  = json_lines(std::string{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()});
  auto const launch = std::ranges::find_if(lines, [](auto const& line) {
    return line.get_object().contains("kind") && field(line, "kind").get_string() == "chat_launched";
  });
  REQUIRE(launch != lines.end());
  CHECK(field(field(field(*launch, "data"), "result"), "thread_id").get_string() == "claude-session-1");
  CHECK(field(field(field(*launch, "data"), "result"), "host").get_string() == "claude");
  // The export names the host that observed the turns: Claude Code, not Codex (campaign t071-claude-20261202-5).
  CHECK(field(field(lines.front(), "host"), "kind").get_string() == "claude");
  auto const ended = std::ranges::find_if(lines, [](auto const& line) {
    return line.get_object().contains("kind") && field(line, "kind").get_string() == "turn_ended";
  });
  REQUIRE(ended != lines.end());
  CHECK(field(*ended, "author").get_string() == "host:claude");
}

namespace {

// Writes a one-turn Claude scenario under @p space and returns a simulated Claude whose pane p2 becomes ready.
auto claude_hello(workspace const& space) -> std::shared_ptr<simulated_claude> {
  std::filesystem::create_directories(space.path("claude-e2e"));
  space.write("claude-e2e/config.json",
              R"json({"campaign":"c1","fixture":{"dir":"/FIXTURE","launch":"claude"},)json"
              R"json("host":{"kind":"claude","require":{"cli_version":"2.1.333","entrypoint":"cli"}},)json"
              R"json("precheck":{},"isolation":{"opening_context_excludes":[],"scope":"descendants"},)json"
              R"json("vars":{},"resume":null})json");
  space.write("claude-e2e/hello.lua", R"(local A = chat("A")
A:launch()
A:turn(A:send("Hello, Claude.", { step = "A1" }))
workflow.complete(json.encode({ outcome = "completed" }))
)");
  auto sim = std::make_shared<simulated_claude>();
  sim->fake().script_agent("p2", "claude", {backend::agent_status::working, backend::agent_status::idle});
  sim->fake().script_screens("p2", backend::read_source::visible,
                             {"\u2500\u2500\u2500\u2500\u2500\u2500\n\u276f \n\u2500\u2500\u2500\u2500\u2500\u2500\n"});
  sim->fake().script_processes(backend::processes{
      .pane_id_    = "p2",
      .shell_pid_  = 100,
      .foreground_ = {backend::process{.pid_ = 7, .name_ = "claude", .argv_ = {"claude"}, .cwd_ = "/FIXTURE"}}});
  return sim;
}

// Runs a body in @p folder as the working directory, and returns to the previous one after it.
class working_directory {
  std::filesystem::path _previous = std::filesystem::current_path();

public:
  explicit working_directory(std::filesystem::path const& folder) {
    std::filesystem::current_path(folder);
  }
  ~working_directory() {
    auto error = std::error_code{};
    std::filesystem::current_path(_previous, error);
  }
  working_directory(working_directory const&)                    = delete;
  auto operator=(working_directory const&) -> working_directory& = delete;
  working_directory(working_directory&&)                         = delete;
  auto operator=(working_directory&&) -> working_directory&      = delete;
};

} // namespace

// Campaign conductor-s2-20261203-1: with a relative database, the chat was given a relative --settings path, which
// Claude Code, started in the fixture, couldn't find ("Settings file not found"), and the launch timed out.
TEST_CASE("a relative database still gives the Claude chat an absolute settings path", "[impulsor][claude]") {
  auto const space   = workspace{};
  auto       sim     = claude_hello(space);
  auto       env     = space.environment();
  env.open_terminal_ = [sim]() -> std::expected<std::shared_ptr<backend::terminal>, std::string> { return sim; };
  env.executable_    = [] { return std::optional<std::filesystem::path>{"/opt/bin/impulsor"}; };

  auto const here             = working_directory{space.root()};
  auto const [code, out, err] = run_app(env, {"--database", "impulsor.db", "run", space.path("claude-e2e/hello.lua")});
  INFO(out << err);
  REQUIRE(code == 0);
  auto const expected = std::format("run p2 claude --settings '{}/", std::filesystem::canonical(space.root()).string());
  CHECK(std::ranges::any_of(sim->fake().calls(), [&expected](auto const& call) { return call.starts_with(expected); }));
}

// The environment's database ($IMPULSOR_DATABASE, else impulsor.db in the data folder) is the default when no
// --database is given; it used to be impulsor.db in the working directory whatever the environment said.
TEST_CASE("a run with no --database option uses the environment's database", "[impulsor][run]") {
  auto const space   = workspace{};
  auto       sim     = claude_hello(space);
  auto       env     = space.environment();
  env.open_terminal_ = [sim]() -> std::expected<std::shared_ptr<backend::terminal>, std::string> { return sim; };
  env.executable_    = [] { return std::optional<std::filesystem::path>{"/opt/bin/impulsor"}; };
  env.database_      = space.root() / "data" / "impulsor.db";
  std::filesystem::create_directories(space.root() / "data");

  auto const [code, out, err] = run_app(env, {"run", space.path("claude-e2e/hello.lua")});
  INFO(out << err);
  REQUIRE(code == 0);
  CHECK(std::filesystem::exists(env.database_));
  auto const expected = std::format("run p2 claude --settings '{}/", (space.root() / "data" / "claude").string());
  CHECK(std::ranges::any_of(sim->fake().calls(), [&expected](auto const& call) { return call.starts_with(expected); }));
}

// Architecture 3.9: a later run reuses the chat an earlier run of the campaign left open, after checking it, and types
// into it without launching anything.
TEST_CASE("a later run sends to the Claude chat an earlier run of the campaign left open", "[impulsor][claude][reuse]") {
  auto const space   = workspace{};
  auto       sim     = claude_hello(space);
  auto       env     = space.environment();
  env.open_terminal_ = [sim]() -> std::expected<std::shared_ptr<backend::terminal>, std::string> { return sim; };
  env.executable_    = [] { return std::optional<std::filesystem::path>{"/opt/bin/impulsor"}; };

  auto const [first, first_out, first_err] =
      run_app(env, {"--database", space.database(), "run", space.path("claude-e2e/hello.lua")});
  INFO(first_out << first_err);
  REQUIRE(first == 0);
  auto const earlier = run_id_of(first_out);
  auto const runs    = sim->fake().calls();
  auto const started = std::ranges::count_if(runs, [](auto const& call) { return call.starts_with("run p2 claude"); });

  space.write("claude-e2e/again.lua", R"(local A = chat("A")
A:launch()
A:turn(A:send("Again.", { step = "A2" }))
workflow.complete(json.encode({ outcome = "completed" }))
)");
  space.write("claude-e2e/resume.json",
              std::format(R"json({{"campaign":"c1","fixture":{{"dir":"/FIXTURE","launch":"claude"}},)json"
                          R"json("host":{{"kind":"claude","require":{{"cli_version":"2.1.333","entrypoint":"cli"}}}},)json"
                          R"json("precheck":{{}},"isolation":{{"opening_context_excludes":[],"scope":"descendants"}},)json"
                          R"json("vars":{{}},"resume":{{"bindings_of":"{}"}}}})json",
                          earlier));
  auto const [code, out, err] = run_app(env, {"--database", space.database(), "run", space.path("claude-e2e/again.lua"),
                                              "--config", space.path("claude-e2e/resume.json")});
  INFO(out << err);
  REQUIRE(code == 0);
  auto const calls = sim->fake().calls();
  // No second launch, no new tab: the prompt went to the earlier run's pane.
  CHECK(std::ranges::count_if(calls, [](auto const& call) { return call.starts_with("run p2 claude"); }) == started);
  CHECK(std::ranges::none_of(calls,
                             [&](auto const& call) { return call.starts_with("create_workspace impulsor-" + run_id_of(out)); }));
  CHECK(std::ranges::any_of(calls, [](auto const& call) { return call.starts_with("prompt p2 Again."); }));
  auto tables = store::tables::open(space.database());
  REQUIRE(tables.has_value());
  auto const chats = tables->chats(run_id_of(out));
  REQUIRE(chats.has_value());
  REQUIRE(chats->size() == 1);
  CHECK(chats->front().pane_id_ == "p2");
}

// A tool that drives sessions through impulsor checks the build before it relies on it: a version that changes with
// releases, and the capabilities it needs by name.
TEST_CASE("impulsor version --json gives the version and the capabilities a supervising tool checks", "[impulsor][version]") {
  auto const [code, out, err] = run_app(app::environment{}, {"version", "--json"});
  INFO(out << err);
  REQUIRE(code == 0);
  auto const value = json_lines(out);
  REQUIRE(value.size() == 1);
  CHECK(field(value.front(), "impulsor").get_string() == app::version());
  CHECK(field(value.front(), "scenarios").get_string() == app::scenario_engine_version);
  auto names = std::vector<std::string>{};
  for (auto const& name : field(value.front(), "capabilities").get_array()) {
    names.push_back(name.get_string());
  }
  CHECK(names == std::vector<std::string>{"chats-outlive-runs", "reuse-chat", "capture-input-ready", "session-scenarios",
                                          "claude-trust-dialog"});
  CHECK(app::version() != std::string_view{"0.1.0"}); // these capabilities came after 0.1.0

  auto const [plain, plain_out, plain_err] = run_app(app::environment{}, {"version"});
  CHECK(plain == 0);
  CHECK(plain_out.contains(
      "\ncapabilities chats-outlive-runs reuse-chat capture-input-ready session-scenarios claude-trust-dialog\n"));
}

// A supervising tool runs the session scenarios from the installed build, so the build says where they are: beside
// the binary in a release archive (bin/../scenarios/session), or in the checkout a build tree belongs to
// (build/<preset>/bin/../../../scenarios/session).
TEST_CASE("impulsor version --json says where the session scenarios of this build are", "[impulsor][version]") {
  auto const space = workspace{};
  auto const place = [&](std::string_view binary, std::string_view scenarios) {
    auto const exe = std::filesystem::path(space.path(binary));
    std::filesystem::create_directories(exe.parent_path());
    std::ofstream(exe) << "binary";
    if (!scenarios.empty()) {
      std::filesystem::create_directories(space.path(scenarios));
      std::ofstream(std::filesystem::path(space.path(scenarios)) / "launch.lua") << "-- launch";
    }
    auto env                    = space.environment();
    env.executable_             = [exe] { return std::optional{exe}; };
    auto const [code, out, err] = run_app(env, {"version", "--json"});
    INFO(out << err);
    REQUIRE(code == 0);
    auto const value = json_lines(out);
    REQUIRE(value.size() == 1);
    auto const& object = value.front().get_object();
    return object.contains("session_scenarios") ? object.at("session_scenarios").get_string() : std::string{"<absent>"};
  };
  CHECK(place("archive/bin/impulsor", "archive/scenarios/session") ==
        std::filesystem::canonical(space.path("archive/scenarios/session")).string());
  CHECK(place("checkout/build/debug/bin/impulsor", "checkout/scenarios/session") ==
        std::filesystem::canonical(space.path("checkout/scenarios/session")).string());
  CHECK(place("bare/bin/impulsor", "") == "<absent>");
}

TEST_CASE("the data folder is impulsor, or planar-impulsor when only that one exists", "[impulsor][setup]") {
  auto const space = workspace{};
  auto const home  = std::filesystem::path(space.path("data-home"));
  std::filesystem::create_directories(home);
  CHECK(app::data_folder(home) == home / "impulsor");

  std::filesystem::create_directories(home / "planar-impulsor");
  CHECK(app::data_folder(home) == home / "planar-impulsor");

  std::filesystem::create_directories(home / "impulsor");
  CHECK(app::data_folder(home) == home / "impulsor");
}
