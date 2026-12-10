/**
 * @file
 * @brief Implements the Codex rollout reader. Glaze parses each line once, into the plain fields of `record`.
 * @see impulsor.host.codex
 */
module;

#include <glaze/json.hpp>

module impulsor.host.codex;

import :zstd;
import std;

namespace impulsor::host::codex {
namespace {

using node = glz::generic;

auto member(node const& value, std::string_view key) -> node const* {
  if (!value.is_object()) {
    return nullptr;
  }
  auto const& object = value.get_object();
  auto const  found  = object.find(key);
  return found == object.end() ? nullptr : &found->second;
}

auto text_of(node const* value) -> std::optional<std::string> {
  if (value != nullptr && value->is_string()) {
    return value->get_string();
  }
  return std::nullopt;
}

auto text_or_empty(node const* value) -> std::string {
  return text_of(value).value_or(std::string{});
}

auto integer_of(node const* value) -> std::optional<std::int64_t> {
  if (value == nullptr || !value->is_number()) {
    return std::nullopt;
  }
  auto const number = value->get_number();
  if (number != std::floor(number) || std::abs(number) > 9.0e15) {
    return std::nullopt;
  }
  return static_cast<std::int64_t>(number);
}

auto to_json(node const& value) -> std::string {
  return glz::write_json(value).value_or(std::string{});
}

auto parse_digits(std::string_view text, std::size_t at, std::size_t count) -> std::optional<int> {
  if (at + count > text.size()) {
    return std::nullopt;
  }
  auto value = 0;
  for (auto index = at; index < at + count; ++index) {
    if (text[index] < '0' || text[index] > '9') {
      return std::nullopt;
    }
    value = value * 10 + (text[index] - '0');
  }
  return value;
}

// A record's time: an ISO string, or an epoch number.
auto time_of(node const* value) -> std::optional<timestamp> {
  if (auto const text = text_of(value)) {
    return parse_time(*text);
  }
  if (auto const number = integer_of(value)) {
    return from_epoch(*number);
  }
  return std::nullopt;
}

auto read_surface_payload(node const& payload) -> surface {
  auto result           = surface{};
  result.thread_id_     = text_of(member(payload, "id"));
  result.originator_    = text_of(member(payload, "originator"));
  result.cli_version_   = text_of(member(payload, "cli_version"));
  result.cwd_           = text_of(member(payload, "cwd"));
  result.created_       = text_of(member(payload, "timestamp"));
  result.thread_source_ = text_of(member(payload, "thread_source"));
  auto const* source    = member(payload, "source");
  if (source == nullptr) {
    return result;
  }
  if (source->is_string()) {
    result.source_ = source->get_string();
    return result;
  }
  if (source->is_object() && !source->get_object().empty()) {
    result.source_ = source->get_object().begin()->first;
    if (auto const* spawn = member(*source, "subagent"); spawn != nullptr) {
      if (auto const* thread_spawn = member(*spawn, "thread_spawn"); thread_spawn != nullptr) {
        result.parent_thread_id_ = text_of(member(*thread_spawn, "parent_thread_id"));
        result.depth_            = integer_of(member(*thread_spawn, "depth"));
        result.agent_path_       = text_of(member(*thread_spawn, "agent_path"));
      }
    }
  }
  return result;
}

// A function call's arguments are a JSON object written as a string; a custom call's are `{"input": ...}`.
auto arguments_of(node const& payload, std::string_view kind) -> std::string {
  if (kind == "custom_tool_call") {
    auto wrapped     = node{};
    wrapped["input"] = member(payload, "input") != nullptr ? *member(payload, "input") : node{nullptr};
    return to_json(wrapped);
  }
  auto const* raw = member(payload, "arguments");
  if (raw == nullptr) {
    return "null";
  }
  if (raw->is_string()) {
    auto parsed = node{};
    if (!glz::read_json(parsed, raw->get_string())) {
      return to_json(parsed);
    }
  }
  return to_json(*raw);
}

auto make_record(std::size_t line, std::string_view text, node const& root) -> record {
  auto result         = record{};
  result.line_        = line;
  result.text_        = std::string(text);
  result.type_        = text_or_empty(member(root, "type"));
  result.timestamp_   = text_or_empty(member(root, "timestamp"));
  result.time_        = time_of(member(root, "timestamp"));
  result.ordinal_     = integer_of(member(root, "ordinal"));
  auto const* payload = member(root, "payload");
  if (payload == nullptr || !payload->is_object()) {
    return result;
  }
  result.payload_type_       = text_or_empty(member(*payload, "type"));
  result.role_               = text_or_empty(member(*payload, "role"));
  result.turn_id_            = text_or_empty(member(*payload, "turn_id"));
  result.last_agent_message_ = text_of(member(*payload, "last_agent_message"));
  if (result.type_ == "session_meta") {
    result.surface_ = read_surface_payload(*payload);
  }
  if (result.payload_type_ == "function_call" || result.payload_type_ == "custom_tool_call") {
    result.name_           = text_or_empty(member(*payload, "name"));
    result.call_id_        = text_or_empty(member(*payload, "call_id"));
    result.arguments_json_ = arguments_of(*payload, result.payload_type_);
    if (auto const* metadata = member(*payload, "internal_chat_message_metadata_passthrough"); metadata != nullptr) {
      result.call_turn_id_ = text_or_empty(member(*metadata, "turn_id"));
    }
  }
  if (auto const* item = member(*payload, "item"); item != nullptr && item->is_object()) {
    result.item_type_          = text_or_empty(member(*item, "type"));
    result.item_kind_          = text_or_empty(member(*item, "kind"));
    result.agent_thread_id_    = text_or_empty(member(*item, "agent_thread_id"));
    result.agent_path_         = text_or_empty(member(*item, "agent_path"));
    result.item_has_questions_ = member(*item, "questions") != nullptr;
  }
  return result;
}

auto blank(std::string_view line) -> bool {
  return std::ranges::all_of(line, [](char c) { return c == ' ' || c == '\t' || c == '\r'; });
}

} // namespace

auto parse_time(std::string_view text) -> std::optional<timestamp> {
  // YYYY-MM-DDTHH:MM:SS[.fraction](Z|+HH:MM|-HH:MM)
  auto const year   = parse_digits(text, 0, 4);
  auto const month  = parse_digits(text, 5, 2);
  auto const day    = parse_digits(text, 8, 2);
  auto const hour   = parse_digits(text, 11, 2);
  auto const minute = parse_digits(text, 14, 2);
  auto const second = parse_digits(text, 17, 2);
  if (!year || !month || !day || !hour || !minute || !second || text[4] != '-' || text[7] != '-' ||
      (text[10] != 'T' && text[10] != ' ') || text[13] != ':' || text[16] != ':' || *hour > 23 || *minute > 59 || *second > 60) {
    return std::nullopt;
  }
  auto const date = std::chrono::year{*year} / std::chrono::month{static_cast<unsigned>(*month)} /
                    std::chrono::day{static_cast<unsigned>(*day)};
  if (!date.ok()) {
    return std::nullopt;
  }
  auto at       = std::size_t{19};
  auto fraction = std::chrono::nanoseconds{};
  if (at < text.size() && text[at] == '.') {
    ++at;
    auto digits = 0;
    auto value  = std::int64_t{};
    while (at < text.size() && text[at] >= '0' && text[at] <= '9') {
      if (digits < 9) {
        value = value * 10 + (text[at] - '0');
        ++digits;
      }
      ++at;
    }
    if (digits == 0) {
      return std::nullopt;
    }
    for (; digits < 9; ++digits) {
      value *= 10;
    }
    fraction = std::chrono::nanoseconds{value};
  }
  auto offset = std::chrono::minutes{};
  if (at < text.size() && text[at] == 'Z' && at + 1 == text.size()) {
    offset = std::chrono::minutes{0};
  } else if (at + 6 == text.size() && (text[at] == '+' || text[at] == '-') && text[at + 3] == ':') {
    auto const hours   = parse_digits(text, at + 1, 2);
    auto const minutes = parse_digits(text, at + 4, 2);
    if (!hours || !minutes) {
      return std::nullopt;
    }
    offset = std::chrono::hours{*hours} + std::chrono::minutes{*minutes};
    if (text[at] == '-') {
      offset = -offset;
    }
  } else {
    return std::nullopt;
  }
  auto const local = std::chrono::sys_days{date} + std::chrono::hours{*hour} + std::chrono::minutes{*minute} +
                     std::chrono::seconds{*second} + fraction;
  return timestamp{local - offset};
}

auto from_epoch(std::int64_t value) -> timestamp {
  if (value > 100'000'000'000) {
    return timestamp{std::chrono::milliseconds{value}};
  }
  return timestamp{std::chrono::seconds{value}};
}

auto from_duration(std::int64_t seconds, std::int64_t nanoseconds) -> std::chrono::nanoseconds {
  return std::chrono::seconds{seconds} + std::chrono::nanoseconds{nanoseconds};
}

auto rollout::parse(std::string_view text) -> rollout {
  auto result = rollout{};
  auto lines  = std::vector<std::string_view>{};
  for (auto start = std::size_t{}; start <= text.size();) {
    auto const end = text.find('\n', start);
    if (end == std::string_view::npos) {
      lines.push_back(text.substr(start));
      break;
    }
    lines.push_back(text.substr(start, end - start));
    start = end + 1;
  }
  // The text after the last newline is a line still being written, unless it is empty.
  auto const unterminated = !lines.empty() && !lines.back().empty();
  if (!unterminated && !lines.empty()) {
    lines.pop_back();
  }
  for (auto index = std::size_t{}; index < lines.size(); ++index) {
    auto const line = lines[index];
    if (blank(line)) {
      continue;
    }
    auto root = node{};
    if (glz::read_json(root, line) || !root.is_object()) {
      if (index + 1 == lines.size() && unterminated) {
        result.partial_tail_ = true;
      } else {
        ++result.bad_lines_;
      }
      continue;
    }
    result.records_.push_back(make_record(index + 1, line, root));
  }
  order_records(result.records_);
  return result;
}

auto order_records(std::vector<record>& records, std::size_t sorted) -> void {
  if (!std::ranges::all_of(records, [](record const& entry) { return entry.ordinal_.has_value(); })) {
    return;
  }
  auto const by_ordinal = [](record const& left, record const& right) { return *left.ordinal_ < *right.ordinal_; };
  auto const middle     = records.begin() + static_cast<std::ptrdiff_t>(std::min(sorted, records.size()));
  std::stable_sort(middle, records.end(), by_ordinal);
  std::inplace_merge(records.begin(), middle, records.end(), by_ordinal);
}

auto load(std::filesystem::path const& path) -> std::expected<rollout, std::string> {
  if (zstd::is_compressed(path)) {
    return zstd::decompress(path).transform([](std::string const& text) { return rollout::parse(text); });
  }
  auto file = std::ifstream(path, std::ios::binary);
  if (!file) {
    return std::unexpected(std::format("cannot open {}", path.string()));
  }
  auto contents = std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
  return rollout::parse(contents);
}

auto read_surface(std::span<record const> records) -> std::optional<surface> {
  if (records.empty() || records.front().type_ != "session_meta") {
    return std::nullopt;
  }
  return records.front().surface_;
}

auto argument(tool_call const& call, std::string_view key) -> std::optional<std::string> {
  auto parsed = node{};
  if (glz::read_json(parsed, call.arguments_json_)) {
    return std::nullopt;
  }
  if (auto const* value = member(parsed, key); value != nullptr) {
    return to_json(*value);
  }
  return std::nullopt;
}

auto argument_names(tool_call const& call) -> std::vector<std::string> {
  auto parsed = node{};
  if (glz::read_json(parsed, call.arguments_json_) || !parsed.is_object()) {
    return {};
  }
  auto names = std::vector<std::string>{};
  for (auto const& [name, value] : parsed.get_object()) {
    names.push_back(name);
  }
  std::ranges::sort(names);
  return names;
}

auto turn::calls_named(std::string_view name) const -> std::vector<tool_call> {
  auto result = std::vector<tool_call>{};
  for (auto const& call : calls_) {
    if (call.name_ == name) {
      result.push_back(call);
    }
  }
  return result;
}

auto read_turns(std::span<record const> records, std::optional<timestamp> until) -> std::vector<turn> {
  auto result       = std::vector<turn>{};
  auto by_id        = std::map<std::string, std::size_t, std::less<>>{};
  auto last_running = [&result]() -> turn* {
    for (auto& candidate : std::views::reverse(result)) {
      if (candidate.running()) {
        return &candidate;
      }
    }
    return nullptr;
  };
  for (auto const& entry : records) {
    if (until && entry.time_ && *entry.time_ > *until) {
      break;
    }
    if (entry.type_ == "event_msg" && entry.payload_type_ == "task_started") {
      auto started          = turn{};
      started.turn_id_      = entry.turn_id_;
      started.started_      = entry.timestamp_;
      started.started_time_ = entry.time_;
      result.push_back(std::move(started));
      if (!entry.turn_id_.empty()) {
        by_id[entry.turn_id_] = result.size() - 1;
      }
    } else if (entry.type_ == "event_msg" && (entry.payload_type_ == "task_complete" || entry.payload_type_ == "turn_aborted")) {
      auto* target = static_cast<turn*>(nullptr);
      if (!entry.turn_id_.empty()) {
        if (auto const found = by_id.find(entry.turn_id_); found != by_id.end()) {
          target = &result[found->second];
        }
      } else if (!result.empty() && result.back().running()) {
        target = &result.back();
      }
      if (target == nullptr || !target->running()) {
        continue;
      }
      target->ended_        = entry.timestamp_;
      target->ended_time_   = entry.time_;
      target->end_type_     = entry.payload_type_;
      target->last_message_ = entry.last_agent_message_;
    } else if (entry.type_ == "response_item" &&
               (entry.payload_type_ == "function_call" || entry.payload_type_ == "custom_tool_call")) {
      auto* target = static_cast<turn*>(nullptr);
      if (!entry.call_turn_id_.empty()) {
        if (auto const found = by_id.find(entry.call_turn_id_); found != by_id.end()) {
          target = &result[found->second];
        }
      }
      if (target == nullptr) {
        target = last_running();
      }
      if (target != nullptr) {
        target->calls_.push_back(tool_call{.name_           = entry.name_,
                                           .kind_           = entry.payload_type_,
                                           .arguments_json_ = entry.arguments_json_,
                                           .call_id_        = entry.call_id_,
                                           .timestamp_      = entry.timestamp_});
      }
    }
  }
  return result;
}

auto read_subagent_activity(std::span<record const> records) -> std::vector<subagent_event> {
  auto result = std::vector<subagent_event>{};
  for (auto const& entry : records) {
    if (entry.type_ == "event_msg" && entry.payload_type_ == "item_completed" && entry.item_type_ == "SubAgentActivity") {
      result.push_back(subagent_event{.kind_            = entry.item_kind_,
                                      .agent_thread_id_ = entry.agent_thread_id_,
                                      .agent_path_      = entry.agent_path_,
                                      .timestamp_       = entry.timestamp_});
    }
  }
  return result;
}

auto opening_context::lists(std::string_view marker) const -> bool {
  auto const found = found_.find(std::string(marker));
  return found != found_.end() && found->second;
}

auto read_opening_context(std::span<record const> records, std::span<std::string const> markers) -> opening_context {
  auto result = opening_context{};
  for (auto const& marker : markers) {
    result.found_[marker] = false;
  }
  for (auto index = std::size_t{}; index < records.size(); ++index) {
    auto const& entry = records[index];
    if (entry.type_ != "response_item" || entry.payload_type_ != "message" || entry.role_ != "user") {
      continue;
    }
    for (auto const& before : records.first(index)) {
      if (before.type_ == "session_meta") {
        continue;
      }
      ++result.records_before_;
      if (before.role_ == "developer" && before.text_.contains(skills_mark)) {
        result.skill_list_ = true;
      }
      for (auto const& marker : markers) {
        if (before.text_.contains(marker)) {
          result.found_[marker] = true;
        }
      }
    }
    result.user_index_ = index;
    result.ready_      = result.skill_list_;
    if (!result.ready_) {
      // Not ready: nothing found counts yet (R20).
      for (auto& [marker, found] : result.found_) {
        found = false;
      }
    }
    return result;
  }
  return result;
}

} // namespace impulsor::host::codex
