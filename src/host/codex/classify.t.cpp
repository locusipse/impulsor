// Turn kinds (R18, R19), send outcomes (R1) and host question records (R3). The rerun-3 kinds are the ones the
// driver logged live (herdr-logs/rerun-3/driver-B.jsonl and driver-CD.jsonl), ported from the prototype's
// test_chat.py `Classification` cases. Sends and questions use synthetic records: no fixture has a steered send,
// and the one real question record is outside T-071, so its structure is rebuilt here without its text.
#include <catch2/catch_test_macros.hpp>

import impulsor.host.codex;
import std;

namespace {

namespace codex = impulsor::host::codex;

auto const sessions = std::filesystem::path{IMPULSOR_CODEX_TESTDATA} / "sessions";

constexpr auto rerun3_b = std::string_view{"01a2295e-f25d-7ea3-9bfe-a649bcff0196"};
constexpr auto rerun3_c = std::string_view{"01a2296f-d05c-7423-9eff-75e7e6bf7eb9"};
constexpr auto rerun3_d = std::string_view{"01a22970-0cc3-7821-9d7b-3c3e72813ad1"};

// The kind of every turn of a thread, each classified as of its own end, as a replay of the capture would.
auto kinds(std::string_view thread_id, std::vector<std::string> const& scope = {}) -> std::vector<std::string> {
  auto       index = codex::session_index(sessions, std::nullopt);
  auto const path  = index.find(thread_id);
  REQUIRE(path.has_value());
  auto const loaded = codex::load(*path);
  REQUIRE(loaded.has_value());
  auto result = std::vector<std::string>{};
  for (auto const& turn : codex::read_turns(loaded->records_)) {
    result.emplace_back(codex::to_string(codex::classify_turn(index, thread_id, turn, scope, turn.ended_time_).first));
  }
  return result;
}

auto at(std::string_view text) -> codex::timestamp {
  auto const parsed = codex::parse_time(text);
  REQUIRE(parsed.has_value());
  return *parsed;
}

auto finished(std::string_view started, std::string_view end_type) -> codex::turn {
  auto result          = codex::turn{};
  result.turn_id_      = "t";
  result.started_      = started;
  result.started_time_ = at(started);
  result.ended_        = "2026-11-29T10:01:00.000Z";
  result.ended_time_   = at("2026-11-29T10:01:00.000Z");
  result.end_type_     = end_type;
  return result;
}

auto child(bool running, std::string_view last_started) -> codex::child_state {
  return codex::child_state{.thread_id_ = "k", .parent_ = "p", .running_ = running, .last_started_ = at(last_started)};
}

auto records(std::string_view text) -> std::vector<codex::record> {
  return codex::rollout::parse(text).records_;
}

} // namespace

TEST_CASE("rerun 3 chat B's turns have the kinds the driver logged live", "[codex][classify]") {
  // B1 B2 B3 B4 B4-answer B5 B6
  CHECK(kinds(rerun3_b) ==
        std::vector<std::string>{"pre-yield", "run-idle", "run-idle", "run-idle", "run-idle", "pre-yield", "run-idle"});
}

TEST_CASE("rerun 3 chat C's turn is pre-yield", "[codex][classify]") {
  CHECK(kinds(rerun3_c) == std::vector<std::string>{"pre-yield"});
}

TEST_CASE("D is classified against C's orchestrator only when C is in its scope (finding 5, R18)", "[codex][classify]") {
  CHECK(kinds(rerun3_d, {std::string(rerun3_c)}) == std::vector<std::string>{"still-running", "pre-yield"});
  CHECK(kinds(rerun3_d).front() == "run-idle");
}

TEST_CASE("the turn kinds, from their definitions", "[codex][classify]") {
  auto const done    = finished("2026-11-29T10:00:00.000Z", "task_complete");
  auto const during  = std::vector{child(true, "2026-11-29T10:00:30.000Z")};
  auto const earlier = std::vector{child(true, "2026-11-29T09:59:00.000Z")};
  auto const idle    = std::vector{child(false, "2026-11-29T10:00:30.000Z")};
  CHECK(codex::classify(done, during) == codex::turn_kind::pre_yield);
  CHECK(codex::classify(done, earlier) == codex::turn_kind::still_running);
  CHECK(codex::classify(done, idle) == codex::turn_kind::run_idle);
  CHECK(codex::classify(done, {}) == codex::turn_kind::run_idle);
}

TEST_CASE("an aborted turn is never pre-yield (gate 10 F2, R19)", "[codex][classify]") {
  auto const aborted = finished("2026-11-29T10:00:00.000Z", "turn_aborted");
  auto const during  = std::vector{child(true, "2026-11-29T10:00:30.000Z")};
  CHECK(codex::classify(aborted, during) == codex::turn_kind::aborted);
}

// ---- Sends (R1, R10) -------------------------------------------------------------------------------------------

TEST_CASE("a send opens the first turn after it, and a later turn is unsolicited", "[codex][send]") {
  auto const thread = records(R"({"timestamp":"2026-11-29T10:00:00.000Z","type":"session_meta","payload":{"id":"x"}}
{"timestamp":"2026-11-29T10:00:01.000Z","type":"event_msg","payload":{"type":"task_started","turn_id":"a"}}
{"timestamp":"2026-11-29T10:00:01.000Z","type":"response_item","payload":{"type":"message","role":"user"}}
{"timestamp":"2026-11-29T10:00:09.000Z","type":"event_msg","payload":{"type":"task_complete","turn_id":"a"}}
{"timestamp":"2026-11-29T10:00:20.000Z","type":"event_msg","payload":{"type":"task_started","turn_id":"b"}}
)");
  auto const sent   = codex::observe_send(thread, at("2026-11-29T10:00:00.500Z"));
  CHECK(sent.outcome_ == codex::send_outcome::opened);
  CHECK(sent.turn_id_ == "a");
  CHECK(sent.started_ == at("2026-11-29T10:00:01.000Z"));
  CHECK(sent.unsolicited_ == std::vector<std::string>{"b"});
}

TEST_CASE("a send folded into a running turn is steered, not a confirmed send", "[codex][send]") {
  // Two messages typed into a running turn (the hand-A#2 shape of validation R1): neither opens a turn.
  auto const thread = records(R"({"timestamp":"2026-11-29T10:00:00.000Z","type":"session_meta","payload":{"id":"x"}}
{"timestamp":"2026-11-29T10:00:01.000Z","type":"event_msg","payload":{"type":"task_started","turn_id":"a"}}
{"timestamp":"2026-11-29T10:00:01.000Z","type":"response_item","payload":{"type":"message","role":"user"}}
{"timestamp":"2026-11-29T10:00:05.000Z","type":"response_item","payload":{"type":"message","role":"user"}}
{"timestamp":"2026-11-29T10:00:06.000Z","type":"response_item","payload":{"type":"message","role":"user"}}
)");
  auto const sent   = codex::observe_send(thread, at("2026-11-29T10:00:04.000Z"));
  CHECK(sent.outcome_ == codex::send_outcome::steered);
  CHECK_FALSE(sent.turn_id_.has_value());
}

TEST_CASE("a send with nothing after it yet is pending", "[codex][send]") {
  auto const thread = records(R"({"timestamp":"2026-11-29T10:00:00.000Z","type":"session_meta","payload":{"id":"x"}}
{"timestamp":"2026-11-29T10:00:01.000Z","type":"event_msg","payload":{"type":"task_started","turn_id":"a"}}
{"timestamp":"2026-11-29T10:00:09.000Z","type":"event_msg","payload":{"type":"task_complete","turn_id":"a"}}
)");
  CHECK(codex::observe_send(thread, at("2026-11-29T10:00:10.000Z")).outcome_ == codex::send_outcome::pending);
}

// ---- Questions (R3) --------------------------------------------------------------------------------------------

TEST_CASE("a request_user_input call and its questions item are a host question record", "[codex][question]") {
  // The structure of the one real record (validation report, R4 fixtures table), with no text.
  auto const thread = records(R"({"timestamp":"2026-11-25T10:00:00.000Z","type":"session_meta","payload":{"id":"x"}}
{"timestamp":"2026-11-25T10:00:01.000Z","type":"event_msg","payload":{"type":"task_started","turn_id":"a"}}
{"timestamp":"2026-11-25T10:00:02.000Z","type":"response_item","payload":{"type":"function_call","name":"request_user_input_async","call_id":"c1","arguments":"{}"}}
{"timestamp":"2026-11-25T10:00:02.000Z","type":"event_msg","payload":{"type":"item_completed","item":{"type":"AgentMessage","questions":[]}}}
)");
  auto const found  = codex::find_question(thread);
  REQUIRE(found.has_value());
  CHECK(found->line_ == 3U);
  CHECK(found->call_id_ == "c1");
  CHECK(found->has_questions_);
  CHECK_FALSE(codex::find_question(thread, at("2026-11-25T10:00:03.000Z")).has_value());
}

TEST_CASE("no fixture of T-071's runs has a question record", "[codex][question]") {
  for (auto const& entry : std::filesystem::recursive_directory_iterator(sessions)) {
    if (entry.path().extension() == ".jsonl") {
      auto const loaded = codex::load(entry.path());
      REQUIRE(loaded.has_value());
      CHECK_FALSE(codex::find_question(loaded->records_).has_value());
    }
  }
}
