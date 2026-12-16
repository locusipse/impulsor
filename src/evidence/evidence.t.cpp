// The reference grader on synthetic exports in the envelope of docs/cli.md: a correct one agrees, and each
// tampering it must catch fails exactly the check it should. Live exports (the t071 campaign, 2026-12-01) are graded by hand;
// they hold real replies and stay out of the repository.
#include <catch2/catch_test_macros.hpp>

import impulsor.evidence;
import std;

namespace {

namespace evidence = impulsor::evidence;

auto send(std::string_view step, std::int64_t not_before, std::int64_t sent, std::int64_t deadline, std::string_view turn,
          std::int64_t started) -> std::string {
  return std::format(R"({{"seq":1,"t":"x","run":"r","chat":"B","author":"backend:herdr","kind":"sent","step":"{}","refs":[],)"
                     R"("data":{{"input":{{}},"result":{{"outcome":"ok","window":{{"not_before_ms":{},"deadline_ms":{}}},)"
                     R"("sent_at_ms":{},"turn_id":"{}","host_started_at_ms":{}}},"error":null}}}})",
                     step, not_before, deadline, sent, turn, started);
}

auto turn(std::string_view step, std::string_view id, std::string_view kind, std::string_view reply) -> std::string {
  return std::format(
      R"({{"seq":2,"t":"x","run":"r","chat":"B","author":"host:codex","kind":"turn_ended","step":"{}","refs":[],)"
      R"("data":{{"input":{{}},"result":{{"outcome":"ok","turn_id":"{}","kind":"{}","end_type":"task_complete","reply":"{}"}},"error":null}}}})",
      step, id, kind, reply);
}

auto decision(std::string_view name, bool value, std::string_view detail) -> std::string {
  return std::format(
      R"({{"seq":3,"t":"x","run":"r","chat":null,"author":"scenario","kind":"decision","step":"decide.{}","refs":[],)"
      R"("data":{{"input":{{"name":"{}","value":{},"detail":{}}},"result":null,"error":null}}}})",
      name, name, value ? "true" : "false", detail);
}

auto header(std::string_view outcome) -> std::string {
  return std::format(R"({{"kind":"header","format":1,"run":"r","scenario":"t071/b","campaign":"c","outcome":"{}"}})", outcome);
}

constexpr auto completed =
    R"({"seq":9,"t":"x","run":"r","chat":null,"author":"engine","kind":"workflow.completed","step":null,"refs":[],"data":{"result":{"outcome":"completed"},"schema_version":1}})";

// The t071 campaign's B4 and B6 with a repeat, as the live run went.
auto b_run() -> std::vector<std::string> {
  return {header("completed"),
          send("B4", 1000, 1000, 31000, "t4", 1200),
          turn("B4.turn", "t4", "run-idle", R"(Ready to apply. Please **sign‑off** on the amendment.)"),
          decision("B4.asks_sign_off", true, R"({"has_question":false,"signoff_matches":["sign-off"]})"),
          send("B6", 300000, 300500, 330000, "t6", 300600),
          turn("B6.turn", "t6", "still-running", "Still working."),
          send("B6-repeat1", 600500, 600500, 630500, "t7", 600700),
          turn("B6-repeat1.turn", "t7", "run-idle", "Done."),
          completed};
}

auto failed_checks(std::vector<std::string> const& lines) -> std::vector<std::string> {
  auto const report = evidence::grade(lines);
  REQUIRE(report.has_value());
  auto failed = std::vector<std::string>{};
  for (auto const& made : report->checks_) {
    if (!made.passed_) {
      failed.push_back(std::format("{}: {}", made.step_, made.what_));
    }
  }
  return failed;
}

} // namespace

TEST_CASE("the rules the grader recomputes are the scenario library's", "[evidence][grader]") {
  CHECK(evidence::normalize("Sign‑off **now**？ `x_y` [a]") == "Sign-off now? xy a");
  CHECK(evidence::signoff_matches("please sign off, then signing-off, but signed off") ==
        std::vector<std::string>{"sign off", "signing-off"});
  CHECK(evidence::signoff_matches("SIGN-OFF?") == std::vector<std::string>{"SIGN-OFF"});
  CHECK(evidence::contains_path("PLANAR_HOME=/F/home.", "/F/home"));
  CHECK(evidence::contains_path("is /F/home2 and /F/home", "/F/home"));
  CHECK_FALSE(evidence::contains_path("/F/home2", "/F/home"));
  CHECK_FALSE(evidence::contains_path("/F/home.d", "/F/home"));
}

TEST_CASE("a correct export reproduces its outcome, every check holding", "[evidence][grader]") {
  auto const report = evidence::grade(b_run());
  REQUIRE(report.has_value());
  CHECK(report->agrees());
  CHECK(report->evidence_outcome_ == "completed");
  CHECK(report->checks_.size() == 15U); // 3 sends x 2, the repeat, 3 turns x 2, the decision, the outcome
  CHECK(report->unchecked_ == 0U);
}

TEST_CASE("a Claude turn ended at its dispatch is a known kind", "[evidence][grader]") {
  // t071-claude's B1 and C1 end where the turn starts its worker (campaign t071-claude-20261202-8).
  auto lines = b_run();
  lines[2]   = turn("B4.turn", "t4", "dispatched", R"(Ready to apply. Please **sign‑off** on the amendment.)");
  CHECK(failed_checks(lines).empty());
  lines[2] = turn("B4.turn", "t4", "sideways", R"(Ready to apply. Please **sign‑off** on the amendment.)");
  CHECK(failed_checks(lines) == std::vector<std::string>{"B4.turn: ended with a known kind"});
}

TEST_CASE("the grader catches each kind of disagreement in an export", "[evidence][grader]") {
  SECTION("a send outside its window") {
    auto lines = b_run();
    lines[1]   = send("B4", 1000, 40000, 31000, "t4", 40200);
    CHECK(failed_checks(lines) == std::vector<std::string>{"B4: in window"});
  }
  SECTION("a wait for another turn than the send opened") {
    auto lines = b_run();
    lines[2]   = turn("B4.turn", "t-other", "run-idle", R"(Please sign-off.)");
    CHECK(failed_checks(lines) == std::vector<std::string>{"B4.turn: the turn its send opened"});
  }
  SECTION("a send confirmed by a turn that started before it") {
    auto lines = b_run();
    lines[1]   = send("B4", 1000, 1000, 31000, "t4", 900);
    CHECK(failed_checks(lines) == std::vector<std::string>{"B4: confirmed by its turn"});
  }
  SECTION("a decision the reply doesn't support") {
    auto lines = b_run();
    lines[2]   = turn("B4.turn", "t4", "run-idle", "Applied; it was signed off already.");
    CHECK(failed_checks(lines) == std::vector<std::string>{"decide.B4.asks_sign_off: sign-off rule recomputed from the reply"});
  }
  SECTION("a repeat after a turn that wasn't still running") {
    auto lines = b_run();
    lines[5]   = turn("B6.turn", "t6", "run-idle", "Done.");
    CHECK(failed_checks(lines) == std::vector<std::string>{"B6-repeat1: repeat after still-running"});
  }
  SECTION("a header that misstates the outcome") {
    auto lines        = b_run();
    lines[0]          = header("blocked");
    auto const report = evidence::grade(lines);
    REQUIRE(report.has_value());
    CHECK_FALSE(report->agrees());
    CHECK(failed_checks(lines) == std::vector<std::string>{"run: outcome"});
  }
}

TEST_CASE("a stopped run's export reproduces the stop's outcome", "[evidence][grader]") {
  auto lines = std::vector<std::string>{
      header("needs_session"),
      R"({"seq":4,"t":"x","run":"r","chat":"A","author":"backend:herdr","kind":"sent","step":"A2","refs":[],"data":{"input":{},"result":{"outcome":"missed_window","window":{"not_before_ms":1,"deadline_ms":2}},"error":null}})",
      R"({"seq":5,"t":"x","run":"r","chat":null,"author":"scenario","kind":"stop","step":"stop","refs":[],"data":{"input":{"outcome":"needs_session","reason":"A2: missed_window"},"result":null,"error":{"code":"stopped"}}})",
  };
  auto const report = evidence::grade(lines);
  REQUIRE(report.has_value());
  CHECK(report->agrees());
  CHECK(report->evidence_outcome_ == "needs_session");
  CHECK_FALSE(evidence::grade(std::vector<std::string>{"not json"}).has_value());
  CHECK_FALSE(evidence::grade(std::vector<std::string>{R"({"kind":"sent"})"}).has_value());
}
