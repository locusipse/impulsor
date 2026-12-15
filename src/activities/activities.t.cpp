// The engine-bound impulsor activities: their frozen contracts, the engine adapter, and the bookkeeping and campaign
// activities that touch only the engine's records. The terminal and host work is tested in driver.t.cpp. Operations are
// driven round by round with a manual clock; two cases run a scenario through the engine's runtime.
#include <catch2/catch_test_macros.hpp>
#include <glaze/json.hpp>

import centurion.engine.activity;
import centurion.engine.async;
import centurion.engine.crypto;
import centurion.engine.extension;
import centurion.engine.runtime;
import centurion.engine.scheduler;
import centurion.engine.store;
import impulsor.activities;
import impulsor.backend;
import impulsor.digest;
import impulsor.host.codex;
import impulsor.session;
import std;

namespace {

namespace activities = impulsor::activities;
namespace backend    = impulsor::backend;
namespace session    = impulsor::session;
namespace codex      = impulsor::host::codex;
namespace engine     = centurion::engine;

using node        = glz::generic;
using clock_point = std::chrono::system_clock::time_point;

auto const fixture_dir = std::string{"/FIXTURE"};

constexpr auto synthetic_thread = std::string_view{"01a22800-0000-7000-8000-000000000042"};

auto at(std::string_view text) -> clock_point {
  auto const parsed = codex::parse_time(text);
  REQUIRE(parsed.has_value());
  return std::chrono::time_point_cast<clock_point::duration>(*parsed);
}

// A sessions folder under the temporary directory, removed afterwards, where a synthetic rollout is written.
class sessions_folder {
  static inline auto    next_folder = std::atomic_uint64_t{};
  std::filesystem::path _root;

public:
  sessions_folder()
      : _root(std::filesystem::temp_directory_path() / std::format("impulsor-activities-{}-{}",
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
  activities::services   services_;
  std::string            pane_;

  explicit stage(clock_point start) : now_(start) {
    services_.terminal_ = &adapter_;
    services_.sessions_ = &sessions_;
    services_.now_      = [this] { return now_; };
    auto const ws       = guard_.create_workspace("impulsor-test", fixture_dir);
    REQUIRE(ws.has_value());
    pane_ = ws->pane_id_;
  }

  auto start(activities::kind which, std::string input, activities::evidence_hooks hooks = {})
      -> std::unique_ptr<activities::operation> {
    return activities::start(which,
                             activities::request{.run_id_ = "run-1", .command_key_ = "A1", .input_json_ = std::move(input)},
                             services_, std::move(hooks));
  }

  // Advances @p operation until it finishes, moving the clock by each requested delay and calling @p between after
  // each round. Gives up after @p rounds.
  auto drive(activities::operation& operation, std::function<void(std::size_t)> const& between = {}, std::size_t rounds = 20'000)
      -> activities::result {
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

auto flag(node const& value, std::string_view path) -> std::optional<bool> {
  auto const* found = member(value, path);
  return found != nullptr && found->is_boolean() ? std::optional{found->get_boolean()} : std::nullopt;
}

auto size_of(node const& value, std::string_view path) -> std::size_t {
  auto const* found = member(value, path);
  return found != nullptr && found->is_array() ? found->get_array().size() : 0U;
}

auto parsed(activities::result const& result) -> node {
  INFO(result.error_message_);
  REQUIRE(result.status_ == activities::result_status::succeeded);
  REQUIRE(result.result_json_.has_value());
  auto value = node{};
  REQUIRE_FALSE(glz::read_json(value, *result.result_json_));
  return value;
}

auto synthetic_head() -> std::string {
  return std::format(
      R"({{"timestamp":"2026-11-29T10:00:00.000Z","type":"session_meta","payload":{{"id":"{}","source":"vscode","cli_version":"0.172.0","originator":"codex-tui"}}}}
{{"timestamp":"2026-11-29T10:00:01.000Z","type":"event_msg","payload":{{"type":"task_started","turn_id":"a"}}}}
{{"timestamp":"2026-11-29T10:00:01.100Z","type":"response_item","payload":{{"type":"message","role":"user"}}}}
)",
      synthetic_thread);
}

} // namespace

// ---- Contracts ---------------------------------------------------------------------------------------------------

TEST_CASE("each activity has a namespaced contract with the effect class its recovery needs", "[activities][contract]") {
  namespace store = engine::store;
  CHECK(activities::qualified_name(activities::kind::send) == "impulsor.send@1");
  CHECK(activities::qualified_name(activities::kind::await_turn) == "impulsor.await_turn@1");
  CHECK(activities::descriptor(activities::kind::launch).effect_ == store::activity_effect::at_most_once);
  CHECK(activities::descriptor(activities::kind::send).effect_ == store::activity_effect::reconcilable);
  CHECK(activities::descriptor(activities::kind::await_turn).effect_ == store::activity_effect::pure);
  CHECK(activities::descriptor(activities::kind::capture).effect_ == store::activity_effect::pure);
  CHECK(activities::descriptor(activities::kind::send).required_capabilities_ ==
        std::vector<std::string>{std::string(activities::terminal_capability), std::string(activities::host_capability)});
  for (auto const which : activities::all_kinds) {
    auto const contract = activities::descriptor(which);
    CHECK(contract.namespace_ == "impulsor");
    CHECK(contract.input_schema_digest_.size() == 64U);
    auto schema = node{};
    CHECK_FALSE(glz::read_json(schema, activities::input_schema(which)));
  }
  CHECK(activities::descriptor(activities::kind::send).input_schema_digest_ !=
        activities::descriptor(activities::kind::launch).input_schema_digest_);
}

TEST_CASE("malformed input fails the activity without touching the backend", "[activities][contract]") {
  auto       bench  = stage(at("2026-11-29T10:00:00.000Z"));
  auto const before = bench.fake_.calls().size();
  for (auto const& [which, input] : std::vector<std::pair<activities::kind, std::string>>{
           {activities::kind::send, R"({"pane_id":"p1","text":"hi"})"},
           {activities::kind::send, R"({"pane_id":"p1","thread_id":"t","text":"hi","surprise":1})"},
           {activities::kind::launch, R"({"label":"A"})"},
           {activities::kind::await_turn, "not json"},
           {activities::kind::capture, "{}"}}) {
    auto const result = bench.drive(*bench.start(which, input));
    CHECK(result.status_ == activities::result_status::failed);
    CHECK(result.error_class_ == "invalid_input");
  }
  CHECK(bench.fake_.calls().size() == before);
}

TEST_CASE("impulsor.digest agrees with the engine's sha256_hex", "[activities][digest]") {
  // The evidence digests the library writes must stay equal to the ones the engine wrote.
  auto text = std::string{};
  for (auto length = std::size_t{}; length <= 300; ++length) {
    CHECK(impulsor::digest::sha256_hex(text) == engine::crypto::sha256_hex(text));
    text.push_back(static_cast<char>(length * 31U + 7U));
  }
  auto big = std::string(1U << 20U, '\0');
  for (auto i = std::size_t{}; i < big.size(); ++i) {
    big[i] = static_cast<char>((i * 2654435761U) >> 13U);
  }
  CHECK(impulsor::digest::sha256_hex(big) == engine::crypto::sha256_hex(big));
}

// ---- Through the engine ------------------------------------------------------------------------------------------

TEST_CASE("a v5 scenario calls the activities through the engine's extension registry", "[activities][engine]") {
  namespace rt        = engine::runtime;
  auto       folder   = sessions_folder{};
  auto       fake     = backend::fake{};
  auto       guard    = backend::owned{fake};
  auto       adapter  = session::terminal_host{guard};
  auto       sessions = codex::session_index(folder.root(), std::nullopt);
  auto const ws       = guard.create_workspace("impulsor-test", fixture_dir);
  REQUIRE(ws.has_value());
  fake.script_agent(ws->pane_id_, "codex", {backend::agent_status::idle});
  fake.script_screens(ws->pane_id_, {"› "});

  auto with      = activities::services{};
  with.terminal_ = &adapter;
  with.sessions_ = &sessions;
  auto result    = std::optional<std::string>{};
  {
    auto executor = engine::async::thread_executor{};
    auto registry = std::make_shared<engine::extension::registry>();
    REQUIRE(activities::register_activities(*registry, with, executor).has_value());
    CHECK(registry->size() == activities::all_kinds.size());
    {
      auto host = rt::runtime::open(rt::runtime_options{.database_ = {.path_ = ":memory:"}, .extensions_ = registry});
      REQUIRE(host.has_value());
      auto const run = rt::start_script_run(*host, rt::script_start{
                                                       .source_         = R"(local input = json.decode(workflow.input())
local seen = json.decode(workflow.activity("C1", "impulsor.capture@1", json.encode({pane_id = input.pane})))
local refused = json.decode(workflow.activity("C2", "impulsor.capture@1", json.encode({pane_id = "p999"})))
workflow.complete(json.encode({status = seen.status, outcome = seen.outcome, refused = refused.outcome})))",
                                                       .name_           = "capture",
                                                       .engine_version_ = "lua-5.5-v5",
                                                       .input_json_     = std::format(R"({{"pane":"{}"}})", ws->pane_id_),
                                                       .principal_      = "local",
                                                       .auto_resume_    = true,
                                                       .grants_         = activities::grants(),
                                                   });
      REQUIRE(run.has_value());
      REQUIRE(host->start().has_value());
      auto const settled = host->run_until_settled(run->id_, std::chrono::seconds{20});
      REQUIRE(host->stop().has_value());
      REQUIRE(settled.has_value());
      REQUIRE(settled->run_.has_value());
      INFO(settled->run_->error_json_.value_or(""));
      result = settled->run_->result_json_;
    }
  }
  CHECK(result == R"({"outcome":"ok","refused":"driver_error","status":"idle"})");
}

TEST_CASE("a send through the engine records its intent and outcome as effect evidence", "[activities][engine][evidence]") {
  namespace rt        = engine::runtime;
  namespace store     = engine::store;
  auto       folder   = sessions_folder{};
  auto       fake     = backend::fake{};
  auto       guard    = backend::owned{fake};
  auto       adapter  = session::terminal_host{guard};
  auto       sessions = codex::session_index(folder.root(), std::nullopt);
  auto const ws       = guard.create_workspace("impulsor-test", fixture_dir);
  REQUIRE(ws.has_value());
  fake.script_agent(ws->pane_id_, "codex", {backend::agent_status::idle});

  // The last turn ended; the one the send opens is stamped a little ahead of the wall clock, so it counts as after it.
  auto const stamp = [](clock_point when) {
    return std::format("{:%Y-%m-%dT%H:%M:%S}Z", std::chrono::floor<std::chrono::milliseconds>(when));
  };
  auto const wall = std::chrono::system_clock::now();
  folder.write_synthetic(
      synthetic_thread,
      synthetic_head() + std::format(R"({{"timestamp":"{}","type":"event_msg","payload":{{"type":"task_complete","turn_id":"a"}}}}
{{"timestamp":"{}","type":"event_msg","payload":{{"type":"task_started","turn_id":"b"}}}}
)",
                                     stamp(wall - std::chrono::seconds{5}), stamp(wall + std::chrono::seconds{3})));

  auto with          = activities::services{};
  with.terminal_     = &adapter;
  with.sessions_     = &sessions;
  with.timing_.poll_ = std::chrono::milliseconds{20};
  auto result        = std::optional<std::string>{};
  auto records       = std::vector<store::activity_effect_record>{};
  {
    auto executor = engine::async::thread_executor{};
    auto registry = std::make_shared<engine::extension::registry>();
    REQUIRE(activities::register_activities(*registry, with, executor).has_value());
    {
      auto host = rt::runtime::open(rt::runtime_options{.database_ = {.path_ = ":memory:"}, .extensions_ = registry});
      REQUIRE(host.has_value());
      with.evidence_    = &host->activities();
      with.identifiers_ = [&host] { return host->new_identifier(); };
      auto const run    = rt::start_script_run(
          *host, rt::script_start{
                     .source_         = R"(local input = json.decode(workflow.input())
local sent = json.decode(workflow.activity("S1", "impulsor.send@1", json.encode({pane_id = input.pane, thread_id = input.thread, text = "Continue."})))
workflow.complete(json.encode({outcome = sent.outcome, turn = sent.turn_id})))",
                     .name_           = "send",
                     .engine_version_ = "lua-5.5-v5",
                     .input_json_     = std::format(R"({{"pane":"{}","thread":"{}"}})", ws->pane_id_, synthetic_thread),
                     .principal_      = "local",
                     .auto_resume_    = true,
                     .grants_         = activities::grants(),
                 });
      REQUIRE(run.has_value());
      REQUIRE(host->start().has_value());
      auto const settled = host->run_until_settled(run->id_, std::chrono::seconds{20});
      REQUIRE(host->stop().has_value());
      REQUIRE(settled.has_value());
      REQUIRE(settled->run_.has_value());
      INFO(settled->run_->error_json_.value_or(""));
      result            = settled->run_->result_json_;
      auto const events = host->workflows().events(run->id_);
      REQUIRE(events.has_value());
      auto const scheduled =
          std::ranges::find_if(*events, [](auto const& event) { return event.command_key_ == "S1" && event.activity_id_; });
      REQUIRE(scheduled != events->end());
      auto found = host->activities().effect_records(*scheduled->activity_id_);
      REQUIRE(found.has_value());
      records = std::move(*found);
    }
  }
  CHECK(result == R"({"outcome":"ok","turn":"b"})");
  REQUIRE(records.size() == 2U);
  CHECK(records[0].kind_ == store::effect_record_kind::intent);
  CHECK(records[0].operation_key_ == "send");
  CHECK(records[0].content_json_.contains(synthetic_thread));
  CHECK(records[1].kind_ == store::effect_record_kind::evidence);
  CHECK(records[1].operation_key_ == "send/outcome");
  CHECK(records[1].terminal_);
  CHECK(records[1].content_json_.contains(R"("turn_id":"b")"));
}

TEST_CASE("decide echoes its decision, and stop always fails with the run's outcome and reason", "[activities][bookkeeping]") {
  auto       bench   = stage(at("2026-11-29T10:00:00.000Z"));
  auto const decided = parsed(
      bench.drive(*bench.start(activities::kind::decide, R"({"name":"B4.asks","value":true,"detail":{"hits":["sign off"]}})")));
  CHECK(text(decided, "outcome") == "ok");
  CHECK(flag(decided, "value") == true);
  CHECK(size_of(decided, "detail.hits") == 1U);

  auto const stopped =
      bench.drive(*bench.start(activities::kind::stop, R"({"outcome":"blocked","reason":"A2: approval showing"})"));
  CHECK(stopped.status_ == activities::result_status::failed);
  CHECK(stopped.error_class_ == "stopped");
  CHECK(stopped.error_json_ == R"({"code":"stopped","outcome":"blocked","reason":"A2: approval showing","retryable":false})");
  CHECK_FALSE(activities::to_engine(stopped).retry_after_.has_value());

  auto const refused = bench.drive(*bench.start(activities::kind::stop, R"({"outcome":"completed","reason":"x"})"));
  CHECK(refused.error_class_ == "invalid_input");
  CHECK(bench.fake_.calls().size() == 1U); // only the bench's own workspace
  CHECK(activities::descriptor(activities::kind::stop).required_capabilities_.empty());
}

// ---- impulsor.precondition ---------------------------------------------------------------------------------------

TEST_CASE("a precondition passes only when the latest run of the scenario ended as required (R22)",
          "[activities][precondition]") {
  auto       bench  = stage(at("2026-11-29T10:00:00.000Z"));
  auto const input  = R"({"campaign":"c1","scenario":"t071/probe","outcome":"completed"})";
  auto       latest = std::optional<activities::earlier_run>{};
  auto       asked  = std::string{};
  bench.services_.latest_run_ =
      [&](std::string_view campaign, std::string_view scenario,
          std::string_view excluding) -> std::expected<std::optional<activities::earlier_run>, std::string> {
    asked = std::format("{} {} {}", campaign, scenario, excluding);
    return latest;
  };
  auto const ask = [&] { return parsed(bench.drive(*bench.start(activities::kind::precondition, input))); };

  auto none = ask();
  CHECK(text(none, "outcome") == "needs_session");
  CHECK(text(none, "reason") == "no run of t071/probe in campaign c1");
  CHECK(asked == "c1 t071/probe run-1");

  latest = activities::earlier_run{.run_id_ = "r0", .outcome_ = std::nullopt};
  CHECK(text(ask(), "reason") == "the latest run of t071/probe (r0) hasn't ended");
  latest = activities::earlier_run{.run_id_ = "r0", .outcome_ = "blocked"};
  CHECK(text(ask(), "reason") == "the latest run of t071/probe (r0) ended blocked, not completed");
  latest            = activities::earlier_run{.run_id_ = "r0", .outcome_ = "completed"};
  auto const passed = ask();
  CHECK(text(passed, "outcome") == "ok");
  CHECK(text(passed, "found_run") == "r0");

  bench.services_.latest_run_ = {};
  CHECK(text(ask(), "outcome") == "driver_error");
  CHECK(activities::descriptor(activities::kind::precondition).effect_ == engine::store::activity_effect::pure);
}
