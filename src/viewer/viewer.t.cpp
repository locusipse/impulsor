// The run viewer's drawing (architecture 3.10) at a fixed size: the overview, one run's lanes, the countdown of the step it
// waits on, and replay. Loading from a real run is covered through `impulsor view --once` in the command's tests.
#include <catch2/catch_test_macros.hpp>

import centurion.engine.store;
import impulsor.store;
import impulsor.viewer;
import std;

namespace {

namespace viewer = impulsor::viewer;
namespace store  = impulsor::store;

// The screen without styles: FTXUI's text carries escape sequences around styled cells.
auto plain(std::string text) -> std::string {
  auto result = std::string{};
  for (auto at = std::size_t{}; at < text.size(); ++at) {
    if (text[at] == '\x1b') {
      while (at < text.size() && !std::isalpha(static_cast<unsigned char>(text[at]))) {
        ++at;
      }
      continue;
    }
    result += text[at];
  }
  return result;
}

auto row(std::string run, std::string scenario, std::optional<store::outcome> outcome, std::string status) -> viewer::run_row {
  return viewer::run_row{.record_ = store::run_record{.run_id_     = std::move(run),
                                                      .campaign_   = "c7-test",
                                                      .scenario_   = std::move(scenario),
                                                      .started_at_ = centurion::engine::store::timestamp{},
                                                      .outcome_    = outcome},
                         .status_ = std::move(status)};
}

auto step(std::optional<std::string> chat, std::string step_id, std::string kind, std::string summary) -> viewer::step_row {
  return viewer::step_row{.seq_     = 1,
                          .time_    = "10:00:00",
                          .chat_    = std::move(chat),
                          .author_  = "backend:herdr",
                          .kind_    = std::move(kind),
                          .step_    = std::move(step_id),
                          .summary_ = std::move(summary)};
}

auto a_run() -> viewer::run_detail {
  auto detail      = viewer::run_detail{};
  detail.run_id_   = "01a23000-0000-7000-8000-000000000001";
  detail.scenario_ = "t071/cd";
  detail.campaign_ = "rerun-3";
  detail.status_   = "waiting_activity";
  detail.chats_    = {"C", "D"};
  detail.steps_    = {step(std::nullopt, "pre.t071/probe", "precondition", "requires t071/probe completed"),
                      step("C", "C1", "sent", "sent; turn tc1"),
                      step("C", "C1.turn", "turn_ended", "turn ended pre-yield, 4 tool calls"),
                      step("D", "D1", "sent", "sent; turn td1")};
  detail.pending_  = viewer::pending_step{.step_          = "D1.turn",
                                          .activity_      = "impulsor.await_turn@1",
                                          .chat_          = "D",
                                          .not_before_ms_ = std::nullopt,
                                          .deadline_ms_   = 1'000'042'000};
  return detail;
}

auto line_with(std::string const& screen, std::string_view needle) -> std::string {
  for (auto const part : std::views::split(screen, '\n')) {
    auto const line = std::string(part.begin(), part.end());
    if (line.contains(needle)) {
      return line;
    }
  }
  FAIL("no line with " << needle);
  return {};
}

} // namespace

TEST_CASE("the overview lists runs with their scenario, campaign and outcome, newest first", "[viewer]") {
  CHECK(plain(viewer::render_overview({}, 0, 80, 6)).contains("no runs yet"));
  auto const rows   = std::vector{row("run-2", "t071/a", store::outcome::blocked, "failed"),
                                  row("run-1", "t071/probe", store::outcome::completed, "completed"),
                                  row("run-3", "t071/b", std::nullopt, "waiting_activity")};
  auto const screen = plain(viewer::render_overview(rows, 1, 100, 10));
  CHECK(screen.contains("impulsor runs"));
  CHECK(line_with(screen, "run-2").contains("blocked"));
  CHECK(line_with(screen, "run-1").contains("t071/probe"));
  CHECK(line_with(screen, "run-3").contains("waiting_activity")); // still running: the engine's status
}

TEST_CASE("a run is drawn as a lane per chat, with the window of the step it waits on", "[viewer]") {
  auto const detail = a_run();
  auto const screen = plain(viewer::render_run(detail, detail.steps_.size(), 1'000'030'000, 120, 16));
  CHECK(screen.contains("t071/cd"));
  CHECK(screen.contains("live"));
  CHECK(screen.contains("waiting on D1.turn (impulsor.await_turn@1, chat D), window closes in 12s"));
  auto const heads = line_with(screen, " run ");
  CHECK(heads.find(" run ") < heads.find(" C "));
  CHECK(heads.find(" C ") < heads.find(" D "));
  // Each step sits in its chat's lane: C's in the middle third, D's in the last.
  auto const lane_c = line_with(screen, "C1 sent");
  auto const lane_d = line_with(screen, "D1 sent");
  CHECK(lane_c.find("C1 sent") < lane_d.find("D1 sent"));
  CHECK(line_with(screen, "pre.t071/probe").find("pre.t071/probe") < lane_c.find("C1 sent"));
}

TEST_CASE("replay shows the run as it was after each step, and the window only live", "[viewer]") {
  auto const detail = a_run();
  auto const screen = plain(viewer::render_run(detail, 2, 1'000'030'000, 120, 16));
  CHECK(screen.contains("replay: step 2 of 4"));
  CHECK(screen.contains("C1 sent"));
  CHECK_FALSE(screen.contains("C1.turn"));
  CHECK_FALSE(screen.contains("waiting on"));

  auto opening                     = a_run();
  opening.pending_->not_before_ms_ = 1'000'090'000;
  opening.pending_->deadline_ms_   = 1'000'120'000;
  CHECK(plain(viewer::render_run(opening, 4, 1'000'030'000, 120, 16)).contains("window opens in 1m00s"));
  opening.pending_->not_before_ms_.reset();
  CHECK(plain(viewer::render_run(opening, 4, 1'000'200'000, 120, 16)).contains("window closed"));
}
