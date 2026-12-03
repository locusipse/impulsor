/**
 * @file
 * @brief Implements the Claude Code reader: the line tail, hook events and the spool, the settings file, and turns
 * from the transcript.
 * @see impulsor.host.claude
 */
module;

#include <glaze/json.hpp>

module impulsor.host.claude;

import centurion.engine.crypto;
import std;

/// @cond internal
namespace impulsor::host::claude {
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

auto text_of(node const& value, std::string_view name) -> std::optional<std::string> {
  auto const* found = member(value, name);
  return found != nullptr && found->is_string() ? std::optional{found->get_string()} : std::nullopt;
}

auto boolean_of(node const& value, std::string_view name) -> std::optional<bool> {
  auto const* found = member(value, name);
  return found != nullptr && found->is_boolean() ? std::optional{found->get_boolean()} : std::nullopt;
}

auto quote(std::string_view text) -> std::string {
  return glz::write_json(std::string(text)).value_or(std::string{R"("")"});
}

} // namespace

auto parse_time(std::string_view text) -> std::optional<timestamp> {
  // YYYY-MM-DDTHH:MM:SS[.fff...]Z
  if (text.size() < 20U || text[4] != '-' || text[7] != '-' || text[10] != 'T' || text[13] != ':' || text[16] != ':' ||
      text.back() != 'Z') {
    return std::nullopt;
  }
  auto number = [&](std::size_t at, std::size_t width) -> std::optional<int> {
    auto value = 0;
    if (std::from_chars(text.data() + at, text.data() + at + width, value).ec != std::errc{}) {
      return std::nullopt;
    }
    return value;
  };
  auto const year = number(0, 4), month = number(5, 2), day = number(8, 2), hour = number(11, 2), minute = number(14, 2),
             second = number(17, 2);
  if (!year || !month || !day || !hour || !minute || !second) {
    return std::nullopt;
  }
  auto const date = std::chrono::year{*year} / std::chrono::month{static_cast<unsigned>(*month)} /
                    std::chrono::day{static_cast<unsigned>(*day)};
  if (!date.ok()) {
    return std::nullopt;
  }
  auto millis = 0;
  if (text[19] == '.') {
    auto digits = text.substr(20, text.size() - 21);
    if (digits.empty() || !std::ranges::all_of(digits, [](char c) { return c >= '0' && c <= '9'; })) {
      return std::nullopt;
    }
    auto padded = std::string(digits.substr(0, 3));
    padded.resize(3, '0');
    std::from_chars(padded.data(), padded.data() + 3, millis);
  } else if (text.size() != 20U) {
    return std::nullopt;
  }
  return std::chrono::sys_days{date} + std::chrono::hours{*hour} + std::chrono::minutes{*minute} + std::chrono::seconds{*second} +
         std::chrono::milliseconds{millis};
}

// ---- line_tail -----------------------------------------------------------------------------------------------------

line_tail::line_tail(std::filesystem::path path) : _path(std::move(path)) {
}

auto line_tail::poll() -> poll_status {
  if (_truncated) {
    return poll_status::truncated;
  }
  auto       error = std::error_code{};
  auto const size  = std::filesystem::file_size(_path, error);
  if (error) {
    return poll_status::missing;
  }
  if (size < _offset) {
    _truncated = true;
    return poll_status::truncated;
  }
  if (size == _offset) {
    return poll_status::unchanged;
  }
  auto file = std::ifstream(_path, std::ios::binary);
  if (!file) {
    return poll_status::missing;
  }
  file.seekg(static_cast<std::streamoff>(_offset));
  auto chunk = std::string(static_cast<std::size_t>(size - _offset), '\0');
  file.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
  chunk.resize(static_cast<std::size_t>(file.gcount()));
  _offset += chunk.size();
  _pending += chunk;
  auto added = false;
  for (auto newline = _pending.find('\n'); newline != std::string::npos; newline = _pending.find('\n')) {
    _lines.push_back(_pending.substr(0, newline));
    _pending.erase(0, newline + 1);
    added = true;
  }
  return added ? poll_status::advanced : poll_status::unchanged;
}

// ---- Hook events ---------------------------------------------------------------------------------------------------

// The task a prompt Claude Code submitted itself names: `<task-notification>` then `<task-id>ID</task-id>`.
auto notified_task(std::string_view prompt) -> std::optional<std::string> {
  constexpr auto opening = std::string_view{"<task-notification>"};
  constexpr auto open_id = std::string_view{"<task-id>"};
  constexpr auto shut_id = std::string_view{"</task-id>"};
  auto const     start   = prompt.find_first_not_of(" \t\r\n");
  if (start == std::string_view::npos || !prompt.substr(start).starts_with(opening)) {
    return std::nullopt;
  }
  auto const from = prompt.find(open_id);
  if (from == std::string_view::npos) {
    return std::nullopt;
  }
  auto const to = prompt.find(shut_id, from + open_id.size());
  if (to == std::string_view::npos || to == from + open_id.size()) {
    return std::nullopt;
  }
  return std::string(prompt.substr(from + open_id.size(), to - from - open_id.size()));
}

auto parse_hook_line(std::string_view text, std::size_t line) -> std::optional<hook_event> {
  auto root = node{};
  if (glz::read_json(root, text) || !root.is_object()) {
    return std::nullopt;
  }
  auto const  received = text_of(root, "received_at").and_then([](std::string const& time) { return parse_time(time); });
  auto const* event    = member(root, "event");
  if (!received || event == nullptr) {
    return std::nullopt;
  }
  auto name    = text_of(*event, "hook_event_name");
  auto session = text_of(*event, "session_id");
  if (!name || !session) {
    return std::nullopt;
  }
  auto result =
      hook_event{.line_ = line, .received_at_ = *received, .event_ = std::move(*name), .session_id_ = std::move(*session)};
  result.transcript_path_       = text_of(*event, "transcript_path");
  result.cwd_                   = text_of(*event, "cwd");
  result.permission_mode_       = text_of(*event, "permission_mode");
  result.source_                = text_of(*event, "source");
  result.stop_hook_active_      = boolean_of(*event, "stop_hook_active");
  result.agent_id_              = text_of(*event, "agent_id");
  result.agent_type_            = text_of(*event, "agent_type");
  result.tool_name_             = text_of(*event, "tool_name");
  result.notification_type_     = text_of(*event, "notification_type");
  result.reason_                = text_of(*event, "reason");
  result.prompt_id_             = text_of(*event, "prompt_id");
  result.last_message_          = text_of(*event, "last_assistant_message");
  result.agent_transcript_path_ = text_of(*event, "agent_transcript_path");
  result.model_                 = text_of(*event, "model");
  if (auto const* effort = member(*event, "effort"); effort != nullptr && effort->is_object()) {
    result.effort_ = text_of(*effort, "level");
  }
  if (auto const* tasks = member(*event, "background_tasks"); tasks != nullptr && tasks->is_array()) {
    result.background_tasks_ = tasks->get_array().size();
  }
  // The prompt is the driver's own text, or a person's: only its digest is kept, and the task a notification names.
  if (auto const prompt = text_of(*event, "prompt")) {
    result.prompt_sha256_ = centurion::engine::crypto::sha256_hex(*prompt);
    result.task_id_       = notified_task(*prompt);
  }
  return result;
}

auto spool_line(std::string_view stdin_json, timestamp received_at) -> std::expected<std::string, std::string> {
  auto event = node{};
  if (glz::read_json(event, stdin_json) || !event.is_object()) {
    return std::unexpected(std::string{"the hook's input isn't a JSON object"});
  }
  if (!text_of(event, "hook_event_name") || !text_of(event, "session_id")) {
    return std::unexpected(std::string{"the hook's input has no hook_event_name or session_id"});
  }
  auto compact = glz::write_json(event);
  if (!compact) {
    return std::unexpected(std::string{"the hook's input can't be written back"});
  }
  return std::format(R"({{"received_at":"{:%Y-%m-%dT%H:%M:%S}Z","event":{}}})", received_at, *compact);
}

auto settings_json(std::string_view command) -> std::string {
  auto hooks = std::string{};
  for (auto const event : hooked_events) {
    hooks += hooks.empty() ? "" : ",";
    hooks += std::format(R"({}:[{{"hooks":[{{"type":"command","command":{},"timeout":10}}]}}])", quote(event), quote(command));
  }
  return std::format(R"({{"hooks":{{{}}}}})", hooks);
}

spool::spool(std::filesystem::path path) : _tail(std::move(path)) {
}

auto spool::poll() -> poll_status {
  auto const status = _tail.poll();
  auto const lines  = _tail.lines();
  for (; _parsed < lines.size(); ++_parsed) {
    if (auto event = parse_hook_line(lines[_parsed], _parsed + 1)) {
      _events.push_back(std::move(*event));
    } else {
      ++_bad;
    }
  }
  return status;
}

auto observe_hooks(std::span<hook_event const> events, std::string_view session, timestamp since) -> hook_state {
  auto state = hook_state{};
  for (auto const& event : events) {
    if (event.session_id_ != session || event.received_at_ < since) {
      continue;
    }
    if (event.event_ == "UserPromptSubmit") {
      // A notification Claude Code submitted itself is never the prompt a send is waiting for.
      if (!state.prompt_submitted_ && !event.task_id_) {
        state.prompt_submitted_ = event;
      }
      state.approval_pending_.reset();
    } else if (event.event_ == "Stop") {
      if (!state.stopped_) {
        state.stopped_ = event;
      }
      state.approval_pending_.reset();
    } else if (event.event_ == "PermissionRequest" ||
               (event.event_ == "Notification" && event.notification_type_ == "permission_prompt")) {
      state.approval_pending_ = event;
    } else if (event.event_ == "SubagentStop") {
      state.subagents_stopped_.push_back(event);
    } else if (event.event_ == "SubagentStart") {
      state.subagents_started_.push_back(event);
    } else if (event.event_ == "SessionEnd") {
      state.session_end_ = event;
    }
  }
  return state;
}

// ---- The transcript ------------------------------------------------------------------------------------------------

auto parse_transcript_line(std::string_view line_text, std::size_t line) -> std::optional<transcript_record> {
  auto root = node{};
  if (glz::read_json(root, line_text) || !root.is_object()) {
    return std::nullopt;
  }
  auto type = text_of(root, "type");
  // Only the conversation's records; session-owner (account IDs), api-request and the rest are never read. Of the
  // attachments, only a message typed mid-turn: Claude Code queues it and hands it to the running turn.
  if (type && *type == "attachment") {
    auto const* attached = member(root, "attachment");
    if (attached == nullptr || text_of(*attached, "type") != "queued_command" || text_of(*attached, "commandMode") != "prompt") {
      return std::nullopt;
    }
    auto queued = text_of(*attached, "prompt");
    if (!queued) {
      return std::nullopt;
    }
    auto result           = transcript_record{};
    result.line_          = line;
    result.type_          = "attachment";
    result.uuid_          = text_of(root, "uuid").value_or("");
    result.parent_uuid_   = text_of(root, "parentUuid");
    result.session_id_    = text_of(root, "sessionId").value_or("");
    result.time_          = text_of(root, "timestamp").and_then([](std::string const& time) { return parse_time(time); });
    result.sidechain_     = boolean_of(root, "isSidechain").value_or(false);
    result.queued_prompt_ = std::move(*queued);
    return result;
  }
  if (!type || (*type != "user" && *type != "assistant" && *type != "system")) {
    return std::nullopt;
  }
  auto result         = transcript_record{};
  result.line_        = line;
  result.type_        = std::move(*type);
  result.uuid_        = text_of(root, "uuid").value_or("");
  result.parent_uuid_ = text_of(root, "parentUuid");
  result.session_id_  = text_of(root, "sessionId").value_or("");
  result.time_        = text_of(root, "timestamp").and_then([](std::string const& time) { return parse_time(time); });
  result.sidechain_   = boolean_of(root, "isSidechain").value_or(false);
  if (auto const* message = member(root, "message"); message != nullptr) {
    result.role_         = text_of(*message, "role").value_or("");
    result.stop_reason_  = text_of(*message, "stop_reason");
    auto const* content  = member(*message, "content");
    auto        text     = std::string{};
    auto        has_text = false;
    if (content != nullptr && content->is_string()) {
      text     = content->get_string();
      has_text = true;
    } else if (content != nullptr && content->is_array()) {
      for (auto const& block : content->get_array()) {
        auto const kind = text_of(block, "type").value_or("");
        if (kind == "text") {
          text += text.empty() ? "" : "\n";
          text += text_of(block, "text").value_or("");
          has_text = true;
        } else if (kind == "tool_result") {
          result.tool_result_ = true;
        } else if (kind == "tool_use") {
          result.tool_uses_.push_back(text_of(block, "name").value_or(""));
        }
      }
    }
    if (has_text) {
      result.text_ = std::move(text);
    }
    result.prompt_ = result.type_ == "user" && has_text && !result.tool_result_;
    // A skill's load: a meta record after the Skill tool's result, opening with the folder the skill was read from.
    // Which plugin copy served a skill shows only here: the listing names skills, not paths (seen live with 2.1.334).
    constexpr auto base_line = std::string_view{"Base directory for this skill: "};
    if (result.type_ == "user" && boolean_of(root, "isMeta").value_or(false) && result.text_ &&
        result.text_->starts_with(base_line)) {
      auto const rest    = std::string_view{*result.text_}.substr(base_line.size());
      result.skill_base_ = std::string(rest.substr(0, rest.find('\n')));
    }
  }
  // An Agent the model started in the background: its tool result says so, with the agent's ID. A finished agent
  // that SendMessage resumed runs in the background the same way and answers through its own notification; its
  // result names it in `resumedAgentId` (seen live with 2.1.335).
  if (auto const* used = member(root, "toolUseResult"); used != nullptr && used->is_object()) {
    if (boolean_of(*used, "isAsync").value_or(false)) {
      if (auto agent = text_of(*used, "agentId")) {
        result.async_agents_.push_back(std::move(*agent));
      }
    } else if (boolean_of(*used, "success").value_or(false)) {
      if (auto agent = text_of(*used, "resumedAgentId")) {
        result.async_agents_.push_back(std::move(*agent));
      }
    }
  }
  return result;
}

auto follow_turn(std::span<hook_event const> events, std::string_view session, timestamp submitted,
                 std::span<transcript_record const> transcript) -> turn_progress {
  auto progress  = turn_progress{};
  auto notified  = std::set<std::string>{};
  auto own       = true; // The first submit at or after `submitted` is the turn's own.
  auto until     = std::optional<timestamp>{};
  auto stop_open = std::optional<hook_event>{};
  for (auto const& event : events) {
    if (event.session_id_ != session || event.received_at_ < submitted) {
      continue;
    }
    if (event.event_ == "UserPromptSubmit") {
      if (own) {
        own = false;
        continue;
      }
      if (!event.task_id_) {
        until = event.received_at_; // Someone's prompt: a new turn, not this one.
        break;
      }
      notified.insert(*event.task_id_);
      progress.continued_by_.push_back(*event.task_id_);
      stop_open.reset();
    } else if (event.event_ == "Stop" && !stop_open) {
      stop_open           = event;
      progress.last_stop_ = event;
      if (!progress.first_stop_) {
        progress.first_stop_ = event;
      }
    }
  }
  // The background agents the main conversation started during the turn, and not yet delivered.
  for (auto const& record : transcript) {
    if (record.sidechain_ || !record.time_ || *record.time_ < submitted - std::chrono::seconds{1} ||
        (until && *record.time_ >= *until)) {
      continue;
    }
    for (auto const& agent : record.async_agents_) {
      if (!notified.contains(agent) && !std::ranges::contains(progress.pending_, agent)) {
        progress.pending_.push_back(agent);
      }
    }
  }
  if (stop_open && progress.pending_.empty()) {
    progress.stopped_ = stop_open;
  }
  return progress;
}

auto opening_context::lists(std::string_view marker) const -> bool {
  auto const found = found_.find(std::string(marker));
  return ready_ && found != found_.end() && found->second;
}

auto read_opening_context(std::span<std::string const> lines, std::span<std::string const> markers) -> opening_context {
  auto result = opening_context{};
  for (auto const& marker : markers) {
    result.found_.emplace(marker, false);
  }
  auto chain = std::optional<bool>{};
  for (auto const& line : lines) {
    auto root = node{};
    if (glz::read_json(root, line) || !root.is_object()) {
      continue;
    }
    auto const sidechain = boolean_of(root, "isSidechain").value_or(false);
    if (!chain) {
      chain = sidechain;
    } else if (sidechain != *chain) {
      continue;
    }
    if (!result.version_) {
      result.version_    = text_of(root, "version");
      result.entrypoint_ = result.version_ ? text_of(root, "entrypoint") : std::nullopt;
    }
    auto const type = text_of(root, "type").value_or("");
    if (type == "assistant") {
      result.ready_ = true;
      break;
    }
    ++result.records_before_;
    if (type == "attachment") {
      if (auto const* attachment = member(root, "attachment");
          attachment != nullptr && text_of(*attachment, "type") == "skill_listing") {
        result.skill_list_ = true;
      }
    }
    for (auto& [marker, present] : result.found_) {
      present = present || line.contains(marker);
    }
  }
  if (!result.ready_) {
    for (auto& entry : result.found_) {
      entry.second = false; // not a result until the context is complete
    }
  }
  return result;
}

auto read_turns(std::span<transcript_record const> records) -> std::vector<turn> {
  auto turns = std::vector<turn>{};
  for (auto const& record : records) {
    if (record.sidechain_) {
      if (!turns.empty()) {
        ++turns.back().sidechain_records_;
      }
      continue;
    }
    if (record.prompt_ && record.time_) {
      auto opened         = turn{};
      opened.prompt_uuid_ = record.uuid_;
      opened.started_     = *record.time_;
      turns.push_back(std::move(opened));
      continue;
    }
    if (turns.empty() || record.type_ != "assistant") {
      continue;
    }
    auto& current = turns.back();
    std::ranges::copy(record.tool_uses_, std::back_inserter(current.tool_uses_));
    if (record.stop_reason_ == "end_turn") {
      current.ended_ = record.time_.value_or(current.started_);
      current.reply_ = record.text_;
    }
  }
  return turns;
}

auto input_box_showing(std::string_view screen) -> bool {
  constexpr auto prompt  = std::string_view{"\u276f"};
  constexpr auto rule    = std::string_view{"\u2500"};
  auto const     is_rule = [&](std::string_view line) {
    while (!line.empty() && (line.back() == ' ' || line.back() == '\r')) {
      line.remove_suffix(1);
    }
    if (line.empty()) {
      return false;
    }
    for (; !line.empty(); line.remove_prefix(rule.size())) {
      if (!line.starts_with(rule)) {
        return false;
      }
    }
    return true;
  };
  auto previous = std::string_view{};
  for (auto const piece : std::views::split(screen, '\n')) {
    auto const line = std::string_view(piece.begin(), piece.end());
    if (line.starts_with(prompt) && is_rule(previous)) {
      return true;
    }
    if (line.find_first_not_of(" \r") != std::string_view::npos) {
      previous = line;
    }
  }
  return false;
}

} // namespace impulsor::host::claude
/// @endcond
