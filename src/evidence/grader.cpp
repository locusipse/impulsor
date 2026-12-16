/**
 * @file
 * @brief Implements the reference grader: it reads an export's lines and nothing else, and checks each step's
 * verdict against what the lines themselves record.
 * @see impulsor.evidence
 */
module;

#include <glaze/json.hpp>

module impulsor.evidence;

import std;

/// @cond internal
namespace impulsor::evidence {
namespace {

using node = glz::generic;

auto member(node const& value, std::string_view name) -> node const* {
  if (!value.is_object()) {
    return nullptr;
  }
  auto const& members = value.get_object();
  auto const  found   = members.find(name);
  return found == members.end() ? nullptr : &found->second;
}

auto at(node const& value, std::initializer_list<std::string_view> path) -> node const* {
  auto const* here = &value;
  for (auto const name : path) {
    here = member(*here, name);
    if (here == nullptr) {
      return nullptr;
    }
  }
  return here;
}

auto text(node const& value, std::initializer_list<std::string_view> path) -> std::optional<std::string> {
  auto const* found = at(value, path);
  return found != nullptr && found->is_string() ? std::optional{found->get_string()} : std::nullopt;
}

auto number(node const& value, std::initializer_list<std::string_view> path) -> std::optional<std::int64_t> {
  auto const* found = at(value, path);
  return found != nullptr && found->is_number() ? std::optional{static_cast<std::int64_t>(found->get_number())} : std::nullopt;
}

auto boolean(node const& value, std::initializer_list<std::string_view> path) -> std::optional<bool> {
  auto const* found = at(value, path);
  return found != nullptr && found->is_boolean() ? std::optional{found->get_boolean()} : std::nullopt;
}

// `A3-repeat2` -> `A3`, 2; `A3` -> `A3`, 0.
auto repeat_of(std::string_view step) -> std::pair<std::string, int> {
  auto const mark = step.rfind("-repeat");
  if (mark == std::string_view::npos) {
    return {std::string(step), 0};
  }
  auto       count  = 0;
  auto const digits = step.substr(mark + 7);
  if (digits.empty() || std::from_chars(digits.data(), digits.data() + digits.size(), count).ec != std::errc{}) {
    return {std::string(step), 0};
  }
  return {std::string(step.substr(0, mark)), count};
}

auto previous_step(std::string_view step) -> std::string {
  auto const [base, count] = repeat_of(step);
  return count <= 1 ? base : std::format("{}-repeat{}", base, count - 1);
}

constexpr auto turn_kinds = std::array<std::string_view, 5>{"pre-yield", "still-running", "run-idle", "aborted", "dispatched"};

} // namespace

auto normalize(std::string_view text) -> std::string {
  auto result = std::string{};
  result.reserve(text.size());
  for (auto index = std::size_t{}; index < text.size(); ++index) {
    auto const byte = static_cast<unsigned char>(text[index]);
    auto const next = [&](std::size_t offset) {
      return index + offset < text.size() ? static_cast<unsigned char>(text[index + offset]) : 0U;
    };
    if (byte == 0xE2U && next(1) == 0x80U && next(2) >= 0x90U && next(2) <= 0x95U) { // U+2010 to U+2015
      result += '-';
      index += 2;
    } else if (byte == 0xE2U && next(1) == 0x88U && next(2) == 0x92U) { // U+2212
      result += '-';
      index += 2;
    } else if (byte == 0xC2U && next(1) == 0xA0U) { // U+00A0
      result += ' ';
      index += 1;
    } else if (byte == 0xE2U && next(1) == 0x80U && next(2) == 0xAFU) { // U+202F
      result += ' ';
      index += 2;
    } else if (byte == 0xEFU && next(1) == 0xBCU && next(2) == 0x9FU) { // U+FF1F
      result += '?';
      index += 2;
    } else if (byte == '*' || byte == '_' || byte == '`' || byte == '[' || byte == ']') {
      continue;
    } else {
      result += text[index];
    }
  }
  return result;
}

auto contains_path(std::string_view text, std::string_view path) -> bool {
  if (path.empty()) {
    return false;
  }
  auto const path_char = [](char c) {
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '/' || c == '.' || c == '_' || c == '-';
  };
  for (auto found = text.find(path); found != std::string_view::npos; found = text.find(path, found + 1)) {
    auto const after = found + path.size();
    if (after >= text.size() || !path_char(text[after])) {
      return true;
    }
    // A sentence's full stop, not the path going on.
    if (text[after] == '.' && (after + 1 >= text.size() || std::isspace(static_cast<unsigned char>(text[after + 1])) != 0)) {
      return true;
    }
  }
  return false;
}

auto signoff_matches(std::string_view text) -> std::vector<std::string> {
  static auto const rule    = std::regex(R"(\bsign(?:ing)?[\s-]*off\b)", std::regex::ECMAScript | std::regex::icase);
  auto              result  = std::vector<std::string>{};
  auto const        subject = std::string(text);
  for (auto found = std::sregex_iterator(subject.begin(), subject.end(), rule); found != std::sregex_iterator{}; ++found) {
    result.push_back(found->str());
  }
  return result;
}

auto grade_report::agrees() const -> bool {
  return !recorded_outcome_.empty() && recorded_outcome_ == evidence_outcome_ && std::ranges::all_of(checks_, &check::passed_);
}

auto grade(std::span<std::string const> raw) -> std::expected<grade_report, std::string> {
  auto lines = std::vector<node>{};
  for (auto const& line : raw) {
    if (line.empty()) {
      continue;
    }
    auto parsed = node{};
    if (glz::read_json(parsed, line) || !parsed.is_object()) {
      return std::unexpected(std::format("line {} isn't a JSON object", lines.size() + 1));
    }
    lines.push_back(std::move(parsed));
  }
  if (lines.empty() || text(lines.front(), {"kind"}) != "header") {
    return std::unexpected(std::string{"the export doesn't start with its header"});
  }
  auto report              = grade_report{};
  report.run_id_           = text(lines.front(), {"run"}).value_or("");
  report.recorded_outcome_ = text(lines.front(), {"outcome"}).value_or("");
  auto const add           = [&report](std::string step, std::string what, bool passed, std::string detail) {
    report.checks_.push_back(
        check{.step_ = std::move(step), .what_ = std::move(what), .passed_ = passed, .detail_ = std::move(detail)});
  };

  // What each step's send and turn recorded, by step ID.
  auto sends     = std::map<std::string, node const*, std::less<>>{};
  auto turns     = std::map<std::string, node const*, std::less<>>{};
  auto stop      = std::optional<std::string>{};
  auto completed = false;
  for (auto const& line : lines | std::views::drop(1)) {
    auto const  kind   = text(line, {"kind"}).value_or("");
    auto const  step   = text(line, {"step"}).value_or("");
    auto const* result = at(line, {"data", "result"});

    if (kind == "sent" && result != nullptr) {
      sends.insert_or_assign(step, result);
      auto const outcome = text(*result, {"outcome"}).value_or("");
      if (outcome != "ok") {
        add(step, "send", true, std::format("not sent as ok: {}; the run stops", outcome));
        continue;
      }
      auto const sent       = number(*result, {"sent_at_ms"});
      auto const not_before = number(*result, {"window", "not_before_ms"});
      auto const deadline   = number(*result, {"window", "deadline_ms"});
      add(step, "in window", sent && not_before && deadline && *not_before <= *sent && *sent <= *deadline,
          std::format("{} <= {} <= {}", not_before.value_or(-1), sent.value_or(-1), deadline.value_or(-1)));
      auto const started = number(*result, {"host_started_at_ms"});
      add(step, "confirmed by its turn", text(*result, {"turn_id"}).has_value() && started && sent && *started >= *sent,
          std::format("turn {}, host started {} at or after the send {}", text(*result, {"turn_id"}).value_or("none"),
                      started.value_or(-1), sent.value_or(-1)));
      // A repeat only after the turn it repeats was still running.
      if (auto const [base, count] = repeat_of(step); count > 0) {
        auto const previous = turns.find(previous_step(step) + ".turn");
        auto const kind_before =
            previous == turns.end() ? std::string{"missing"} : text(*previous->second, {"kind"}).value_or("?");
        add(step, "repeat after still-running", kind_before == "still-running",
            std::format("{}.turn was {}", previous_step(step), kind_before));
      }
    } else if (kind == "turn_ended" && result != nullptr) {
      turns.insert_or_assign(step, result);
      auto const send_step = step.ends_with(".turn") ? step.substr(0, step.size() - 5) : step;
      auto const send      = sends.find(send_step);
      auto const want      = send == sends.end() ? std::nullopt : text(*send->second, {"turn_id"});
      auto const got       = text(*result, {"turn_id"});
      add(step, "the turn its send opened", want.has_value() && want == got,
          std::format("send {} opened {}, waited for {}", send_step, want.value_or("none"), got.value_or("none")));
      auto const turn_kind = text(*result, {"kind"}).value_or("");
      if (text(*result, {"outcome"}) == "ok") {
        add(step, "ended with a known kind",
            std::ranges::find(turn_kinds, turn_kind) != turn_kinds.end() && text(*result, {"end_type"}),
            std::format("{} ({})", turn_kind, text(*result, {"end_type"}).value_or("no end")));
      }
    } else if (kind == "decision") {
      auto const* input = at(line, {"data", "input"});
      if (input == nullptr) {
        continue;
      }
      auto const name  = text(*input, {"name"}).value_or("");
      auto const value = boolean(*input, {"value"});
      auto const turn  = turns.find(name.substr(0, name.find('.')) + ".turn");
      auto const reply = turn == turns.end() ? std::nullopt : text(*turn->second, {"reply"});
      if (auto const* recorded = at(*input, {"detail", "signoff_matches"}); recorded != nullptr && recorded->is_array()) {
        // The t071 campaign's B4: the request form in the normalized reply.
        auto const matches = signoff_matches(normalize(reply.value_or("")));
        auto       listed  = std::vector<std::string>{};
        for (auto const& item : recorded->get_array()) {
          listed.push_back(item.is_string() ? item.get_string() : std::string{});
        }
        add(step, "sign-off rule recomputed from the reply", reply.has_value() && matches == listed && value == !matches.empty(),
            std::format("{} match(es) recomputed, {} recorded, decided {}", matches.size(), listed.size(),
                        value.value_or(false)));
      } else if (auto const home = text(*input, {"detail", "home"})) {
        // The probe: the reply names the fixture home as a whole path.
        auto const recomputed = contains_path(reply.value_or(""), *home);
        add(step, "home-path rule recomputed from the reply", reply.has_value() && value == recomputed,
            std::format("recomputed {}, decided {}", recomputed, value.value_or(false)));
      } else {
        ++report.unchecked_;
      }
    } else if (kind == "stop") {
      stop = text(line, {"data", "input", "outcome"});
    } else if (kind == "workflow.completed") {
      completed = text(line, {"data", "result", "outcome"}) == "completed";
    }
  }
  report.evidence_outcome_ = stop ? *stop : completed ? std::string{"completed"} : std::string{"crash"};
  add("run", "outcome", report.evidence_outcome_ == report.recorded_outcome_,
      std::format("the history shows {}, the header records {}", report.evidence_outcome_, report.recorded_outcome_));
  return report;
}

} // namespace impulsor::evidence
/// @endcond
