/**
 * @file
 * @brief Implements the activities' names and contracts, the watcher, and the pure parts: overlay texts, the
 * `/status` screen, UUIDv7 times and send reconciliation.
 * @see impulsor.activities
 */
module;

#include <glaze/json.hpp>

module impulsor.activities;

import :support;
import centurion.engine.activity;
import centurion.engine.crypto;
import centurion.engine.extension;
import centurion.engine.store;
import impulsor.backend;
import impulsor.digest;
import impulsor.host.codex;
import std;

/// @cond internal
namespace impulsor::activities {
namespace {

namespace codex = host::codex;

// The input schemas. Times are epoch milliseconds; durations are milliseconds.
constexpr auto launch_input = std::string_view{
    R"({"type":"object","additionalProperties":false,"required":["label","cwd","command"],"properties":{)"
    R"("label":{"type":"string","minLength":1},"cwd":{"type":"string","minLength":1},)"
    R"("command":{"type":"string","minLength":1},"agent":{"type":"string"},"server":{"type":"string"},)"
    R"("permissions":{"type":"string"},"ready_timeout_ms":{"type":"integer","minimum":1},"grade":{"type":"boolean"},)"
    R"("only_registered":{"type":"boolean"},"no_children":{"type":"boolean"},)"
    R"("plugins_disabled":{"type":"array","items":{"type":"string","minLength":1}},"settings":{"type":"object"}}})"};
constexpr auto send_input = std::string_view{
    R"({"type":"object","additionalProperties":false,"required":["pane_id","thread_id","text"],"properties":{)"
    R"("pane_id":{"type":"string","minLength":1},"thread_id":{"type":"string","minLength":1},)"
    R"("text":{"type":"string","minLength":1},"not_before_ms":{"type":"integer"},"deadline_ms":{"type":"integer"},)"
    R"("first":{"type":"boolean"},"host":{"type":"object","additionalProperties":false,"properties":{)"
    R"("source":{"type":"string"},"originator":{"type":"string"},"cli_version":{"type":"string"},)"
    R"("entrypoint":{"type":"string"}}},)"
    R"("isolation":{"type":"object","additionalProperties":false,"properties":{"absent":{"type":"array","items":{"type":"string"}}}},)"
    R"("claude":{"type":"object","additionalProperties":false,"required":["spool"],"properties":{"spool":{"type":"string"},"transcript":{"type":"string"}}},)"
    R"("confirm_timeout_ms":{"type":"integer","minimum":1},"queue":{"type":"boolean"}}})"};
constexpr auto await_turn_input = std::string_view{
    R"({"type":"object","additionalProperties":false,"required":["pane_id","thread_id","turn_id"],"properties":{)"
    R"("pane_id":{"type":"string","minLength":1},"thread_id":{"type":"string","minLength":1},)"
    R"("turn_id":{"type":"string","minLength":1},"scope":{"type":"array","items":{"type":"string"}},)"
    R"("watch_panes":{"type":"array","items":{"type":"string"}},)"
    R"("isolation":{"type":"object","additionalProperties":false,"properties":{"absent":{"type":"array","items":{"type":"string"}}}},)"
    R"("claude":{"type":"object","additionalProperties":false,"required":["spool"],"properties":{"spool":{"type":"string"},"transcript":{"type":"string"}}},)"
    R"("timeout_ms":{"type":"integer","minimum":1},"follow":{"type":"boolean"},"dispatch":{"type":"boolean"}}})"};
constexpr auto capture_input =
    std::string_view{R"({"type":"object","additionalProperties":false,"required":["pane_id"],"properties":{)"
                     R"("pane_id":{"type":"string","minLength":1},"lines":{"type":"integer","minimum":1}}})"};

constexpr auto decide_input =
    std::string_view{R"({"type":"object","additionalProperties":false,"required":["name","value"],"properties":{)"
                     R"("name":{"type":"string","minLength":1},"value":{"type":"boolean"},"detail":{}}})"};
constexpr auto stop_input =
    std::string_view{R"({"type":"object","additionalProperties":false,"required":["outcome","reason"],"properties":{)"
                     R"("outcome":{"enum":["blocked","driver_error","needs_session"]},"reason":{"type":"string"},"detail":{}}})"};

constexpr auto precondition_input = std::string_view{
    R"({"type":"object","additionalProperties":false,"required":["campaign","scenario","outcome"],"properties":{)"
    R"("campaign":{"type":"string"},"scenario":{"type":"string","minLength":1},"outcome":{"type":"string","minLength":1}}})"};
constexpr auto await_quiet_input =
    std::string_view{R"({"type":"object","additionalProperties":false,"required":["pane_id","thread_id"],"properties":{)"
                     R"("pane_id":{"type":"string","minLength":1},"thread_id":{"type":"string","minLength":1},)"
                     R"("scope":{"type":"array","items":{"type":"string"}},"timeout_ms":{"type":"integer","minimum":1},)"
                     R"("claude":{"type":"object","additionalProperties":false,"required":["spool"],"properties":{)"
                     R"("spool":{"type":"string"},"transcript":{"type":"string"}}}}})"};

constexpr auto fixture_input =
    std::string_view{R"({"type":"object","additionalProperties":false,"required":["action"],"properties":{)"
                     R"("action":{"enum":["restore","archive"]},"snapshot":{"type":"string","minLength":1},)"
                     R"("listing":{"type":"string","minLength":1},"to":{"type":"string","minLength":1}}})"};
constexpr auto host_config_input = std::string_view{
    R"({"type":"object","additionalProperties":false,"required":["host"],"properties":{)"
    R"("host":{"enum":["codex","claude"]},"restore":{"type":"boolean"},"trust":{"type":"boolean"},"plugin":{"type":"string","minLength":1},)"
    R"("enabled":{"type":"boolean"}}})"};
constexpr auto release_input = std::string_view{
    R"({"type":"object","additionalProperties":false,"properties":{"timeout_ms":{"type":"integer","minimum":1}}})"};

// Every result names its outcome; the members beyond that are each activity's own (docs/architecture.md 3.2).
constexpr auto any_result =
    std::string_view{R"({"type":"object","required":["outcome"],"properties":{"outcome":{"enum":["ok","blocked","missed_window",)"
                     R"("steered","driver_error","needs_session"]},"reason":{"type":"string"}}})"};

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

auto to_string(kind which) noexcept -> std::string_view {
  switch (which) {
  case kind::launch:
    return "launch";
  case kind::send:
    return "send";
  case kind::await_turn:
    return "await_turn";
  case kind::capture:
    return "capture";
  case kind::decide:
    return "decide";
  case kind::stop:
    return "stop";
  case kind::precondition:
    return "precondition";
  case kind::await_quiet:
    return "await_quiet";
  case kind::fixture:
    return "fixture";
  case kind::host_config:
    return "host_config";
  case kind::release:
    return "release";
  }
  return "unknown";
}

auto qualified_name(kind which) -> std::string {
  return std::format("{}.{}@{}", activity_namespace, to_string(which), contract_version);
}

auto input_schema(kind which) noexcept -> std::string_view {
  switch (which) {
  case kind::launch:
    return launch_input;
  case kind::send:
    return send_input;
  case kind::await_turn:
    return await_turn_input;
  case kind::capture:
    return capture_input;
  case kind::decide:
    return decide_input;
  case kind::stop:
    return stop_input;
  case kind::precondition:
    return precondition_input;
  case kind::await_quiet:
    return await_quiet_input;
  case kind::fixture:
    return fixture_input;
  case kind::host_config:
    return host_config_input;
  case kind::release:
    return release_input;
  }
  return {};
}

auto result_schema(kind /*which*/) noexcept -> std::string_view {
  return any_result;
}

auto descriptor(kind which) -> centurion::engine::extension::activity_descriptor {
  namespace store = centurion::engine::store;
  auto effect     = store::activity_effect::pure;
  auto needs      = std::vector<std::string>{std::string(terminal_capability)};
  switch (which) {
  case kind::launch:
    // Starting an agent twice would leave two chats: an ambiguous launch is never repeated.
    effect = store::activity_effect::at_most_once;
    break;
  case kind::send:
    // A send is settled from the host log, not resent (reconcile_send).
    effect = store::activity_effect::reconcilable;
    needs.emplace_back(host_capability);
    break;
  case kind::await_turn:
    // Observation only: repeating it reads the same host log.
    needs.emplace_back(host_capability);
    break;
  case kind::capture:
    break;
  case kind::decide:
  case kind::stop:
  case kind::precondition:
    // Bookkeeping in the history, and a read of impulsor's own records: nothing outside is touched.
    needs.clear();
    break;
  case kind::await_quiet:
    // Observation only, like await_turn.
    needs.emplace_back(host_capability);
    break;
  case kind::fixture:
    // A restore refuses an existing fixture, so an ambiguous one isn't repeated blindly either.
    effect = store::activity_effect::at_most_once;
    needs  = {std::string(machine_capability)};
    break;
  case kind::host_config:
    // Setting a value it already has changes nothing.
    effect = store::activity_effect::idempotent;
    needs  = {std::string(machine_capability)};
    break;
  case kind::release:
    // A closed workspace reads as closed, and a released campaign has nothing more to release.
    effect = store::activity_effect::idempotent;
    needs.emplace_back(machine_capability);
    break;
  }
  return centurion::engine::extension::activity_descriptor{
      .namespace_               = std::string(activity_namespace),
      .name_                    = std::string(to_string(which)),
      .contract_version_        = contract_version,
      .input_schema_digest_     = centurion::engine::crypto::sha256_hex(input_schema(which)),
      .result_schema_digest_    = centurion::engine::crypto::sha256_hex(result_schema(which)),
      .result_nullable_         = false,
      .effect_                  = effect,
      .required_capabilities_   = std::move(needs),
      .max_concurrent_attempts_ = 16,
  };
}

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

auto succeed(std::string result_json) -> centurion::engine::activity::execution_result {
  return centurion::engine::activity::execution_result{
      .status_        = centurion::engine::activity::execution_status::succeeded,
      .result_json_   = std::move(result_json),
      .error_class_   = {},
      .error_message_ = {},
      .error_json_    = std::nullopt,
      .retry_after_   = std::nullopt,
  };
}

auto invalid_input(std::string message) -> centurion::engine::activity::execution_result {
  auto const json = glz::write_json(message).value_or(std::string{R"("")"});
  return centurion::engine::activity::execution_result{
      .status_        = centurion::engine::activity::execution_status::failed,
      .result_json_   = std::nullopt,
      .error_class_   = "invalid_input",
      .error_message_ = message,
      .error_json_    = std::format(R"({{"code":"invalid_input","message":{},"retryable":false}})", json),
      .retry_after_   = std::nullopt,
  };
}

auto describe(backend::error const& failure) -> std::string {
  if (failure.code_.empty()) {
    return std::format("{}: {}", backend::to_string(failure.kind_), failure.message_);
  }
  return std::format("{} {}: {}", backend::to_string(failure.kind_), failure.code_, failure.message_);
}

watcher::watcher(backend::terminal& terminal, std::string pane, std::vector<std::string> also)
    : _terminal(&terminal), _pane(std::move(pane)), _also(std::move(also)) {
}

auto watcher::check() -> finding {
  auto found = finding{};
  auto panes = std::vector<std::string>{_pane};
  panes.insert(panes.end(), _also.begin(), _also.end());
  for (auto const& pane : panes) {
    auto const primary = pane == _pane;
    auto       state   = _terminal->agent(pane);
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
  return std::nullopt;
}

auto parse_status_screen(std::string_view text, std::string_view directory, std::string_view server, std::string_view permissions)
    -> status_screen {
  auto       result = status_screen{};
  auto const start  = text.rfind("OpenAI Codex");
  if (start == std::string_view::npos) {
    return result;
  }
  auto const block = text.substr(start);
  result.found_    = true;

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

} // namespace impulsor::activities
/// @endcond
