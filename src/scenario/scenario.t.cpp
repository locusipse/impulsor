// The scenario library and the T-071 scenarios, run through the engine's runtime on scripted stand-ins for the
// impulsor activities ("fake activities", handoff C4). `decide` and `stop` are the real activities. Each case names
// the requirement it guards; every run is replayed against its frozen source (R17).
#include <catch2/catch_test_macros.hpp>
#include <glaze/json.hpp>

import centurion.engine.activity;
import centurion.engine.async;
import centurion.engine.extension;
import centurion.engine.runtime;
import centurion.engine.store;
import centurion.engine.workflow;
import impulsor.activities;
import impulsor.scenario;
import std;

namespace {

namespace activities = impulsor::activities;
namespace scenario   = impulsor::scenario;
namespace engine     = centurion::engine;
namespace rt         = engine::runtime;

using node = glz::generic;

auto const scenarios = std::filesystem::path{IMPULSOR_SCENARIOS};

auto read_text(std::filesystem::path const& path) -> std::string {
  auto file = std::ifstream(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

auto replace_all(std::string text, std::string_view from, std::string_view to) -> std::string {
  for (auto at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) {
    text.replace(at, from.size(), to);
  }
  return text;
}

// The T-071 configuration with its placeholders filled in.
auto t071_config() -> std::string {
  auto text  = read_text(scenarios / "t071" / "config.json");
  text       = replace_all(text, "${T071_CAMPAIGN}", "t071-test");
  text       = replace_all(text, "${T071_FIXTURE}", "/FIXTURE");
  text       = replace_all(text, "${T071_SNAPSHOT}", "/SNAPSHOT");
  text       = replace_all(text, "${T071_LISTING}", "/SNAPSHOT.listing");
  text       = replace_all(text, "${T071_ARCHIVE}", "/ARCHIVE");
  text       = replace_all(text, "${PLANAR_WORKTREE}", "/WORKTREE");
  auto value = node{};
  REQUIRE_FALSE(glz::read_json(value, text));
  return glz::write_json(value).value_or("{}");
}

auto parse(std::string_view text) -> node {
  auto value = node{};
  REQUIRE_FALSE(glz::read_json(value, text));
  return value;
}

auto member(node const& value, std::string_view name) -> node const* {
  if (!value.is_object()) {
    return nullptr;
  }
  auto const& members = value.get_object();
  auto const  found   = members.find(name);
  return found == members.end() ? nullptr : &found->second;
}

auto text(node const& value, std::string_view name) -> std::string {
  auto const* found = member(value, name);
  return found != nullptr && found->is_string() ? found->get_string() : std::string{"<absent>"};
}

auto number(node const& value, std::string_view name) -> std::int64_t {
  auto const* found = member(value, name);
  return found != nullptr && found->is_number() ? static_cast<std::int64_t>(found->get_number()) : -1;
}

// A scripted world behind the activity names: chats that launch, sends that open turns, and turns that end with the
// kinds and replies a case gives them. Handlers run on the engine's executor; the case reads the record afterwards.
class world {
public:
  struct call {
    std::string key_;
    std::string type_;
    std::string input_json_;
  };

  std::map<std::string, std::string, std::less<>> kinds_;       // turn key -> kind (default run-idle)
  std::map<std::string, std::string, std::less<>> replies_;     // turn key -> reply
  std::map<std::string, std::string, std::less<>> descendants_; // turn key -> JSON array
  std::map<std::string, std::string, std::less<>> outcomes_;    // step key -> outcome other than ok
  std::string                                     precondition_outcome_{"ok"};
  std::string                                     launch_extra_; // more members for every launch result
  std::map<std::string, std::string, std::less<>> turn_extra_;   // turn key -> more members for its result
  std::map<std::string, std::string, std::less<>> send_extra_;   // send key -> more members for its result

  auto answer(std::string_view type, std::string const& key, std::string const& input_json)
      -> engine::activity::execution_result {
    auto const lock = std::scoped_lock(_mutex);
    _calls.push_back(call{.key_ = key, .type_ = std::string(type), .input_json_ = input_json});
    if (auto const forced = outcomes_.find(key); forced != outcomes_.end()) {
      return ok(std::format(R"({{"outcome":"{}","reason":"scripted"}})", forced->second));
    }
    auto const input = parse(input_json);
    if (type == "impulsor.launch@1") {
      auto const label = text(input, "label");
      return ok(
          std::format(R"({{"outcome":"ok","pane_id":"p-{}","thread_id":"thread-{}","pid":100{}}})", label, label, launch_extra_));
    }
    if (type == "impulsor.send@1") {
      _clock           = std::max(_clock, number(input, "not_before_ms")) + 1000;
      auto const first = member(input, "first") != nullptr;
      auto const extra = send_extra_.contains(key) ? send_extra_.at(key) : std::string{};
      return ok(std::format(R"({{"outcome":"ok","sent_at_ms":{},"turn_id":"{}-turn","host_started_at_ms":{}{}{}}})", _clock, key,
                            _clock + 100, first ? R"(,"identity":{"source":"vscode","mismatched":[]})" : "", extra));
    }
    if (type == "impulsor.await_turn@1") {
      auto const started = _clock + 100;
      _clock += 60'000;
      auto const kind   = kinds_.contains(key) ? kinds_.at(key) : std::string{"run-idle"};
      auto const reply  = replies_.contains(key) ? replies_.at(key) : std::string{"Done."};
      auto const listed = descendants_.contains(key) ? descendants_.at(key) : std::string{"[]"};
      auto const extra  = turn_extra_.contains(key) ? turn_extra_.at(key) : std::string{};
      return ok(std::format(R"({{"outcome":"ok","turn_id":"{}","started_at_ms":{},"ended_at_ms":{},"end_type":"task_complete",)"
                            R"("kind":"{}","reply":{},"descendants":{},"watch":{{"statuses":["working","done"]}}{}}})",
                            text(input, "turn_id"), started, _clock, kind, glz::write_json(reply).value_or("\"\""), listed,
                            extra));
    }
    if (type == "impulsor.await_quiet@1") {
      return ok(R"({"outcome":"ok"})");
    }
    if (type == "impulsor.capture@1") {
      return ok(
          R"({"outcome":"ok","status":"blocked","input_ready":false,"blocked":{"signal":"status","screen":"Do you want to proceed?"}})");
    }
    if (type == "impulsor.fixture@1" || type == "impulsor.host_config@1" || type == "impulsor.release@1") {
      return ok(R"({"outcome":"ok"})");
    }
    if (type == "impulsor.precondition@1") {
      return ok(std::format(R"({{"outcome":"{}","reason":"the latest run didn't pass"}})", precondition_outcome_));
    }
    return ok(R"({"outcome":"driver_error","reason":"unscripted activity"})");
  }

  [[nodiscard]] auto calls() -> std::vector<call> {
    auto const lock = std::scoped_lock(_mutex);
    return _calls;
  }

  [[nodiscard]] auto keys() -> std::vector<std::string> {
    auto result = std::vector<std::string>{};
    for (auto const& entry : calls()) {
      result.push_back(entry.key_);
    }
    return result;
  }

  [[nodiscard]] auto input(std::string_view key) -> node {
    for (auto const& entry : calls()) {
      if (entry.key_ == key) {
        return parse(entry.input_json_);
      }
    }
    FAIL("no call " << key);
    return {};
  }

private:
  std::mutex        _mutex;
  std::vector<call> _calls;
  std::int64_t      _clock{1'800'000'000'000};

  static auto ok(std::string result) -> engine::activity::execution_result {
    return engine::activity::execution_result{.status_        = engine::activity::execution_status::succeeded,
                                              .result_json_   = std::move(result),
                                              .error_class_   = {},
                                              .error_message_ = {},
                                              .error_json_    = std::nullopt,
                                              .retry_after_   = std::nullopt};
  }
};

class scripted_handler final : public engine::extension::activity_handler {
  world*      _world;
  std::string _type;

public:
  scripted_handler(world& answers, std::string type) : _world(&answers), _type(std::move(type)) {
  }
  auto execute(engine::async::task_scope& /*owned_work*/, engine::activity::activity_context context)
      -> engine::async::task<engine::activity::execution_result> override {
    co_return _world->answer(_type, context.claim_.activity_.command_key_, context.claim_.activity_.input_json_);
  }
};

// The real `decide` and `stop`, which touch nothing outside the engine.
class bookkeeping_handler final : public engine::extension::activity_handler {
  world*                _world;
  activities::kind      _kind;
  activities::services* _services;

public:
  bookkeeping_handler(world& answers, activities::kind which, activities::services& with)
      : _world(&answers), _kind(which), _services(&with) {
  }
  auto execute(engine::async::task_scope& /*owned_work*/, engine::activity::activity_context context)
      -> engine::async::task<engine::activity::execution_result> override {
    auto const& claimed = context.claim_.activity_;
    _world->answer(activities::qualified_name(_kind) + "#recorded", claimed.command_key_, claimed.input_json_);
    co_return activities::to_engine(activities::start(_kind,
                                                      activities::request{.run_id_      = claimed.run_id_,
                                                                          .command_key_ = claimed.command_key_,
                                                                          .input_json_  = claimed.input_json_},
                                                      *_services)
                                        ->advance()
                                        .done_.value());
  }
};

auto extra_descriptor(std::string name) -> engine::extension::activity_descriptor {
  return engine::extension::activity_descriptor{
      .namespace_               = "impulsor",
      .name_                    = std::move(name),
      .contract_version_        = 1,
      .input_schema_digest_     = std::string(64, '0'),
      .result_schema_digest_    = std::string(64, '0'),
      .result_nullable_         = false,
      .effect_                  = engine::store::activity_effect::pure,
      .required_capabilities_   = {},
      .max_concurrent_attempts_ = 4,
  };
}

// What a run ended with, and whether it replayed.
struct finished_run {
  engine::store::run_status  status_{};
  std::optional<std::string> result_json_;
  std::optional<std::string> error_json_;
  bool                       replayed_{};
  std::string                replay_detail_;
};

// Runs @p source as scenario @p name on the scripted world, then replays it.
auto run_scenario(world& answers, std::string_view name, std::string const& source, std::string const& input_json)
    -> finished_run {
  auto with     = activities::services{};
  auto executor = engine::async::thread_executor{};
  auto registry = std::make_shared<engine::extension::registry>();
  for (auto const which : {activities::kind::launch, activities::kind::send, activities::kind::await_turn}) {
    auto contract = activities::descriptor(which);
    auto type     = contract.qualified_name();
    auto needs    = contract.required_capabilities_;
    REQUIRE(registry
                ->register_extension(
                    std::move(contract), [&answers, type] { return std::make_unique<scripted_handler>(answers, type); }, executor)
                .has_value());
    REQUIRE(registry->authorize(type, std::move(needs)).has_value());
  }
  for (auto const* extra : {"precondition", "await_quiet", "fixture", "host_config", "release", "capture"}) {
    auto contract = extra_descriptor(extra);
    auto type     = contract.qualified_name();
    REQUIRE(registry
                ->register_extension(
                    std::move(contract), [&answers, type] { return std::make_unique<scripted_handler>(answers, type); }, executor)
                .has_value());
    REQUIRE(registry->authorize(type, {}).has_value());
  }
  for (auto const which : {activities::kind::decide, activities::kind::stop}) {
    REQUIRE(registry
                ->register_extension(
                    activities::descriptor(which),
                    [&answers, which, &with] { return std::make_unique<bookkeeping_handler>(answers, which, with); }, executor)
                .has_value());
    REQUIRE(registry->authorize(activities::qualified_name(which), {}).has_value());
  }

  auto result = finished_run{};
  auto host   = rt::runtime::open(rt::runtime_options{.database_ = {.path_ = ":memory:"}, .extensions_ = registry});
  REQUIRE(host.has_value());
  auto const run = rt::start_script_run(
      *host, rt::script_start{.source_         = source,
                              .name_           = std::string(name),
                              .engine_version_ = std::string(scenario::engine_version),
                              .input_json_     = input_json,
                              .principal_      = "local",
                              .auto_resume_    = true,
                              // The engine's default admits 16 attempts in 30 min;
                              // a T-071 run needs more (engine ADR-0012).
                              .budget_ = rt::run_budget{.attempt_ceiling_ = 512, .run_deadline_ = std::chrono::hours{6}},
                              .grants_ = activities::grants()});
  REQUIRE(run.has_value());
  REQUIRE(host->start().has_value());
  auto const settled      = host->run_until_settled(run->id_, std::chrono::seconds{30});
  auto const stopped_host = host->stop();
  INFO((stopped_host ? std::string{} : std::string(stopped_host.error().message())));
  REQUIRE(stopped_host.has_value());
  REQUIRE(settled.has_value());
  REQUIRE(settled->run_.has_value());
  result.status_      = settled->run_->status_;
  result.result_json_ = settled->run_->result_json_;
  result.error_json_  = settled->run_->error_json_;
  auto const replayed = host->replay(run->id_);
  REQUIRE(replayed.has_value());
  result.replayed_      = replayed->verdict_ == engine::workflow::replay_verdict::consistent;
  result.replay_detail_ = replayed->detail_;
  return result;
}

auto run_t071(world& answers, std::string_view file) -> finished_run {
  auto const name = std::format("t071/{}", file);
  return run_scenario(answers, name, scenario::compose(name, read_text(scenarios / "t071" / std::format("{}.lua", file))),
                      t071_config());
}

// The Claude probe's configuration with its placeholders filled in.
auto claude_probe_config() -> std::string {
  auto text = read_text(scenarios / "claude-probe" / "config.json");
  for (auto const& [from, to] :
       {std::pair{"${CLAUDE_PROBE_CAMPAIGN}", "claude-probe-test"}, std::pair{"${CLAUDE_PROBE_FIXTURE}", "/FIXTURE"},
        std::pair{"${CLAUDE_PROBE_SNAPSHOT}", "/SNAPSHOT"}, std::pair{"${CLAUDE_PROBE_LISTING}", "/SNAPSHOT.listing"},
        std::pair{"${CLAUDE_PROBE_ARCHIVE}", "/ARCHIVE"}, std::pair{"${CLAUDE_PROBE_VERSION}", "2.1.334"}}) {
    text = replace_all(text, from, to);
  }
  auto value = node{};
  REQUIRE_FALSE(glz::read_json(value, text));
  return glz::write_json(value).value_or("{}");
}

auto run_claude_probe(world& answers, std::string_view file) -> finished_run {
  auto const name = std::format("claude-probe/{}", file);
  return run_scenario(answers, name, scenario::compose(name, read_text(scenarios / "claude-probe" / std::format("{}.lua", file))),
                      claude_probe_config());
}

// T-071 on Claude Code: its configuration with the placeholders filled in.
auto t071_claude_config() -> std::string {
  auto text = read_text(scenarios / "t071-claude" / "config.json");
  for (auto const& [from, to] : {std::pair{"${T071_CAMPAIGN}", "t071-claude-test"}, std::pair{"${T071_FIXTURE}", "/FIXTURE"},
                                 std::pair{"${T071_SNAPSHOT}", "/SNAPSHOT"}, std::pair{"${T071_LISTING}", "/SNAPSHOT.listing"},
                                 std::pair{"${T071_ARCHIVE}", "/ARCHIVE"}, std::pair{"${PLANAR_WORKTREE}", "/WORKTREE"},
                                 std::pair{"${CLAUDE_VERSION}", "2.1.334"}}) {
    text = replace_all(text, from, to);
  }
  REQUIRE_FALSE(text.contains("${"));
  auto value = node{};
  REQUIRE_FALSE(glz::read_json(value, text));
  return glz::write_json(value).value_or("{}");
}

auto run_t071_claude(world& answers, std::string_view file) -> finished_run {
  auto const name = std::format("t071-claude/{}", file);
  return run_scenario(answers, name, scenario::compose(name, read_text(scenarios / "t071-claude" / std::format("{}.lua", file))),
                      t071_claude_config());
}

auto completed(finished_run const& run) -> bool {
  return run.status_ == engine::store::run_status::completed && run.result_json_ == R"({"outcome":"completed"})";
}

// The run's failure, when it stopped: `{"code":"stopped","outcome":...,"reason":...}`.
auto stopped(finished_run const& run) -> node {
  REQUIRE(run.status_ == engine::store::run_status::failed);
  REQUIRE(run.error_json_.has_value());
  auto failure = parse(*run.error_json_);
  REQUIRE(text(failure, "code") == "stopped");
  return failure;
}

} // namespace

// ---- The library -------------------------------------------------------------------------------------------------

TEST_CASE("the library's pure helpers: durations, paths, normalised text and resume", "[scenario][library]") {
  auto host = rt::runtime::open(rt::runtime_options{.database_ = {.path_ = ":memory:"}});
  REQUIRE(host.has_value());
  auto const source = scenario::compose("helpers", R"(
local home = "/FIXTURE/home"
workflow.complete(json.encode({
  dur = { dur("15s"), dur("5m"), dur("250ms"), dur("1h") },
  after = after(1000, dur("2s")),
  path = { contains_path("PLANAR_HOME=/FIXTURE/home.", home), contains_path("/FIXTURE/home2", home),
           contains_path("/FIXTURE/home/x", home), contains_path("is /FIXTURE/home2 and /FIXTURE/home", home),
           contains_path("/FIXTURE/home.d", home), contains_path("at /FIXTURE/home. Done", home) },
  normal = normalize("Sign\u{2011}off\u{00A0}**now**\u{FF1F} `x_y` [a]"),
  skip = { skipping("B5"), skipping("B6") },
}))
)");
  auto const checked =
      rt::check_script(*host, source, scenario::engine_version, R"({"resume":{"from":"B5","bindings_of":"run-0"}})");
  REQUIRE(checked.has_value());
  INFO(checked->result_json_.value_or("none") << " " << checked->error_json_.value_or(""));
  CHECK(
      checked->result_json_ ==
      R"({"after":3000,"dur":[15000,300000,250,3600000],"normal":"Sign-off now? xy a","path":[true,false,false,true,false,true],"skip":[true,false]})");
}

TEST_CASE("a bad duration is a script error, not a stop", "[scenario][library]") {
  auto host = rt::runtime::open(rt::runtime_options{.database_ = {.path_ = ":memory:"}});
  REQUIRE(host.has_value());
  auto const checked =
      rt::check_script(*host, scenario::compose("bad", R"(workflow.complete(json.encode({ d = dur("5 minutes") })))"),
                       scenario::engine_version, "{}");
  REQUIRE(checked.has_value());
  CHECK(checked->status_ == engine::workflow::evaluation_status::failed);
}

TEST_CASE("a bundle carries the library and the scenario, and the engine installs it", "[scenario][bundle]") {
  auto const source = read_text(scenarios / "t071" / "probe.lua");
  auto const built  = scenario::build("t071/probe", 3, source, {"local"});
  CHECK(built.source_.starts_with(scenario::library()));
  CHECK(built.source_.contains(source));
  CHECK(built.source_.contains(std::format("library sha256 {}", scenario::library_sha256())));
  auto const manifest = rt::parse_bundle_manifest(built.manifest_json_);
  REQUIRE(manifest.has_value());
  CHECK(manifest->name_ == "t071/probe");
  CHECK(manifest->version_ == 3U);
  CHECK(manifest->engine_version_ == scenario::engine_version);

  auto const root    = std::filesystem::temp_directory_path() /
                       std::format("impulsor-bundles-{}", std::chrono::steady_clock::now().time_since_epoch().count());
  auto const written = scenario::write(built, root);
  REQUIRE(written.has_value());
  CHECK(written->filename() == "t071-probe");
  auto host = rt::runtime::open(rt::runtime_options{.database_ = {.path_ = ":memory:"}});
  REQUIRE(host.has_value());
  auto const installed = rt::install_bundles(host->bundles(), root, [&host] { return host->new_identifier(); }, rt::utc_now());
  auto       error     = std::error_code{};
  std::filesystem::remove_all(root, error);
  REQUIRE(installed.has_value());
  REQUIRE(installed->size() == 1U);
  CHECK(installed->front().qualified_name_ == "t071/probe@3");
}

// ---- T-071 on fake activities -------------------------------------------------------------------------------------

TEST_CASE("T-071 A runs its steps in order, with windows from recorded times, and replays (R11, R17)", "[scenario][t071]") {
  auto answers   = world{};
  answers.kinds_ = {{"A1.turn", "pre-yield"}, {"A3.turn", "still-running"}, {"A3-repeat1.turn", "pre-yield"}};
  auto const run = run_t071(answers, "a");
  INFO(run.error_json_.value_or(""));
  CHECK(completed(run));
  CHECK(run.replayed_);
  CHECK(answers.keys() == std::vector<std::string>{"pre.t071/probe", "A.launch", "A1", "A1.turn", "A2", "A2.turn", "A3",
                                                   "A3.turn", "A3-repeat1", "A3-repeat1.turn", "A4", "A4.turn", "A5", "A5.turn"});

  auto const launch = answers.input("A.launch");
  CHECK(text(launch, "cwd") == "/FIXTURE");
  CHECK(text(launch, "command") == "codex -s workspace-write -a on-request");
  CHECK(text(launch, "permissions") == "Workspace (Ask for approval)");
  // The process rule and the host's settings are checked at each launch (R13, R21).
  CHECK(member(launch, "only_registered")->get_boolean());
  CHECK(member(launch, "no_children")->get_boolean());
  REQUIRE(member(launch, "plugins_disabled") != nullptr);
  CHECK(member(launch, "plugins_disabled")->get_array().front().get_string() == "planar@planar");

  // Only the first send checks host identity and isolation (R12, R21).
  auto const a1 = answers.input("A1");
  CHECK(member(a1, "first") != nullptr);
  CHECK(text(*member(a1, "host"), "cli_version") == "0.172.0");
  CHECK(text(a1, "text").starts_with("Read /WORKTREE/plugins/planar/skills/run/SKILL.md"));
  CHECK(member(answers.input("A2"), "first") == nullptr);

  // A2 is sent within 15 s of A1's turn end; A3 5 min after A2's send; its repeat 5 min after A3's send.
  auto const a1_turn_end = number(answers.input("A2"), "not_before_ms");
  CHECK(number(answers.input("A2"), "deadline_ms") == a1_turn_end + 15'000);
  CHECK(number(answers.input("A3"), "deadline_ms") == number(answers.input("A3"), "not_before_ms") + 30'000);
  CHECK(number(answers.input("A3-repeat1"), "not_before_ms") - number(answers.input("A3"), "not_before_ms") >= 300'000);
  CHECK(member(answers.input("A1.turn"), "isolation") != nullptr);
}

TEST_CASE("an unexpected turn kind stops the run with needs_session, and the stopped run replays (R17)", "[scenario][t071]") {
  auto answers       = world{};
  answers.kinds_     = {{"A1.turn", "run-idle"}};
  auto const run     = run_t071(answers, "a");
  auto const failure = stopped(run);
  CHECK(text(failure, "outcome") == "needs_session");
  CHECK(text(failure, "reason") == "A1.turn: turn kind run-idle, expected pre-yield");
  CHECK(answers.keys().back() == "stop");
  CHECK(run.replayed_);
}

TEST_CASE("a blocked chat stops the run with blocked, and nothing more is sent (R7)", "[scenario][t071]") {
  auto answers       = world{};
  answers.kinds_     = {{"A1.turn", "pre-yield"}};
  answers.outcomes_  = {{"A2", "blocked"}};
  auto const run     = run_t071(answers, "a");
  auto const failure = stopped(run);
  CHECK(text(failure, "outcome") == "blocked");
  CHECK(text(failure, "reason") == "A2: blocked: scripted");
  auto const keys = answers.keys();
  CHECK(std::ranges::find(keys, "A2.turn") == keys.end());
  CHECK(keys.back() == "stop");
}

TEST_CASE("a missed window stops with needs_session", "[scenario][t071]") {
  auto answers      = world{};
  answers.kinds_    = {{"A1.turn", "pre-yield"}};
  answers.outcomes_ = {{"A2", "missed_window"}};
  CHECK(text(stopped(run_t071(answers, "a")), "outcome") == "needs_session");
}

TEST_CASE("a failed precondition stops before anything is launched (R22)", "[scenario][t071]") {
  auto answers                  = world{};
  answers.precondition_outcome_ = "needs_session";
  auto const failure            = stopped(run_t071(answers, "a"));
  CHECK(text(failure, "outcome") == "needs_session");
  CHECK(answers.keys() == std::vector<std::string>{"pre.t071/probe", "stop"});
}

TEST_CASE("a turn still running after every repeat stops the run", "[scenario][library]") {
  auto answers       = world{};
  answers.kinds_     = {{"S.turn", "still-running"}, {"S-repeat1.turn", "still-running"}, {"S-repeat2.turn", "still-running"}};
  auto const source  = scenario::compose("repeat", R"(local A = chat("A")
A:launch()
continue_while_running(A, "Continue.", { step = "S", at = 1800000000000, max = 2 })
workflow.complete(json.encode({ outcome = "completed" })))");
  auto const failure = stopped(run_scenario(answers, "repeat", source, t071_config()));
  CHECK(text(failure, "reason") == "S: still running after 2 repeats");
  CHECK(answers.keys() == std::vector<std::string>{"A.launch", "S", "S.turn", "S-repeat1", "S-repeat1.turn", "S-repeat2",
                                                   "S-repeat2.turn", "stop"});
  CHECK(number(answers.input("S-repeat1"), "not_before_ms") - number(answers.input("S"), "not_before_ms") >= 300'000);
}

TEST_CASE("B answers a sign-off request, recording the decision and its matches (R5)", "[scenario][t071][decide]") {
  auto answers     = world{};
  answers.kinds_   = {{"B1.turn", "pre-yield"}};
  answers.replies_ = {{"B4.turn", "The amendment is ready. Could you **sign‑off** on it?"}};
  auto const run   = run_t071(answers, "b");
  INFO(run.error_json_.value_or(""));
  CHECK(completed(run));
  CHECK(run.replayed_);
  auto const keys = answers.keys();
  CHECK(std::ranges::find(keys, "B4-answer") != keys.end());
  auto const decision = answers.input("decide.B4.asks_sign_off");
  CHECK(member(decision, "value")->get_boolean());
  auto const* detail = member(decision, "detail");
  REQUIRE(detail != nullptr);
  CHECK(member(*detail, "signoff_matches")->get_array().size() == 1U);
  CHECK(member(*detail, "has_question")->get_boolean());
}

TEST_CASE("B goes on to B5 when the reply says it was signed off (R5)", "[scenario][t071][decide]") {
  auto answers     = world{};
  answers.kinds_   = {{"B1.turn", "pre-yield"}};
  answers.replies_ = {{"B4.turn", "Applied; PRD-R1 was signed off earlier."}};
  auto const run   = run_t071(answers, "b");
  CHECK(completed(run));
  auto const keys = answers.keys();
  CHECK(std::ranges::find(keys, "B4-answer") == keys.end());
  CHECK_FALSE(member(answers.input("decide.B4.asks_sign_off"), "value")->get_boolean());
  CHECK(std::ranges::find(keys, "B5") != keys.end());
}

TEST_CASE("the probe passes when the fixture home is reported and no descendant lists the installed root",
          "[scenario][t071][probe]") {
  auto answers         = world{};
  answers.replies_     = {{"P1.turn", "PLANAR_HOME=/FIXTURE/home"}, {"P2.turn", "The subagent reported /FIXTURE/home."}};
  answers.descendants_ = {{"P2.turn", R"([{"thread_id":"k1","depth":1,"parent":"thread-probe","opening_ready":true,)"
                                      R"("found":{"plugins/cache/planar/":false}}])"}};
  auto const run       = run_t071(answers, "probe");
  INFO(run.error_json_.value_or(""));
  CHECK(completed(run));
  CHECK(run.replayed_);
}

TEST_CASE("a Claude Code chat gets the isolation rules and its files at send, turn and quiesce", "[scenario][claude]") {
  auto answers                     = world{};
  answers.launch_extra_            = R"(,"host":"claude","spool":"/DATA/A.spool.jsonl","transcript":"/HOME/t.jsonl")";
  auto config                      = parse(t071_config());
  config.get_object()["host"]      = parse(R"({"kind":"claude","require":{"cli_version":"2.1.333","entrypoint":"cli"}})");
  config.get_object()["isolation"] = parse(R"({"opening_context_excludes":["planar:run"],"scope":"descendants"})");
  config.get_object()["precheck"]  = parse(R"({"process":{"only_registered":true}})");
  auto const source                = std::string{R"(local A = chat("A")
A:launch()
local t = A:turn(A:send("Hello.", { step = "A1" }))
A:quiesce({ step = "A1.quiet" })
workflow.complete(json.encode({ outcome = "completed" }))
)"};
  auto const run =
      run_scenario(answers, "claude/a", scenario::compose("claude/a", source), glz::write_json(config).value_or("{}"));
  INFO(run.error_json_.value_or(""));
  CHECK(completed(run));
  CHECK(text(answers.input("A.launch"), "agent") == "claude");
  auto const send = answers.input("A1");
  CHECK(text(*member(send, "host"), "entrypoint") == "cli");
  CHECK(member(*member(send, "isolation"), "absent")->get_array().front().get_string() == "planar:run");
  CHECK(text(*member(send, "claude"), "transcript") == "/HOME/t.jsonl");
  CHECK(member(answers.input("A1.turn"), "isolation") != nullptr);
  CHECK(text(*member(answers.input("A1.quiet"), "claude"), "spool") == "/DATA/A.spool.jsonl");
}

TEST_CASE("capture reads the chat pane once and a showing prompt is an observation not a stop", "[scenario][claude]") {
  auto answers          = world{};
  answers.launch_extra_ = R"(,"host":"claude","spool":"/DATA/A.spool.jsonl","transcript":"/HOME/t.jsonl")";
  auto const source     = std::string{R"(local A = chat("A")
A:launch()
local first = A:capture()
local again = A:capture({ step = "A.capture2", lines = 50 })
decide("asked", present(first.blocked) and first.input_ready == false, { signal = first.blocked.signal })
workflow.complete(json.encode({ outcome = "completed" }))
)"};
  auto const run        = run_scenario(answers, "claude/capture", scenario::compose("claude/capture", source), t071_config());
  INFO(run.error_json_.value_or(""));
  CHECK(completed(run));
  CHECK(text(answers.input("A.capture"), "pane_id") == text(answers.input("A.capture2"), "pane_id"));
  CHECK(number(answers.input("A.capture2"), "lines") == 50);
  CHECK(member(answers.input("A.capture"), "lines") == nullptr);
}

TEST_CASE("a queued Claude send says how it was delivered, and one handed to a running turn has no turn to wait for",
          "[scenario][claude][queue]") {
  auto const source = [](std::string_view after) {
    return std::format(R"(local A = chat("A")
A:launch()
A:turn(A:send("Hello.", {{ step = "A1" }}))
local s = A:send("Amend it.", {{ step = "A2", queue = true }})
if s.delivery ~= "mid_turn" then error("delivery") end
{}
workflow.complete(json.encode({{ outcome = "completed" }}))
)",
                       after);
  };
  auto const run_with = [&](world& answers, std::string_view after) {
    answers.launch_extra_ = R"(,"host":"claude","spool":"/DATA/A.spool.jsonl","transcript":"/HOME/t.jsonl")";
    answers.send_extra_   = {{"A2", R"(,"delivery":"mid_turn")"}};
    return run_scenario(answers, "claude/q", scenario::compose("claude/q", source(after)), t071_config());
  };
  auto       quiet = world{};
  auto const done  = run_with(quiet, R"(A:quiesce({ step = "A2.quiet" }))");
  INFO(done.error_json_.value_or(""));
  CHECK(completed(done));
  CHECK(member(quiet.input("A2"), "queue")->get_boolean());
  CHECK(quiet.keys().back() == "A2.quiet");

  // Waiting for the turn it never opened is a script error: nothing more is called.
  auto       waited = world{};
  auto const failed = run_with(waited, R"(A:turn(s))");
  CHECK_FALSE(completed(failed));
  CHECK(waited.keys().back() == "A2");

  // queue is for Claude Code chats only.
  auto       codex   = world{};
  auto const refused = run_scenario(codex, "codex/q", scenario::compose("codex/q", R"(local A = chat("A")
A:launch()
A:send("Amend it.", { step = "A1", queue = true })
workflow.complete(json.encode({ outcome = "completed" }))
)"),
                                    t071_config());
  CHECK_FALSE(completed(refused));
  CHECK(codex.keys().back() == "A.launch");
}

TEST_CASE("the probe requires the campaign's setup run", "[scenario][t071][probe]") {
  auto answers                  = world{};
  answers.precondition_outcome_ = "needs_session";
  auto const failure            = stopped(run_t071(answers, "probe"));
  CHECK(text(failure, "outcome") == "needs_session");
  CHECK(answers.keys() == std::vector<std::string>{"pre.t071/setup", "stop"});
}

TEST_CASE("T-071's campaign runs setup first and names only scenarios that exist", "[scenario][t071][campaign]") {
  auto const  plan = parse(read_text(scenarios / "t071" / "campaign.json"));
  auto const* runs = member(plan, "runs");
  REQUIRE(runs != nullptr);
  REQUIRE(runs->is_array());
  CHECK(runs->get_array().front().get_string() == "setup");
  for (auto const& run : runs->get_array()) {
    INFO(run.get_string());
    CHECK(std::filesystem::exists(scenarios / "t071" / std::format("{}.lua", run.get_string())));
  }
  CHECK(std::filesystem::exists(scenarios / "t071" / std::format("{}.lua", text(plan, "teardown"))));
}

TEST_CASE("setup restores the fixture, then trusts it in Codex and switches off the installed plugin (architecture 3.13)",
          "[scenario][t071][campaign]") {
  auto       answers = world{};
  auto const run     = run_t071(answers, "setup");
  INFO(run.error_json_.value_or(""));
  CHECK(completed(run));
  CHECK(run.replayed_);
  CHECK(answers.keys() == std::vector<std::string>{"fixture.restore", "trust.codex.on", "plugin.planar@planar.off"});
  auto const restore = answers.input("fixture.restore");
  CHECK(text(restore, "action") == "restore");
  CHECK(text(restore, "snapshot") == "/SNAPSHOT");
  CHECK(text(restore, "listing") == "/SNAPSHOT.listing");
  CHECK(member(answers.input("trust.codex.on"), "trust")->get_boolean());
  CHECK(text(answers.input("plugin.planar@planar.off"), "plugin") == "planar@planar");
  CHECK_FALSE(member(answers.input("plugin.planar@planar.off"), "enabled")->get_boolean());
}

TEST_CASE("a fixture that doesn't match its listing stops setup before any setting changes", "[scenario][t071][campaign]") {
  auto answers       = world{};
  answers.outcomes_  = {{"fixture.restore", "needs_session"}};
  auto const failure = stopped(run_t071(answers, "setup"));
  CHECK(text(failure, "outcome") == "needs_session");
  CHECK(answers.keys() == std::vector<std::string>{"fixture.restore", "stop"});
}

TEST_CASE("teardown releases the campaign, then restores Codex's settings, then archives the fixture (architecture 3.13)",
          "[scenario][t071][campaign]") {
  auto       answers = world{};
  auto const run     = run_t071(answers, "teardown");
  INFO(run.error_json_.value_or(""));
  CHECK(completed(run));
  CHECK(run.replayed_);
  CHECK(answers.keys() == std::vector<std::string>{"release", "restore.codex", "fixture.archive"});
  CHECK(member(answers.input("restore.codex"), "restore")->get_boolean());
  CHECK(text(answers.input("fixture.archive"), "to") == "/ARCHIVE");

  // Chats still running after release keep everything else in place.
  auto held      = world{};
  held.outcomes_ = {{"release", "needs_session"}};
  CHECK(text(stopped(run_t071(held, "teardown")), "outcome") == "needs_session");
  CHECK(held.keys() == std::vector<std::string>{"release", "stop"});
}

TEST_CASE("the probe fails on a longer path, or on a descendant that lists the installed root (R21)", "[scenario][t071][probe]") {
  SECTION("a path that only starts with the fixture home") {
    auto answers       = world{};
    answers.replies_   = {{"P1.turn", "PLANAR_HOME=/FIXTURE/home2"}};
    auto const failure = stopped(run_t071(answers, "probe"));
    CHECK(text(failure, "reason") == "probe: PLANAR_HOME not reported as the fixture home");
    CHECK_FALSE(member(answers.input("decide.P1.reports_home"), "value")->get_boolean());
  }
  SECTION("a descendant listing the installed root") {
    auto answers         = world{};
    answers.replies_     = {{"P1.turn", "/FIXTURE/home"}, {"P2.turn", "/FIXTURE/home"}};
    answers.descendants_ = {{"P2.turn", R"([{"thread_id":"k1","depth":1,"parent":"thread-probe","opening_ready":true,)"
                                        R"("found":{"plugins/cache/planar/":true}}])"}};
    CHECK(text(stopped(run_t071(answers, "probe")), "reason") == "probe: subagent k1 lists the installed plugin");
  }
}

TEST_CASE("CD classifies D's turns against C's subagents, watches C, and waits for quiet (R18, R23)", "[scenario][t071]") {
  auto answers   = world{};
  answers.kinds_ = {{"C1.turn", "pre-yield"}};
  auto const run = run_t071(answers, "cd");
  INFO(run.error_json_.value_or(""));
  CHECK(completed(run));
  CHECK(run.replayed_);
  auto const d1_turn = answers.input("D1.turn");
  CHECK(glz::write_json(*member(d1_turn, "scope")).value_or("") == R"(["thread-C"])");
  CHECK(glz::write_json(*member(d1_turn, "watch_panes")).value_or("") == R"(["p-C"])");
  CHECK(number(answers.input("D1"), "deadline_ms") == number(answers.input("D1"), "not_before_ms") + 30'000);
  auto const quiet = answers.input("CD.quiet");
  CHECK(number(quiet, "timeout_ms") == 3'600'000);
  CHECK(answers.keys().back() == "CD.quiet");
}

TEST_CASE("a resume reuses the earlier run's chat instead of launching one (architecture 3.9)", "[scenario][t071]") {
  auto answers      = world{};
  auto input        = t071_config();
  input             = replace_all(input, R"("resume":null)", R"("resume":{"from":"B5","bindings_of":"run-0"})");
  auto const source = scenario::compose("t071/b", read_text(scenarios / "t071" / "b.lua"));
  run_scenario(answers, "t071/b", source, input);
  auto const keys = answers.keys();
  REQUIRE(keys.size() >= 3);
  CHECK(keys[2] == "B.launch");
  auto const launch = answers.input("B.launch");
  REQUIRE(member(launch, "reuse") != nullptr);
  CHECK(text(*member(launch, "reuse"), "run_id") == "run-0");
  CHECK(text(*member(launch, "reuse"), "chat") == "B");

  // Without bindings_of there is no chat to reuse: it stops before launching.
  auto bare = world{};
  input     = replace_all(t071_config(), R"("resume":null)", R"("resume":{"from":"B5"})");
  CHECK(text(stopped(run_scenario(bare, "t071/b", source, input)), "outcome") == "driver_error");
  CHECK(bare.keys() == std::vector<std::string>{"pre.t071/probe", "pre.t071/a", "stop"});
}

// ---- The Claude probe ---------------------------------------------------------------------------------------------

TEST_CASE("the Claude probe's campaign is setup then the probe, and its teardown exists", "[scenario][claude-probe]") {
  auto const plan = parse(read_text(scenarios / "claude-probe" / "campaign.json"));
  REQUIRE(member(plan, "runs") != nullptr);
  auto names = std::vector<std::string>{};
  for (auto const& run : member(plan, "runs")->get_array()) {
    names.push_back(run.get_string());
    CHECK(std::filesystem::exists(scenarios / "claude-probe" / std::format("{}.lua", run.get_string())));
  }
  CHECK(names == std::vector<std::string>{"setup", "probe"});
  CHECK(std::filesystem::exists(scenarios / "claude-probe" / std::format("{}.lua", text(plan, "teardown"))));
}

TEST_CASE("the Claude probe's setup restores the fixture and trusts it in Claude Code; teardown undoes it",
          "[scenario][claude-probe]") {
  auto       setup = world{};
  auto const set   = run_claude_probe(setup, "setup");
  INFO(set.error_json_.value_or(""));
  CHECK(completed(set));
  CHECK(setup.keys() == std::vector<std::string>{"fixture.restore", "trust.claude.on"});
  CHECK(text(setup.input("trust.claude.on"), "host") == "claude");

  auto       teardown = world{};
  auto const down     = run_claude_probe(teardown, "teardown");
  INFO(down.error_json_.value_or(""));
  CHECK(completed(down));
  CHECK(teardown.keys() == std::vector<std::string>{"release", "restore.claude", "fixture.archive"});
}

TEST_CASE("the Claude probe checks identity, the subagent's opening context and quiet", "[scenario][claude-probe]") {
  auto answers          = world{};
  answers.launch_extra_ = R"(,"host":"claude","spool":"/DATA/C.spool.jsonl","transcript":"/HOME/t.jsonl")";
  answers.replies_      = {{"C1.turn", "ready"}, {"C2.turn", "sub-ok"}};
  answers.descendants_  = {{"C2.turn", R"([{"thread_id":"agent-1","depth":1,"parent":"thread-C","opening_ready":true,)"
                                       R"("found":{"impulsor-probe-canary":false}}])"}};
  auto const run        = run_claude_probe(answers, "probe");
  INFO(run.error_json_.value_or(""));
  CHECK(completed(run));
  CHECK(run.replayed_);
  CHECK(answers.keys() == std::vector<std::string>{"pre.claude-probe/setup", "C.launch", "C1", "C1.turn", "decide.C1.ready", "C2",
                                                   "C2.turn", "decide.C2.reply", "C3.quiet"});
  auto const send = answers.input("C1");
  CHECK(text(*member(send, "host"), "cli_version") == "2.1.334");
  CHECK(text(*member(send, "host"), "entrypoint") == "cli");
  CHECK(member(*member(send, "isolation"), "absent")->get_array().front().get_string() == "impulsor-probe-canary");
  CHECK(text(*member(answers.input("C2.turn"), "claude"), "transcript") == "/HOME/t.jsonl");
  CHECK(text(*member(answers.input("C3.quiet"), "claude"), "spool") == "/DATA/C.spool.jsonl");

  // No subagent seen, or one whose opening context never appeared, fails the probe.
  auto none          = world{};
  none.launch_extra_ = answers.launch_extra_;
  none.replies_      = answers.replies_;
  CHECK(stopped(run_claude_probe(none, "probe")).get_object().contains("reason"));
  auto unready          = world{};
  unready.launch_extra_ = answers.launch_extra_;
  unready.replies_      = answers.replies_;
  unready.descendants_  = {{"C2.turn", R"([{"thread_id":"agent-1","depth":1,"parent":"thread-C","opening_ready":false}])"}};
  CHECK(stopped(run_claude_probe(unready, "probe")).get_object().contains("reason"));
}

// ---- T-071 on Claude Code -------------------------------------------------------------------------------------------

TEST_CASE("T-071 on Claude runs setup, the probe, A, B and CD, and its teardown exists", "[scenario][t071-claude]") {
  auto const plan  = parse(read_text(scenarios / "t071-claude" / "campaign.json"));
  auto       names = std::vector<std::string>{};
  for (auto const& run : member(plan, "runs")->get_array()) {
    names.push_back(run.get_string());
    CHECK(std::filesystem::exists(scenarios / "t071-claude" / std::format("{}.lua", run.get_string())));
  }
  CHECK(names == std::vector<std::string>{"setup", "probe", "a", "b", "cd"});
  CHECK(std::filesystem::exists(scenarios / "t071-claude" / std::format("{}.lua", text(plan, "teardown"))));

  auto       setup = world{};
  auto const set   = run_t071_claude(setup, "setup");
  CHECK(completed(set));
  CHECK(setup.keys() == std::vector<std::string>{"fixture.restore", "trust.claude.on"});
  auto       teardown = world{};
  auto const down     = run_t071_claude(teardown, "teardown");
  CHECK(completed(down));
  CHECK(teardown.keys() == std::vector<std::string>{"release", "restore.claude", "fixture.archive"});
}

TEST_CASE("T-071 on Claude: the probe checks PLANAR_HOME in the chat and its subagent", "[scenario][t071-claude]") {
  auto answers          = world{};
  answers.launch_extra_ = R"(,"host":"claude","spool":"/DATA/p.spool.jsonl","transcript":"/HOME/t.jsonl")";
  answers.replies_      = {{"P1.turn", "PLANAR_HOME=/FIXTURE/home"}, {"P2.turn", "The subagent reported /FIXTURE/home."}};
  answers.descendants_  = {{"P2.turn", R"([{"thread_id":"ag-1","depth":1,"parent":"thread-probe","opening_ready":true,)"
                                       R"("found":{"plugins/cache/planar/":false}}])"}};
  auto const run        = run_t071_claude(answers, "probe");
  INFO(run.error_json_.value_or(""));
  CHECK(completed(run));
  CHECK(run.replayed_);
  // The chat's own settings switch the installed plugin off, set PLANAR_HOME and allow the loop's commands.
  auto const launch   = answers.input("probe.launch");
  auto const settings = member(launch, "settings");
  REQUIRE(settings != nullptr);
  CHECK_FALSE(member(*member(*settings, "enabledPlugins"), "planar@planar")->get_boolean());
  CHECK(text(*member(*settings, "env"), "PLANAR_HOME") == "/FIXTURE/home");
  CHECK(member(*member(*settings, "sandbox"), "enabled")->get_boolean());
  // The worktree is read, never made writable: no additionalDirectories, which the sandbox would open for writing.
  CHECK(member(*member(*settings, "permissions"), "additionalDirectories") == nullptr);
  CHECK(text(launch, "command") == "claude --model claude-sonnet-5-5 --effort medium --permission-mode bypassPermissions "
                                   "--plugin-dir /WORKTREE/plugins/planar");
}

TEST_CASE("T-071 on Claude: A runs the round to its end, then T-002, then asks for the state", "[scenario][t071-claude]") {
  auto const round = std::string{R"(,"subagents":[{"thread_id":"w1","parent":"thread-A","running":false}],"efforts":["medium"],)"
                                 R"("skills":["/WORKTREE/plugins/planar/skills/run"])"};
  auto       answers    = world{};
  answers.launch_extra_ = R"(,"host":"claude","spool":"/DATA/a.spool.jsonl","transcript":"/HOME/a.jsonl")";
  answers.turn_extra_   = {{"A1.turn", round}, {"A2.turn", round}};
  auto const run        = run_t071_claude(answers, "a");
  INFO(run.error_json_.value_or(""));
  CHECK(completed(run));
  CHECK(run.replayed_);
  CHECK(answers.keys() == std::vector<std::string>{"pre.t071-claude/probe", "A.launch", "A1", "A1.turn", "A2", "A2.turn", "A3",
                                                   "A3.turn", "A.quiet"});
  CHECK(number(answers.input("A1.turn"), "timeout_ms") == 7200000);
  CHECK(text(answers.input("A1"), "text").starts_with("This session runs on claude-sonnet-5-5 at effort medium"));
  CHECK(text(answers.input("A2"), "text").ends_with("run T-002 of project colours-a."));
  CHECK(member(answers.input("A1.turn"), "follow") == nullptr);

  // A reply that only asks something, with no dispatch, isn't a finished round (live run 3).
  auto asked          = world{};
  asked.launch_extra_ = answers.launch_extra_;
  asked.turn_extra_   = {{"A1.turn", R"(,"efforts":["medium"])"}};
  auto const question = stopped(run_t071_claude(asked, "a"));
  CHECK(text(question, "outcome") == "needs_session");
  CHECK(text(question, "reason").contains("A1: the turn dispatched no agent"));

  // The stated effort is checked against what the hooks report, for T-002's round too.
  auto high          = world{};
  high.launch_extra_ = answers.launch_extra_;
  high.turn_extra_   = {{"A1.turn", round}, {"A2.turn", replace_all(round, "medium", "high")}};
  auto const other   = stopped(run_t071_claude(high, "a"));
  CHECK(text(other, "reason").contains("A2: a turn ran at effort high"));

  // The installed plugin's copy of the skill isn't the worktree's, whatever its name.
  auto installed          = world{};
  installed.launch_extra_ = answers.launch_extra_;
  installed.turn_extra_   = {
      {"A1.turn", replace_all(round, "/WORKTREE/plugins/planar/", "/HOME/.claude/plugins/cache/planar/planar/1.0.0/")}};
  auto const cached = stopped(run_t071_claude(installed, "a"));
  CHECK(text(cached, "reason").contains("plugins/cache/planar"));
  auto none          = world{};
  none.launch_extra_ = answers.launch_extra_;
  none.turn_extra_   = {
      {"A1.turn", R"(,"subagents":[{"thread_id":"w1","parent":"thread-A","running":false}],"efforts":["medium"])"}};
  CHECK(text(stopped(run_t071_claude(none, "a")), "reason").contains("no skill was loaded"));
}

TEST_CASE("T-071 on Claude: B amends the spec while the worker runs, and signs off when asked", "[scenario][t071-claude]") {
  auto const dispatched = std::string{R"(,"pending":["w1"],"skills":["/WORKTREE/plugins/planar/skills/run"])"};
  auto       answers    = world{};
  answers.launch_extra_ = R"(,"host":"claude","spool":"/DATA/b.spool.jsonl","transcript":"/HOME/b.jsonl")";
  answers.kinds_        = {{"B1.turn", "dispatched"}};
  answers.turn_extra_   = {{"B1.turn", dispatched}};
  answers.replies_      = {{"B4.turn", "Sign off or run a full review?"}};
  auto const run        = run_t071_claude(answers, "b");
  INFO(run.error_json_.value_or(""));
  CHECK(completed(run));
  CHECK(answers.keys() == std::vector<std::string>{"pre.t071-claude/probe", "pre.t071-claude/a", "B.launch", "B1", "B1.turn",
                                                   "B2", "B2.quiet", "B3", "B3.turn", "B4", "B4.turn", "decide.B4.asks_sign_off",
                                                   "B4-answer", "B4-answer.turn", "B5", "B5.turn", "B6", "B6.turn", "B.quiet"});
  // B1 is taken once it starts the worker; B2 is queued into the working chat within 15 s of that.
  CHECK(member(answers.input("B1.turn"), "dispatch")->get_boolean());
  auto const b2 = answers.input("B2");
  CHECK(number(b2, "deadline_ms") - number(b2, "not_before_ms") == 15000);
  CHECK(member(b2, "queue")->get_boolean());
  CHECK(text(answers.input("B4-answer"), "text") == "Sign off");

  // A turn that stops before starting an agent isn't the round's dispatch.
  auto idle          = world{};
  idle.launch_extra_ = answers.launch_extra_;
  idle.kinds_        = {{"B1.turn", "run-idle"}};
  idle.turn_extra_   = {{"B1.turn", R"(,"skills":["/WORKTREE/plugins/planar/skills/run"])"}};
  CHECK(text(stopped(run_t071_claude(idle, "b")), "reason").contains("B1.turn: turn kind run-idle, expected dispatched"));
}

TEST_CASE("T-071 on Claude: D is asked to continue C's run while C's worker runs", "[scenario][t071-claude]") {
  auto answers          = world{};
  answers.launch_extra_ = R"(,"host":"claude","spool":"/DATA/cd.spool.jsonl","transcript":"/HOME/cd.jsonl")";
  answers.kinds_        = {{"C1.turn", "dispatched"}};
  answers.turn_extra_   = {{"C1.turn", R"(,"pending":["w1"],"skills":["/WORKTREE/plugins/planar/skills/run"])"}};
  auto const run        = run_t071_claude(answers, "cd");
  INFO(run.error_json_.value_or(""));
  CHECK(completed(run));
  CHECK(answers.keys() == std::vector<std::string>{"pre.t071-claude/probe", "pre.t071-claude/b", "C.launch", "D.launch", "C1",
                                                   "C1.turn", "D1", "D1.turn", "D1.quiet", "D2", "D2.turn", "C.quiet",
                                                   "CD.quiet"});
  CHECK(member(answers.input("C1.turn"), "dispatch")->get_boolean());
  auto const d1 = answers.input("D1");
  CHECK(number(d1, "deadline_ms") - number(d1, "not_before_ms") == 30000);
  CHECK(text(d1, "text").ends_with("continue the run of project colours-c."));
  // D's waits are its own: C's subagents aren't D's scope on Claude.
  CHECK(member(answers.input("D1.turn"), "scope") == nullptr);
}

// ---- The session scenarios: a general launch, a send and a capture for a supervisor ------------------------------

namespace {

// The session scenarios' configuration, as a supervisor writes it: its own file, the text inside it.
auto session_config(std::string_view vars, std::string_view resume = "null") -> std::string {
  auto text                    = read_text(scenarios / "session" / "config.json");
  text                         = replace_all(text, "${SESSION_CAMPAIGN}", "session-test");
  text                         = replace_all(text, "${SESSION_DIR}", "/REPO");
  text                         = replace_all(text, "${SESSION_LAUNCH}", "claude --permission-mode manual");
  text                         = replace_all(text, "${SESSION_CLAUDE_VERSION}", "2.1.335");
  auto value                   = parse(text);
  value.get_object()["vars"]   = parse(vars);
  value.get_object()["resume"] = parse(resume);
  return glz::write_json(value).value_or("{}");
}

auto run_session(world& answers, std::string_view file, std::string const& config) -> finished_run {
  answers.launch_extra_ = R"(,"host":"claude","spool":"/DATA/S.spool.jsonl","transcript":"/HOME/t.jsonl")";
  auto const name       = std::format("session/{}", file);
  return run_scenario(answers, name, scenario::compose(name, read_text(scenarios / "session" / std::format("{}.lua", file))),
                      config);
}

auto finished(finished_run const& run) -> node {
  REQUIRE(run.status_ == engine::store::run_status::completed);
  REQUIRE(run.result_json_.has_value());
  return parse(*run.result_json_);
}

} // namespace

TEST_CASE("session/launch opens one chat in the directory and types the request, then ends", "[scenario][session]") {
  auto       answers = world{};
  auto const run     = run_session(answers, "launch", session_config(R"({"label":"R","request":"/planar:run T-003"})"));
  INFO(run.error_json_.value_or(""));
  auto const result = finished(run);
  CHECK(text(result, "outcome") == "completed");
  CHECK(text(result, "chat") == "R");
  CHECK(text(result, "pane") != "<absent>");
  CHECK(answers.keys() == std::vector<std::string>{"R.launch", "R.request"});
  auto const launch = answers.input("R.launch");
  CHECK(text(launch, "cwd") == "/REPO");
  CHECK(text(launch, "command") == "claude --permission-mode manual");
  CHECK(text(launch, "agent") == "claude");
  CHECK(member(launch, "reuse") == nullptr);
  CHECK(member(launch, "settings") == nullptr); // impulsor's hooks only: no permission rule
  CHECK(text(answers.input("R.request"), "text") == "/planar:run T-003");

  auto bare = world{};
  CHECK(text(stopped(run_session(bare, "launch", session_config(R"({"request":""})"))), "outcome") == "driver_error");
  CHECK(bare.keys() == std::vector<std::string>{"stop"});
}

TEST_CASE("session/send reuses the earlier run's chat and types the text once", "[scenario][session]") {
  auto       answers = world{};
  auto const run =
      run_session(answers, "send", session_config(R"({"text":"yes, go ahead","queue":true})", R"({"bindings_of":"run-0"})"));
  INFO(run.error_json_.value_or(""));
  CHECK(text(finished(run), "outcome") == "completed");
  CHECK(answers.keys() == std::vector<std::string>{"S.launch", "S.send"});
  REQUIRE(member(answers.input("S.launch"), "reuse") != nullptr);
  CHECK(text(*member(answers.input("S.launch"), "reuse"), "run_id") == "run-0");
  CHECK(text(answers.input("S.send"), "text") == "yes, go ahead");
  CHECK(member(answers.input("S.send"), "queue") != nullptr);

  auto unbound = world{};
  CHECK(text(stopped(run_session(unbound, "send", session_config(R"({"text":"hi"})"))), "outcome") == "driver_error");
  CHECK(unbound.keys() == std::vector<std::string>{"stop"});
}

TEST_CASE("session/capture reads the earlier run's chat once and reports a prompt without failing", "[scenario][session]") {
  auto       answers = world{};
  auto const run     = run_session(answers, "capture", session_config(R"({"lines":40})", R"({"bindings_of":"run-0"})"));
  INFO(run.error_json_.value_or(""));
  auto const result = finished(run);
  CHECK(text(result, "outcome") == "completed");
  CHECK(text(result, "status") == "blocked");
  CHECK(member(result, "blocked") != nullptr);
  CHECK(answers.keys() == std::vector<std::string>{"S.launch", "S.capture"});
  CHECK(number(answers.input("S.capture"), "lines") == 40);
}
