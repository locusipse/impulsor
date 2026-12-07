/**
 * @file
 * @brief Implements the terminal and host work the operations share: the watcher, the rollout follower, the result
 * parts, and the pure parts: overlay texts, the `/status` screen, UUIDv7 times and send reconciliation.
 * @see impulsor.driver
 */
module;

#include <glaze/json.hpp>

module impulsor.driver;

import :support;
import impulsor.backend;
import impulsor.digest;
import impulsor.host.codex;
import impulsor.session;
import std;

/// @cond internal
namespace impulsor::driver {
namespace {

namespace codex = host::codex;

auto trimmed(std::string_view line) -> std::string_view {
  auto const first = line.find_first_not_of(" \t\r│|");
  if (first == std::string_view::npos) {
    return {};
  }
  auto const last = line.find_last_not_of(" \t\r│|");
  return line.substr(first, last - first + 1);
}

auto hex_value(char digit) -> std::optional<std::uint64_t> {
  if (digit >= '0' && digit <= '9') {
    return static_cast<std::uint64_t>(digit - '0');
  }
  if (digit >= 'a' && digit <= 'f') {
    return static_cast<std::uint64_t>(digit - 'a' + 10);
  }
  if (digit >= 'A' && digit <= 'F') {
    return static_cast<std::uint64_t>(digit - 'A' + 10);
  }
  return std::nullopt;
}

} // namespace

auto to_string(outcome value) noexcept -> std::string_view {
  switch (value) {
  case outcome::ok:
    return "ok";
  case outcome::blocked:
    return "blocked";
  case outcome::missed_window:
    return "missed_window";
  case outcome::steered:
    return "steered";
  case outcome::driver_error:
    return "driver_error";
  case outcome::needs_session:
    return "needs_session";
  }
  return "driver_error";
}

// ---- Support ---------------------------------------------------------------------------------------------------

auto epoch_ms(std::chrono::system_clock::time_point at) -> std::int64_t {
  return std::chrono::duration_cast<std::chrono::milliseconds>(at.time_since_epoch()).count();
}

auto from_epoch_ms(std::int64_t value) -> std::chrono::system_clock::time_point {
  return std::chrono::system_clock::time_point{
      std::chrono::duration_cast<std::chrono::system_clock::duration>(std::chrono::milliseconds{value})};
}

auto epoch_ms(host::codex::timestamp at) -> std::int64_t {
  return std::chrono::duration_cast<std::chrono::milliseconds>(at.time_since_epoch()).count();
}

auto sha256(std::string_view text) -> std::string {
  return impulsor::digest::sha256_hex(text);
}

auto succeed(std::string result_json) -> result {
  return result{
      .status_        = result_status::succeeded,
      .result_json_   = std::move(result_json),
      .error_class_   = {},
      .error_message_ = {},
      .error_json_    = std::nullopt,
  };
}

auto invalid_input(std::string message) -> result {
  auto const json = glz::write_json(message).value_or(std::string{R"("")"});
  return result{
      .status_        = result_status::failed,
      .result_json_   = std::nullopt,
      .error_class_   = "invalid_input",
      .error_message_ = message,
      .error_json_    = std::format(R"({{"code":"invalid_input","message":{},"retryable":false}})", json),
  };
}

auto describe(session::error const& failure) -> std::string {
  if (failure.code_.empty()) {
    return std::format("{}: {}", backend::to_string(failure.kind_), failure.message_);
  }
  return std::format("{} {}: {}", backend::to_string(failure.kind_), failure.code_, failure.message_);
}

watcher::watcher(session::host& terminal, std::string pane, std::vector<std::string> also)
    : _terminal(&terminal), _pane(std::move(pane)), _also(std::move(also)) {
}

auto watcher::check() -> finding {
  auto found = finding{};
  auto panes = std::vector<std::string>{_pane};
  panes.insert(panes.end(), _also.begin(), _also.end());
  for (auto const& pane : panes) {
    auto const primary = pane == _pane;
    auto       state   = _terminal->status(pane);
    if (!state) {
      found.error_ = std::move(state.error());
      return found;
    }
    if (primary) {
      ++_record.status_checks_;
      auto const name = std::string(backend::to_string(state->status_));
      if (_record.statuses_.empty() || _record.statuses_.back() != name) {
        _record.statuses_.push_back(name);
      }
      found.state_ = *state;
    }
    auto visible = _terminal->read(pane, backend::read_source::visible, std::nullopt);
    if (!visible) {
      found.error_ = std::move(visible.error());
      return found;
    }
    if (primary) {
      ++_record.screen_checks_;
      _record.last_screen_sha256_ = sha256(visible->text_);
      _screen                     = visible->text_;
    }
    // herdr's status for a Codex TUI on the shared daemon is itself read from the screen: screen evidence (architecture 3.4).
    if (state->status_ == backend::agent_status::blocked) {
      found.blocked_ = blocked_info{
          .pane_id_ = pane, .evidence_ = "screen", .signal_ = "status", .matched_ = std::nullopt, .screen_ = visible->text_};
      return found;
    }
    if (auto const overlay = find_overlay(visible->text_)) {
      found.blocked_ = blocked_info{.pane_id_  = pane,
                                    .evidence_ = "screen",
                                    .signal_   = "overlay",
                                    .matched_  = std::string(*overlay),
                                    .screen_   = visible->text_};
      return found;
    }
  }
  return found;
}

auto watcher::last_status() const -> std::string {
  return _record.statuses_.empty() ? std::string{"unknown"} : _record.statuses_.back();
}

rollout_follower::rollout_follower(host::codex::session_index& sessions, std::string thread)
    : _sessions(&sessions), _thread(std::move(thread)) {
}

auto rollout_follower::poll() -> void {
  if (!_tail) {
    auto const path = _sessions->find(_thread);
    if (!path) {
      return;
    }
    _tail.emplace(*path);
  }
  _tail->poll();
}

auto rollout_follower::records() const -> std::span<host::codex::record const> {
  return _tail ? _tail->records() : std::span<host::codex::record const>{};
}

// ---- Pure parts ------------------------------------------------------------------------------------------------

auto find_overlay(std::string_view screen) -> std::optional<std::string_view> {
  for (auto const text : overlay_texts) {
    if (screen.contains(text)) {
      return text;
    }
  }
  for (auto const text : claude_dialog_texts) {
    if (screen.contains(text)) {
      return text;
    }
  }
  // Codex 0.174.0 asks at startup before /status is available. Match its prompt and choice independently of line wraps.
  constexpr auto trust_prompt = std::string_view{"Trust this folder?"};
  if (screen.contains(trust_prompt) && screen.contains("Trust and continue")) {
    return trust_prompt;
  }
  return std::nullopt;
}

namespace {

auto parse_status_rows(std::string_view block, std::string_view directory, std::string_view server, std::string_view permissions)
    -> status_screen {
  auto result   = status_screen{};
  result.found_ = true;

  // `Label:   value` rows. Codex wraps a long value itself (a live check, 0.172.0): each further piece is on its own
  // line, indented, with no label. The pieces join without spaces, since the wrap falls mid-path.
  auto rows = std::vector<std::pair<std::string, std::string>>{};
  for (auto const piece : std::views::split(block, '\n')) {
    auto const line    = std::string_view(piece.begin(), piece.end());
    auto const content = trimmed(line);
    if (content.empty()) {
      continue;
    }
    auto const colon    = content.find(':');
    auto const labelled = colon != std::string_view::npos && colon > 0 && colon + 1 < content.size() &&
                          (content[colon + 1] == ' ' || content[colon + 1] == '\t') &&
                          std::ranges::all_of(content.substr(0, colon), [](char c) {
                            return std::isalpha(static_cast<unsigned char>(c)) != 0 || c == ' ' || c == '.' || c == '-';
                          });
    if (labelled) {
      rows.emplace_back(std::string(content.substr(0, colon)), std::string(trimmed(content.substr(colon + 1))));
    } else if (!rows.empty() && line.starts_with(' ')) {
      rows.back().second += content;
    }
  }

  // Codex may show a path under the home folder as `~/...`.
  auto const home = [] {
    // NOLINTNEXTLINE(concurrency-mt-unsafe): read on the activities' one thread.
    auto const* value = std::getenv("HOME");
    return value == nullptr ? std::string{} : std::string(value);
  }();
  auto const same_directory = [&](std::string_view shown) {
    auto value = std::string(shown);
    if (value.starts_with("~/") && !home.empty()) {
      value = home + value.substr(1);
    }
    while (value.size() > 1U && value.ends_with('/')) {
      value.pop_back();
    }
    auto wanted = std::string(directory);
    while (wanted.size() > 1U && wanted.ends_with('/')) {
      wanted.pop_back();
    }
    return !wanted.empty() && value == wanted;
  };

  for (auto const& [label, value] : rows) {
    if (label == "Server" || label == "Model" || label == "Directory" || label == "Permissions" || label == "Session") {
      result.lines_.push_back(std::format("{}: {}", label, value));
    }
    if (label == "Server") {
      result.server_ = result.server_ || value.contains(server);
    } else if (label == "Directory") {
      result.directory_ = result.directory_ || same_directory(value);
    } else if (label == "Permissions") {
      result.permissions_ = result.permissions_ || value.contains(permissions);
    } else if (label == "Session" && value.size() >= 36U && uuid_v7_time(std::string_view(value).substr(0, 36))) {
      result.session_ = value.substr(0, 36);
    }
  }
  return result;
}

auto trim_status_line(std::string_view line) -> std::string_view {
  constexpr auto spaces = std::string_view{" \t\r"};
  auto const     first  = line.find_first_not_of(spaces);
  if (first == std::string_view::npos) {
    return {};
  }
  return line.substr(first, line.find_last_not_of(spaces) - first + 1);
}

auto is_tab_bar(std::string_view line) -> bool {
  constexpr auto tabs = std::array<std::string_view, 3>{"Overview", "Configuration", "Session"};
  for (auto const tab : tabs) {
    line = trim_status_line(line);
    if (!line.starts_with(tab)) {
      return false;
    }
    line.remove_prefix(tab.size());
    if (!line.empty() && line.front() != ' ' && line.front() != '\t') {
      return false;
    }
  }
  return trim_status_line(line).empty();
}

auto has_default_status_keys(std::string_view line) -> bool {
  return line.starts_with("←/→ tabs") && line.ends_with("esc close");
}

} // namespace

auto parse_status_screen(std::string_view text, std::string_view directory, std::string_view server, std::string_view permissions)
    -> status_screen {
  auto const start = text.rfind("OpenAI Codex");
  return start == std::string_view::npos ? status_screen{}
                                         : parse_status_rows(text.substr(start), directory, server, permissions);
}

auto parse_status_modal(std::string_view visible, std::string_view directory, std::string_view server,
                        std::string_view permissions) -> std::optional<status_modal> {
  constexpr auto title         = std::string_view{">_ Session status"};
  auto           after_heading = std::optional<std::size_t>{};
  auto           partial_modal = false;
  for (auto const piece : std::views::split(visible, '\n')) {
    auto const row     = std::string_view(piece.begin(), piece.end());
    auto const heading = trim_status_line(row);
    if (heading.starts_with(title) &&
        (heading.size() == title.size() || heading[title.size()] == ' ' || heading[title.size()] == '\t')) {
      after_heading = static_cast<std::size_t>(row.data() - visible.data()) + row.size();
    }
    partial_modal = partial_modal || is_tab_bar(heading) || has_default_status_keys(heading);
  }
  if (!after_heading) {
    return partial_modal ? std::optional{status_modal{}} : std::nullopt;
  }

  constexpr auto whitespace = std::string_view{" \t\r\n"};
  auto const     tail       = visible.substr(*after_heading);
  auto const     first      = tail.find_first_not_of(whitespace);
  if (first == std::string_view::npos) {
    return status_modal{};
  }
  auto const body         = tail.substr(first, tail.find_last_not_of(whitespace) - first + 1);
  auto const tab_end      = body.find('\n');
  auto const footer_start = body.rfind('\n');
  if (tab_end == std::string_view::npos || tab_end == footer_start || !is_tab_bar(body.substr(0, tab_end))) {
    return status_modal{};
  }
  auto const footer = trim_status_line(body.substr(footer_start + 1));
  // Default bindings only. The footer is the bottommost painted line of the active modal.
  if (!has_default_status_keys(footer)) {
    return status_modal{};
  }

  auto       fields = parse_status_rows(body.substr(tab_end + 1, footer_start - tab_end - 1), directory, server, permissions);
  auto const has    = [&](std::string_view label) {
    return std::ranges::any_of(fields.lines_, [&](std::string const& line) { return line.starts_with(label); });
  };
  auto const directory_row   = has("Directory:");
  auto const permissions_row = has("Permissions:");
  auto const session_row     = has("Session:");
  auto const model_row       = has("Model:");
  auto       tab             = status_tab::unknown;
  if (session_row && !directory_row && !permissions_row && !model_row) {
    tab = status_tab::session;
  } else if (directory_row && permissions_row && !session_row) {
    tab = status_tab::configuration;
  } else if (model_row && !directory_row && !permissions_row && !session_row) {
    tab = status_tab::overview;
  }
  return status_modal{.tab_ = tab, .fields_ = std::move(fields)};
}

auto uuid_v7_time(std::string_view uuid) -> std::optional<std::chrono::system_clock::time_point> {
  // xxxxxxxx-xxxx-7xxx-yxxx-xxxxxxxxxxxx: the first 48 bits are Unix milliseconds.
  if (uuid.size() != 36U || uuid[8] != '-' || uuid[13] != '-' || uuid[18] != '-' || uuid[23] != '-' || uuid[14] != '7') {
    return std::nullopt;
  }
  auto millis = std::uint64_t{};
  for (auto const index : {0, 1, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12}) {
    auto const digit = hex_value(uuid[static_cast<std::size_t>(index)]);
    if (!digit) {
      return std::nullopt;
    }
    millis = (millis << 4U) | *digit;
  }
  for (auto const [index, digit] : std::views::enumerate(uuid)) {
    if (index != 8 && index != 13 && index != 18 && index != 23 && !hex_value(digit)) {
      return std::nullopt;
    }
  }
  return from_epoch_ms(static_cast<std::int64_t>(millis));
}

auto reconcile_send(std::string_view content, host::codex::session_index& sessions) -> std::expected<send_finding, std::string> {
  auto intent = read_input<intent_content>(content);
  if (!intent) {
    return std::unexpected(std::format("the intent record doesn't parse: {}", intent.error()));
  }
  if (intent->thread_id_.empty() || intent->intent_at_ms_ == 0) {
    return std::unexpected(std::string{"the intent record names no thread or time"});
  }
  auto follower = rollout_follower(sessions, intent->thread_id_);
  follower.poll();
  auto finding = send_finding{.outcome_ = codex::send_outcome::pending, .turn_id_ = std::nullopt, .rollout_ = follower.found()};
  if (!follower.found()) {
    return finding;
  }
  auto const since = std::chrono::time_point_cast<std::chrono::nanoseconds>(from_epoch_ms(intent->intent_at_ms_));
  auto const seen  = codex::observe_send(follower.records(), codex::timestamp{since.time_since_epoch()});
  finding.outcome_ = seen.outcome_;
  finding.turn_id_ = seen.turn_id_;
  return finding;
}

auto intent_json(std::string_view pane_id, std::string_view thread_id, std::string_view text,
                 std::chrono::system_clock::time_point at, std::optional<std::int64_t> deadline_ms) -> std::string {
  return write_result(intent_content{.pane_id_      = std::string(pane_id),
                                     .thread_id_    = std::string(thread_id),
                                     .text_sha256_  = sha256(text),
                                     .intent_at_ms_ = epoch_ms(at),
                                     .deadline_ms_  = deadline_ms});
}

} // namespace impulsor::driver
/// @endcond
