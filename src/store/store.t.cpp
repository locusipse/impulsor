// planar-impulsor's tables in an engine database file: runs by campaign (R22), chat bindings and fixture locks (R13),
// releases (R23) and notes (R15).
#include <catch2/catch_test_macros.hpp>

import centurion.engine.runtime;
import centurion.engine.store;
import impulsor.store;
import std;

namespace {

namespace rt    = centurion::engine::runtime;
namespace store = impulsor::store;

using centurion::engine::store::timestamp;

auto at(std::int64_t ms) -> timestamp {
  return timestamp{std::chrono::milliseconds{1'800'000'000'000 + ms}};
}

// An engine database file with a few runs, removed afterwards.
class engine_file {
  std::filesystem::path    _path;
  std::vector<std::string> _runs;

public:
  explicit engine_file(int runs)
      : _path(std::filesystem::temp_directory_path() /
              std::format("impulsor-store-{}.db", std::chrono::steady_clock::now().time_since_epoch().count())) {
    auto host = rt::runtime::open(rt::runtime_options{.database_ = {.path_ = _path}});
    REQUIRE(host.has_value());
    for (auto index = 0; index < runs; ++index) {
      auto const run = rt::start_script_run(*host, rt::script_start{.source_         = R"(workflow.complete("{}"))",
                                                                    .name_           = "s",
                                                                    .engine_version_ = {},
                                                                    .input_json_     = "{}",
                                                                    .principal_      = "local",
                                                                    .auto_resume_    = false,
                                                                    .budget_         = {}});
      REQUIRE(run.has_value());
      _runs.push_back(run->id_);
    }
  }
  ~engine_file() {
    auto error = std::error_code{};
    for (auto const* suffix : {"", "-wal", "-shm"}) {
      std::filesystem::remove(_path.string() + suffix, error);
    }
  }
  engine_file(engine_file const&)                    = delete;
  auto operator=(engine_file const&) -> engine_file& = delete;
  engine_file(engine_file&&)                         = delete;
  auto operator=(engine_file&&) -> engine_file&      = delete;

  [[nodiscard]] auto path() const -> std::filesystem::path const& {
    return _path;
  }
  [[nodiscard]] auto run(std::size_t index) const -> std::string const& {
    return _runs.at(index);
  }
};

auto open(engine_file const& file) -> store::tables {
  auto opened = store::tables::open(file.path());
  REQUIRE(opened.has_value());
  return std::move(*opened);
}

} // namespace

TEST_CASE("outcomes have the design's names and exit codes", "[store]") {
  for (auto const& [value, name, code] :
       {std::tuple{store::outcome::completed, "completed", 0}, std::tuple{store::outcome::driver_error, "driver_error", 2},
        std::tuple{store::outcome::needs_session, "needs_session", 3}, std::tuple{store::outcome::blocked, "blocked", 4},
        std::tuple{store::outcome::crash, "crash", 5}, std::tuple{store::outcome::nondeterministic, "nondeterministic", 6}}) {
    CHECK(store::to_string(value) == name);
    CHECK(store::parse_outcome(name) == value);
    CHECK(store::exit_code(value) == code);
  }
  CHECK_FALSE(store::parse_outcome("missed_window").has_value());
}

TEST_CASE("the tables open beside the engine's, and opening again applies nothing new", "[store]") {
  auto const file = engine_file(1);
  {
    auto first = open(file);
  }
  auto again = open(file);
  CHECK(again.record_start(store::run_record{.run_id_ = file.run(0), .campaign_ = "c", .scenario_ = "s", .started_at_ = at(0)})
            .has_value());
  // A run the engine doesn't have is refused.
  CHECK_FALSE(
      again.record_start(store::run_record{.run_id_ = "not-a-run", .campaign_ = "c", .scenario_ = "s", .started_at_ = at(0)})
          .has_value());
}

TEST_CASE("each run's fixture is kept after its campaign is released, most recently used first", "[store]") {
  auto const file   = engine_file(3);
  auto       tables = open(file);
  REQUIRE(tables.fixtures()->empty());
  REQUIRE(tables
              .record_start(store::run_record{
                  .run_id_ = file.run(0), .campaign_ = "c1", .scenario_ = "a", .started_at_ = at(0), .fixture_ = "/f1"})
              .has_value());
  REQUIRE(tables
              .record_start(store::run_record{
                  .run_id_ = file.run(1), .campaign_ = "c2", .scenario_ = "a", .started_at_ = at(1), .fixture_ = "/f2"})
              .has_value());
  // A run without a recorded fixture, as before migration 0002.
  REQUIRE(
      tables.record_start(store::run_record{.run_id_ = file.run(2), .campaign_ = "c1", .scenario_ = "b", .started_at_ = at(2)})
          .has_value());
  REQUIRE(tables.lock_fixture("/f1", "c1", at(0)).has_value());
  REQUIRE(tables.release_campaign("c1", at(3)).has_value());
  CHECK(tables.fixtures() == std::vector<std::string>{"/f2", "/f1"});
  CHECK(tables.run(file.run(0))->value().fixture_ == "/f1");
  CHECK(tables.run(file.run(2))->value().fixture_.empty());
}

TEST_CASE("the latest run of a scenario in a campaign decides a precondition, and a later failure revokes it (R22)", "[store]") {
  auto const file   = engine_file(4);
  auto       tables = open(file);
  auto const start  = [&](std::size_t index, std::string_view campaign, std::string_view scenario, std::int64_t when) {
    REQUIRE(tables
                .record_start(store::run_record{.run_id_     = file.run(index),
                                                .campaign_   = std::string(campaign),
                                                .scenario_   = std::string(scenario),
                                                .started_at_ = at(when)})
                .has_value());
  };
  start(0, "c1", "t071/probe", 0);
  REQUIRE(tables.record_end(file.run(0), store::outcome::completed, at(10)).has_value());
  start(1, "c2", "t071/probe", 20); // another campaign
  REQUIRE(tables.record_end(file.run(1), store::outcome::blocked, at(30)).has_value());
  start(2, "c1", "t071/a", 40);

  auto latest = tables.latest_run("c1", "t071/probe", file.run(2));
  REQUIRE(latest.has_value());
  REQUIRE(latest->has_value());
  CHECK((**latest).run_id_ == file.run(0));
  CHECK((**latest).outcome_ == store::outcome::completed);
  CHECK((**latest).ended_at_ == at(10));

  start(3, "c1", "t071/probe", 50); // a later probe, not finished yet
  latest = tables.latest_run("c1", "t071/probe", file.run(2));
  REQUIRE(latest->has_value());
  CHECK((**latest).run_id_ == file.run(3));
  CHECK_FALSE((**latest).outcome_.has_value());
  REQUIRE(tables.record_end(file.run(3), store::outcome::needs_session, at(60)).has_value());
  CHECK((**tables.latest_run("c1", "t071/probe", file.run(2))).outcome_ == store::outcome::needs_session);
  CHECK_FALSE(tables.latest_run("c1", "t071/b", "")->has_value());
  CHECK((**tables.run(file.run(2))).scenario_ == "t071/a");
  auto const listed = tables.runs(2);
  REQUIRE(listed.has_value());
  REQUIRE(listed->size() == 2U);
  CHECK(listed->front().run_id_ == file.run(3)); // newest first
  auto const campaign = tables.campaign_runs("c1");
  REQUIRE(campaign.has_value());
  REQUIRE(campaign->size() == 3U);                 // run 1 is another campaign's
  CHECK(campaign->front().run_id_ == file.run(0)); // oldest first
  CHECK(campaign->back().run_id_ == file.run(3));
  CHECK(tables.campaign_runs("none")->empty());
}

TEST_CASE("chats stay registered after their run until their campaign is released (R13, R23)", "[store]") {
  auto const file   = engine_file(2);
  auto       tables = open(file);
  REQUIRE(
      tables.record_start(store::run_record{.run_id_ = file.run(0), .campaign_ = "c1", .scenario_ = "a", .started_at_ = at(0)})
          .has_value());
  REQUIRE(
      tables.record_start(store::run_record{.run_id_ = file.run(1), .campaign_ = "c2", .scenario_ = "a", .started_at_ = at(1)})
          .has_value());
  auto const chat = [&](std::size_t run, std::string label, std::int64_t pid) {
    return store::chat_binding{.run_id_       = file.run(run),
                               .chat_         = std::move(label),
                               .workspace_id_ = "w1",
                               .pane_id_      = std::format("p{}", pid),
                               .pid_          = pid,
                               .thread_id_    = "thread",
                               .launched_at_  = at(pid),
                               .released_at_  = std::nullopt};
  };
  REQUIRE(tables.bind_chat(chat(0, "A", 1)).has_value());
  REQUIRE(tables.bind_chat(chat(0, "B", 2)).has_value());
  REQUIRE(tables.bind_chat(chat(1, "A", 3)).has_value());
  CHECK_FALSE(tables.bind_chat(chat(0, "A", 4)).has_value()); // a run binds each chat once
  REQUIRE(tables.record_end(file.run(0), store::outcome::completed, at(5)).has_value());

  auto const chats = tables.chats(file.run(0));
  REQUIRE(chats.has_value());
  CHECK(chats->size() == 2U);
  CHECK(chats->front().pid_ == 1);
  CHECK(tables.registered_chats()->size() == 3U); // a completed run's chats are still registered

  CHECK(tables.lock_fixture("/FIXTURE", "c1", at(0)).value() == std::optional<std::string>{});
  CHECK(tables.lock_fixture("/FIXTURE", "c1", at(1)).value() == std::optional<std::string>{});
  CHECK(tables.lock_fixture("/FIXTURE", "c2", at(2)).value() == std::optional<std::string>{"c1"});

  CHECK(tables.release_campaign("c1", at(9)).value() == 2U);
  CHECK(tables.registered_chats()->size() == 1U);
  CHECK(tables.chats(file.run(0))->front().released_at_ == at(9));
  CHECK(tables.lock_fixture("/FIXTURE", "c2", at(10)).value() == std::optional<std::string>{});
}

TEST_CASE("notes are kept per run, apart from the engine's history (R15)", "[store]") {
  auto const file   = engine_file(1);
  auto       tables = open(file);
  REQUIRE(tables.record_start(store::run_record{.run_id_ = file.run(0), .campaign_ = "c", .scenario_ = "s", .started_at_ = at(0)})
              .has_value());
  auto const first = tables.add_note(store::note{
      .id_ = 0, .run_id_ = file.run(0), .ref_seq_ = 42, .author_ = "operator", .text_ = "B4 took long", .created_at_ = at(1)});
  REQUIRE(first.has_value());
  REQUIRE(tables
              .add_note(store::note{.id_         = 0,
                                    .run_id_     = file.run(0),
                                    .ref_seq_    = std::nullopt,
                                    .author_     = "human",
                                    .text_       = "ok",
                                    .created_at_ = at(2)})
              .has_value());
  CHECK_FALSE(tables
                  .add_note(store::note{.id_         = 0,
                                        .run_id_     = file.run(0),
                                        .ref_seq_    = std::nullopt,
                                        .author_     = "engine",
                                        .text_       = "x",
                                        .created_at_ = at(3)})
                  .has_value());
  auto const notes = tables.notes(file.run(0));
  REQUIRE(notes.has_value());
  REQUIRE(notes->size() == 2U);
  CHECK(notes->front().id_ == *first);
  CHECK(notes->front().ref_seq_ == 42);
  CHECK(notes->back().author_ == "human");
}
