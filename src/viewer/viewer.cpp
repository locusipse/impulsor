/**
 * @file
 * @brief Implements the run viewer: loading runs from impulsor's tables and the export, drawing them with FTXUI,
 * and the full-screen loop.
 * @see impulsor.viewer
 */
module;

#include <ftxui/component/app.hpp>
#include <ftxui/component/component.hpp>
#include <ftxui/component/event.hpp>
#include <ftxui/dom/elements.hpp>
#include <ftxui/screen/screen.hpp>
#include <glaze/json.hpp>

module impulsor.viewer;

import centurion.engine.store;
import impulsor.evidence;
import impulsor.store;
import std;

/// @cond internal
namespace impulsor::viewer {
namespace {

namespace engine = centurion::engine::store;
using node       = glz::generic;
using namespace ftxui;

auto member(node const& value, std::string_view name) -> node const* {
  if (!value.is_object()) {
    return nullptr;
  }
  auto const& members = value.get_object();
  auto const  found   = members.find(name);
  return found == members.end() ? nullptr : &found->second;
}

auto text_at(node const& value, std::initializer_list<std::string_view> path) -> std::optional<std::string> {
  auto const* at = &value;
  for (auto const name : path) {
    at = member(*at, name);
    if (at == nullptr) {
      return std::nullopt;
    }
  }
  return at->is_string() ? std::optional{at->get_string()} : std::nullopt;
}

auto number_at(node const& value, std::initializer_list<std::string_view> path) -> std::optional<std::int64_t> {
  auto const* at = &value;
  for (auto const name : path) {
    at = member(*at, name);
    if (at == nullptr) {
      return std::nullopt;
    }
  }
  return at->is_number() ? std::optional{static_cast<std::int64_t>(at->get_number())} : std::nullopt;
}

auto status_name(engine::run_status status) -> std::string {
  switch (status) {
  case engine::run_status::pending:
    return "pending";
  case engine::run_status::runnable:
    return "runnable";
  case engine::run_status::running:
    return "running";
  case engine::run_status::waiting_activity:
    return "waiting_activity";
  case engine::run_status::waiting_retry:
    return "waiting_retry";
  case engine::run_status::waiting_user:
    return "waiting_user";
  case engine::run_status::paused:
    return "paused";
  case engine::run_status::suspended:
    return "suspended";
  case engine::run_status::completed:
    return "completed";
  case engine::run_status::failed:
    return "failed";
  case engine::run_status::cancelled:
    return "cancelled";
  case engine::run_status::nondeterministic:
    return "nondeterministic";
  case engine::run_status::waiting_children:
    return "waiting_children";
  case engine::run_status::waiting_timer:
    return "waiting_timer";
  case engine::run_status::waiting_signal:
    return "waiting_signal";
  }
  return "unknown";
}

// Engine events that only restate a run's progress; the lanes leave them out.
auto quiet_kind(std::string_view kind) -> bool {
  return kind == "activity.scheduled" || kind == "workflow.status_changed" || kind == "workflow.runnable" ||
         kind == "workflow.running";
}

// One line for a step, from what the export carries.
auto summarize(node const& line, std::string_view kind) -> std::string {
  auto const* data   = member(line, "data");
  auto const  result = data != nullptr ? member(*data, "result") : nullptr;
  auto const  input  = data != nullptr ? member(*data, "input") : nullptr;
  auto        prefix = std::string{};
  // Only a impulsor step (it carries its input) reports an activity outcome; an engine event's payload may carry the
  // run's own result, such as {"outcome": "completed"}.
  if (result != nullptr && input != nullptr) {
    if (auto const outcome = text_at(*result, {"outcome"}); outcome && *outcome != "ok") {
      prefix = std::format("[{}] {} ", *outcome, text_at(*result, {"reason"}).value_or(""));
    }
  }
  if (kind == "chat_launched" && result != nullptr) {
    return prefix + std::format("launched in {}, thread {}", text_at(*result, {"pane_id"}).value_or("?"),
                                text_at(*result, {"thread_id"}).value_or("?"));
  }
  if (kind == "sent" && result != nullptr) {
    auto const margin = number_at(*result, {"margin_ms"});
    return prefix + std::format("sent; turn {}{}", text_at(*result, {"turn_id"}).value_or("?"),
                                margin ? std::format(", {} s left in the window", *margin / 1000) : std::string{});
  }
  if (kind == "turn_ended" && result != nullptr) {
    auto const* calls = member(*result, "tool_calls");
    return prefix + std::format("turn ended {}, {} tool calls", text_at(*result, {"kind"}).value_or("?"),
                                calls != nullptr && calls->is_array() ? calls->get_array().size() : 0U);
  }
  if (kind == "decision" && input != nullptr) {
    auto const* value = member(*input, "value");
    return std::format("decided {} = {}", text_at(*input, {"name"}).value_or("?"),
                       value != nullptr && value->is_boolean() && value->get_boolean() ? "true" : "false");
  }
  if (kind == "stop" && input != nullptr) {
    return std::format("STOP {}: {}", text_at(*input, {"outcome"}).value_or("?"), text_at(*input, {"reason"}).value_or(""));
  }
  if (kind == "precondition" && input != nullptr) {
    return prefix +
           std::format("requires {} {}", text_at(*input, {"scenario"}).value_or("?"), text_at(*input, {"outcome"}).value_or("?"));
  }
  if (kind == "note" && data != nullptr) {
    return std::format("note: {}", text_at(*data, {"text"}).value_or(""));
  }
  if (!prefix.empty()) {
    return prefix + std::string(kind);
  }
  return std::string(kind);
}

auto clock_of(std::string_view iso) -> std::string {
  // 2026-12-01T10:00:00.123Z -> 10:00:00
  return iso.size() >= 19U ? std::string(iso.substr(11, 8)) : std::string(iso);
}

auto seconds_text(std::int64_t milliseconds) -> std::string {
  auto const seconds = milliseconds / 1000;
  return seconds >= 60 ? std::format("{}m{:02}s", seconds / 60, seconds % 60) : std::format("{}s", seconds);
}

auto to_text(Element element, int width, int height) -> std::string {
  auto screen = Screen::Create(Dimension::Fixed(width), Dimension::Fixed(height));
  Render(screen, element);
  return screen.ToString();
}

auto overview_element(std::span<run_row const> rows, std::size_t selected) -> Element {
  auto lines = Elements{text(" impulsor runs   (Enter opens, q quits)") | bold, separator()};
  if (rows.empty()) {
    lines.push_back(text(" no runs yet") | dim);
  }
  for (auto const [index, row] : std::views::enumerate(rows)) {
    auto const& record  = row.record_;
    auto const  outcome = record.outcome_ ? std::string(store::to_string(*record.outcome_)) : row.status_;
    auto        line = text(std::format(" {:<20} {:<14} {:<17} {}", record.scenario_, record.campaign_, outcome, record.run_id_));
    if (record.outcome_ && *record.outcome_ != store::outcome::completed) {
      line = line | color(Color::Red);
    }
    lines.push_back(static_cast<std::size_t>(index) == selected ? line | inverted : line);
  }
  return vbox(std::move(lines)) | border;
}

auto run_element(run_detail const& detail, std::size_t shown, std::int64_t now_ms) -> Element {
  auto const steps  = std::span(detail.steps_).first(std::min(shown, detail.steps_.size()));
  auto const replay = shown < detail.steps_.size();
  auto       header = std::format(" {}  campaign {}  {}  {}", detail.scenario_, detail.campaign_,
                                  detail.outcome_.value_or(detail.status_), detail.run_id_);
  auto       lines  = Elements{text(header) | bold};
  lines.push_back(
      text(replay ? std::format(" replay: step {} of {}   (Left/Right step, End live, Esc back)", shown, detail.steps_.size())
                  : std::string{" live   (Left/Right replay, Esc back, q quits)"}) |
      dim);
  if (detail.pending_ && !replay) {
    auto const& pending = *detail.pending_;
    auto        window  = std::string{};
    if (pending.not_before_ms_ && now_ms < *pending.not_before_ms_) {
      window = std::format(", window opens in {}", seconds_text(*pending.not_before_ms_ - now_ms));
    } else if (pending.deadline_ms_) {
      window = *pending.deadline_ms_ >= now_ms
                   ? std::format(", window closes in {}", seconds_text(*pending.deadline_ms_ - now_ms))
                   : std::string{", window closed"};
    }
    lines.push_back(text(std::format(" waiting on {} ({}{}){}", pending.step_, pending.activity_,
                                     pending.chat_ ? std::format(", chat {}", *pending.chat_) : std::string{}, window)) |
                    color(Color::Yellow));
  }
  lines.push_back(separator());

  // One lane for the run itself, then one per chat.
  auto lanes = std::vector<std::string>{"run"};
  std::ranges::copy(detail.chats_, std::back_inserter(lanes));
  auto heads = Elements{};
  for (auto const& lane : lanes) {
    heads.push_back(text(std::format(" {}", lane)) | bold | flex);
  }
  lines.push_back(hbox(std::move(heads)));
  for (auto const& step : steps) {
    auto cells = Elements{};
    for (auto const& lane : lanes) {
      auto const mine = step.chat_ ? *step.chat_ == lane : lane == "run";
      if (!mine) {
        cells.push_back(text("") | flex);
        continue;
      }
      auto cell =
          paragraph(std::format(" {} {}{}", step.time_, step.step_ ? *step.step_ + " " : std::string{}, step.summary_)) | flex;
      if (step.kind_ == "stop" || step.summary_.starts_with("[")) {
        cell = cell | color(Color::Red);
      } else if (step.kind_ == "note") {
        cell = cell | color(Color::Cyan);
      } else if (step.excluded_) {
        cell = cell | dim;
      }
      cells.push_back(cell);
    }
    lines.push_back(hbox(std::move(cells)));
  }
  return vbox(std::move(lines)) | border;
}

} // namespace

auto load_runs(store::tables const& tables, engine::workflow_repository const& workflows, std::size_t limit)
    -> std::expected<std::vector<run_row>, std::string> {
  auto records = tables.runs(limit);
  if (!records) {
    return std::unexpected(std::string(records.error().message()));
  }
  auto rows = std::vector<run_row>{};
  for (auto& record : *records) {
    auto const run    = workflows.run(record.run_id_);
    auto       status = run && *run ? status_name((**run).status_) : std::string{"unknown"};
    rows.push_back(run_row{.record_ = std::move(record), .status_ = std::move(status)});
  }
  return rows;
}

auto load_run(engine::workflow_repository const& workflows, engine::activity_repository const& activities,
              store::tables const& tables, std::string_view run_id) -> std::expected<run_detail, std::string> {
  auto const lines = evidence::export_run(workflows, activities, tables, run_id);
  if (!lines) {
    return std::unexpected(lines.error());
  }
  auto detail    = run_detail{};
  detail.run_id_ = std::string(run_id);
  if (auto const run = workflows.run(run_id); run && *run) {
    detail.status_ = status_name((**run).status_);
  }
  auto pane_chat = std::map<std::string, std::string, std::less<>>{};
  for (auto const& raw : *lines) {
    auto line = node{};
    if (glz::read_json(line, raw)) {
      continue;
    }
    auto const kind = text_at(line, {"kind"}).value_or("");
    if (kind == "header") {
      detail.scenario_ = text_at(line, {"scenario"}).value_or("");
      detail.campaign_ = text_at(line, {"campaign"}).value_or("");
      detail.outcome_  = text_at(line, {"outcome"});
      continue;
    }
    auto const chat = text_at(line, {"chat"});
    if (kind == "chat_launched" && chat && std::ranges::find(detail.chats_, *chat) == detail.chats_.end()) {
      detail.chats_.push_back(*chat);
      if (auto const pane = text_at(line, {"data", "result", "pane_id"})) {
        pane_chat.insert_or_assign(*pane, *chat);
      }
    }
    if (quiet_kind(kind)) {
      continue;
    }
    auto const* excluded = member(line, "excluded");
    detail.steps_.push_back(
        step_row{.seq_     = number_at(line, {"seq"}).transform([](std::int64_t seq) { return static_cast<std::uint64_t>(seq); }),
                 .time_    = clock_of(text_at(line, {"t"}).value_or("")),
                 .chat_    = chat,
                 .author_  = text_at(line, {"author"}).value_or(""),
                 .kind_    = kind,
                 .step_    = text_at(line, {"step"}),
                 .summary_ = summarize(line, kind),
                 .excluded_ = excluded != nullptr && excluded->is_boolean() && excluded->get_boolean()});
  }

  // The step it waits on: an activity scheduled and not yet finished.
  if (auto const events = workflows.events(run_id); events) {
    auto open = std::optional<std::string>{};
    for (auto const& event : *events) {
      if (!event.activity_id_) {
        continue;
      }
      if (event.event_type_ == "activity.scheduled") {
        open = *event.activity_id_;
      } else if (open == event.activity_id_ &&
                 (event.event_type_ == "activity.completed" || event.event_type_ == "activity.failed" ||
                  event.event_type_ == "activity.cancelled")) {
        open.reset();
      }
    }
    if (open) {
      if (auto const found = activities.find(*open); found && *found) {
        auto input = node{};
        static_cast<void>(glz::read_json(input, (**found).input_json_));
        auto pending           = pending_step{.step_ = (**found).command_key_, .activity_ = (**found).activity_type_};
        pending.not_before_ms_ = number_at(input, {"not_before_ms"});
        pending.deadline_ms_   = number_at(input, {"deadline_ms"});
        if (auto const label = text_at(input, {"label"})) {
          pending.chat_ = label;
        } else if (auto const pane = text_at(input, {"pane_id"})) {
          if (auto const named = pane_chat.find(*pane); named != pane_chat.end()) {
            pending.chat_ = named->second;
          }
        }
        detail.pending_ = std::move(pending);
      }
    }
  }
  return detail;
}

auto render_overview(std::span<run_row const> rows, std::size_t selected, int width, int height) -> std::string {
  return to_text(overview_element(rows, selected), width, height);
}

auto render_run(run_detail const& detail, std::size_t shown, std::int64_t now_ms, int width, int height) -> std::string {
  return to_text(run_element(detail, shown, now_ms), width, height);
}

auto interactive(sources const& from, std::optional<std::string> run) -> int {
  auto app       = App::Fullscreen();
  auto rows      = std::vector<run_row>{};
  auto selected  = std::size_t{};
  auto opened    = std::move(run);
  auto detail    = std::optional<run_detail>{};
  auto shown     = std::optional<std::size_t>{}; // nothing: live
  auto problem   = std::string{};
  auto loaded_at = std::chrono::steady_clock::time_point{};

  auto const refresh = [&] {
    loaded_at = std::chrono::steady_clock::now();
    problem.clear();
    if (opened) {
      auto read = from.run_(*opened);
      if (read) {
        detail = std::move(*read);
      } else {
        problem = read.error();
      }
    } else if (auto read = from.runs_(); read) {
      rows     = std::move(*read);
      selected = rows.empty() ? 0U : std::min(selected, rows.size() - 1);
    } else {
      problem = read.error();
    }
  };
  refresh();

  auto view = Renderer([&] {
    if (std::chrono::steady_clock::now() - loaded_at >= std::chrono::seconds{1}) {
      refresh();
    }
    auto const now_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    auto body =
        opened && detail ? run_element(*detail, shown.value_or(detail->steps_.size()), now_ms) : overview_element(rows, selected);
    return problem.empty() ? body : vbox({body, text(" " + problem) | color(Color::Red)});
  });
  auto keys = CatchEvent(view, [&](Event const& event) {
    if (event == Event::Character('q')) {
      app.ExitLoopClosure()();
      return true;
    }
    if (!opened) {
      if (event == Event::ArrowDown && selected + 1 < rows.size()) {
        ++selected;
      } else if (event == Event::ArrowUp && selected > 0) {
        --selected;
      } else if (event == Event::Return && selected < rows.size()) {
        opened = rows[selected].record_.run_id_;
        shown.reset();
        refresh();
      }
      return true;
    }
    auto const total = detail ? detail->steps_.size() : 0U;
    if (event == Event::Escape) {
      opened.reset();
      detail.reset();
      refresh();
    } else if (event == Event::ArrowLeft) {
      shown = shown.value_or(total) > 0 ? shown.value_or(total) - 1 : 0;
    } else if (event == Event::ArrowRight && shown) {
      shown = *shown + 1 >= total ? std::nullopt : std::optional{*shown + 1};
    } else if (event == Event::End) {
      shown.reset();
    }
    return true;
  });

  // Redraw every second, so countdowns move and other processes' writes show.
  auto running = std::atomic_bool{true};
  auto ticker  = std::jthread([&](std::stop_token stop) {
    while (!stop.stop_requested() && running) {
      std::this_thread::sleep_for(std::chrono::seconds{1});
      app.PostEvent(Event::Custom);
    }
  });
  app.Loop(keys);
  running = false;
  ticker.request_stop();
  return 0;
}

} // namespace impulsor::viewer
/// @endcond
