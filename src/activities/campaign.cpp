/**
 * @file
 * @brief Implements `impulsor.precondition` (R22) and `impulsor.await_quiet` (R23): the activities that look past one
 * turn, at the campaign's earlier runs and at subagents (or, for Claude Code, background tasks) still working.
 * @see impulsor.activities
 */
module;

#include <glaze/json.hpp>

module impulsor.activities;

import :support;
import impulsor.backend;
import impulsor.host.claude;
import impulsor.host.codex;
import std;

/// @cond internal
// The JSON shapes have module linkage, not internal: glaze can't reflect a type without linkage.
namespace impulsor::activities {

struct precondition_input {
  std::string campaign_;
  std::string scenario_;
  std::string outcome_;
};

struct precondition_result {
  std::string                outcome_;
  std::optional<std::string> reason_{};
  std::string                scenario_;
  std::string                required_;
  std::optional<std::string> found_run_{};
  std::optional<std::string> found_outcome_{};
};

struct quiet_input {
  std::string                 pane_id_;
  std::string                 thread_id_;
  std::vector<std::string>    scope_;
  std::optional<std::int64_t> timeout_ms_{};
  std::optional<claude_files> claude_{}; ///< Present for a Claude Code chat: its hook spool and transcript.
};

struct quiet_child {
  std::string                 thread_id_;
  std::string                 parent_;
  std::optional<std::int64_t> last_started_at_ms_{};
};

struct quiet_result {
  std::string                  outcome_;
  std::optional<std::string>   reason_{};
  std::optional<std::int64_t>  quiet_at_ms_{};
  std::vector<quiet_child>     running_;
  std::uint64_t                children_seen_{};
  std::optional<std::uint64_t> background_tasks_{}; ///< Claude: the background tasks its latest stop reported running.
  std::optional<blocked_info>  blocked_{};
  std::optional<watch_record>  watch_{};
  std::optional<std::string>   capture_{};
};

} // namespace impulsor::activities

template <>
struct glz::meta<impulsor::activities::precondition_input>
    : impulsor::activities::underscore_keys<impulsor::activities::precondition_input> {};
template <>
struct glz::meta<impulsor::activities::precondition_result>
    : impulsor::activities::underscore_keys<impulsor::activities::precondition_result> {};
template <>
struct glz::meta<impulsor::activities::quiet_input> : impulsor::activities::underscore_keys<impulsor::activities::quiet_input> {};
template <>
struct glz::meta<impulsor::activities::quiet_child> : impulsor::activities::underscore_keys<impulsor::activities::quiet_child> {};
template <>
struct glz::meta<impulsor::activities::quiet_result> : impulsor::activities::underscore_keys<impulsor::activities::quiet_result> {
};

namespace impulsor::activities {
namespace {

namespace codex = host::codex;
using std::chrono::milliseconds;

class precondition_operation final : public operation {
  precondition_input _input;
  request            _call;
  services*          _services;

public:
  precondition_operation(precondition_input input, request call, services& with)
      : _input(std::move(input)), _call(std::move(call)), _services(&with) {
  }

  auto advance() -> step override {
    auto result = precondition_result{
        .outcome_ = std::string(to_string(outcome::ok)), .scenario_ = _input.scenario_, .required_ = _input.outcome_};
    auto const finish = [&](outcome how, std::string reason) {
      result.outcome_ = std::string(to_string(how));
      result.reason_  = std::move(reason);
      return step{.done_ = succeed(write_result(result)), .wait_ = {}};
    };
    if (!_services->latest_run_) {
      return finish(outcome::driver_error, "this process keeps no record of earlier runs");
    }
    auto const latest = _services->latest_run_(_input.campaign_, _input.scenario_, _call.run_id_);
    if (!latest) {
      return finish(outcome::driver_error, std::format("cannot read earlier runs: {}", latest.error()));
    }
    if (!latest->has_value()) {
      return finish(outcome::needs_session, std::format("no run of {} in campaign {}", _input.scenario_, _input.campaign_));
    }
    result.found_run_     = (**latest).run_id_;
    result.found_outcome_ = (**latest).outcome_;
    if (!(**latest).outcome_) {
      return finish(outcome::needs_session,
                    std::format("the latest run of {} ({}) hasn't ended", _input.scenario_, (**latest).run_id_));
    }
    if (*(**latest).outcome_ != _input.outcome_) {
      return finish(outcome::needs_session, std::format("the latest run of {} ({}) ended {}, not {}", _input.scenario_,
                                                        (**latest).run_id_, *(**latest).outcome_, _input.outcome_));
    }
    return step{.done_ = succeed(write_result(result)), .wait_ = {}};
  }
};

class quiet_operation final : public operation {
  quiet_input                           _input;
  services*                             _services;
  watcher                               _watcher;
  bool                                  _started{};
  std::chrono::system_clock::time_point _began;
  quiet_result                          _result;

  auto finish(outcome how, std::optional<std::string> reason = std::nullopt) -> step {
    _result.outcome_ = std::string(to_string(how));
    _result.reason_  = std::move(reason);
    _result.watch_   = _watcher.record();
    if (how != outcome::ok) {
      _result.capture_ = _watcher.last_screen();
    }
    return step{.done_ = succeed(write_result(_result)), .wait_ = {}};
  }

public:
  quiet_operation(quiet_input input, services& with)
      : _input(std::move(input)), _services(&with), _watcher(*with.terminal_, _input.pane_id_) {
  }

  auto advance() -> step override {
    auto const at = _services->now_();
    if (!_started) {
      _began   = at;
      _started = true;
    }
    auto const watched = _watcher.check();
    if (watched.error_) {
      return finish(outcome::driver_error, std::format("cannot watch the chat: {}", describe(*watched.error_)));
    }
    if (watched.blocked_) {
      _result.blocked_ = watched.blocked_;
      return finish(outcome::blocked, "an approval or question is showing");
    }
    auto children = codex::child_states(*_services->sessions_, _input.thread_id_);
    for (auto const& other : _input.scope_) {
      std::ranges::move(codex::child_states(*_services->sessions_, other), std::back_inserter(children));
    }
    _result.children_seen_ = children.size();
    _result.running_.clear();
    for (auto const& child : children) {
      if (child.running_) {
        _result.running_.push_back(quiet_child{
            .thread_id_          = child.thread_id_,
            .parent_             = child.parent_,
            .last_started_at_ms_ = child.last_started_ ? std::optional{epoch_ms(*child.last_started_)} : std::nullopt});
      }
    }
    if (_result.running_.empty()) {
      _result.quiet_at_ms_ = epoch_ms(at);
      return finish(outcome::ok);
    }
    auto const timeout = _input.timeout_ms_ ? milliseconds{*_input.timeout_ms_} : _services->timing_.turn_timeout_;
    if (at - _began >= timeout) {
      return finish(outcome::needs_session, std::format("{} subagent(s) still running after {} s", _result.running_.size(),
                                                        std::chrono::duration_cast<std::chrono::seconds>(timeout).count()));
    }
    return step{.done_ = std::nullopt, .wait_ = _services->timing_.poll_};
  }
};

// A Claude Code chat is quiet when no turn is running and its latest Stop or SubagentStop reports no background
// task still running (R23). Its hooks name no subagent until it stops, so the count is the evidence.
class claude_quiet_operation final : public operation {
  quiet_input                           _input;
  services*                             _services;
  watcher                               _watcher;
  host::claude::spool                   _spool;
  bool                                  _started{};
  std::chrono::system_clock::time_point _began;
  quiet_result                          _result;

  auto finish(outcome how, std::optional<std::string> reason = std::nullopt) -> step {
    _result.outcome_ = std::string(to_string(how));
    _result.reason_  = std::move(reason);
    _result.watch_   = _watcher.record();
    if (how != outcome::ok) {
      _result.capture_ = _watcher.last_screen();
    }
    return step{.done_ = succeed(write_result(_result)), .wait_ = {}};
  }

public:
  claude_quiet_operation(quiet_input input, services& with)
      : _input(std::move(input)), _services(&with), _watcher(*with.terminal_, _input.pane_id_), _spool(_input.claude_->spool_) {
  }

  auto advance() -> step override {
    auto const at = _services->now_();
    if (!_started) {
      _began   = at;
      _started = true;
    }
    _spool.poll();
    auto const state = host::claude::observe_hooks(_spool.events(), _input.thread_id_, host::claude::timestamp{});
    if (state.approval_pending_) {
      auto const& pending = *state.approval_pending_;
      _result.blocked_ =
          blocked_info{.pane_id_  = _input.pane_id_,
                       .evidence_ = "host",
                       .signal_   = pending.event_ == "PermissionRequest" ? "permission_request" : "permission_prompt",
                       .matched_  = pending.tool_name_.value_or(pending.event_),
                       .screen_   = std::nullopt};
      return finish(outcome::blocked, "Claude is waiting for a permission");
    }
    auto const watched = _watcher.check();
    if (watched.error_) {
      return finish(outcome::driver_error, std::format("cannot watch the chat: {}", describe(*watched.error_)));
    }
    if (watched.blocked_) {
      _result.blocked_ = watched.blocked_;
      return finish(outcome::blocked, "an approval or question is showing");
    }
    auto running = false;
    auto latest  = std::optional<host::claude::hook_event>{};
    // Every subagent that started and hasn't stopped, Claude Code's own included: the background tasks a stop
    // reports leave those out (seen live with 2.1.334).
    auto started = std::vector<host::claude::hook_event>{};
    auto last    = std::optional<host::claude::timestamp>{};
    for (auto const& event : _spool.events()) {
      if (event.session_id_ != _input.thread_id_) {
        continue;
      }
      last = event.received_at_;
      if (event.event_ == "UserPromptSubmit") {
        running = true;
      } else if (event.event_ == "Stop") {
        running = false;
        latest  = event;
      } else if (event.event_ == "SubagentStart") {
        started.push_back(event);
      } else if (event.event_ == "SubagentStop") {
        latest = event;
        std::erase_if(started, [&](host::claude::hook_event const& open) { return open.agent_id_ == event.agent_id_; });
      }
    }
    _result.children_seen_ = state.subagents_stopped_.size();
    _result.running_.clear();
    for (auto const& open : started) {
      _result.running_.push_back(
          quiet_child{.thread_id_ = open.agent_id_.value_or(""),
                      .parent_    = _input.thread_id_,
                      .last_started_at_ms_ =
                          std::chrono::duration_cast<std::chrono::milliseconds>(open.received_at_.time_since_epoch()).count()});
    }
    if (latest && !latest->background_tasks_) {
      return finish(outcome::driver_error, "this Claude Code's stop hooks don't report background tasks, so quiet is unknown");
    }
    _result.background_tasks_ = latest ? static_cast<std::uint64_t>(*latest->background_tasks_) : std::uint64_t{0};
    // Claude Code's own subagents fire no SubagentStart; their stops came up to 0.8 s after a turn's Stop (2.1.334).
    // So the hooks must also have been silent a moment.
    auto const settled = !last || std::chrono::duration_cast<milliseconds>(at.time_since_epoch()) -
                                          std::chrono::duration_cast<milliseconds>(last->time_since_epoch()) >=
                                      _services->timing_.quiet_settle_;
    if (!running && _result.background_tasks_.value_or(0) == 0 && _result.running_.empty() && settled) {
      _result.quiet_at_ms_ = epoch_ms(at);
      return finish(outcome::ok);
    }
    auto const timeout = _input.timeout_ms_ ? milliseconds{*_input.timeout_ms_} : _services->timing_.turn_timeout_;
    if (at - _began >= timeout) {
      return finish(outcome::needs_session,
                    running ? std::format("a turn is still running after {} s",
                                          std::chrono::duration_cast<std::chrono::seconds>(timeout).count())
                            : std::format("{} background task(s) still running after {} s", *_result.background_tasks_,
                                          std::chrono::duration_cast<std::chrono::seconds>(timeout).count()));
    }
    return step{.done_ = std::nullopt, .wait_ = _services->timing_.poll_};
  }
};

} // namespace

auto start_precondition(request call, services& with) -> std::unique_ptr<operation> {
  auto input = read_input<precondition_input>(call.input_json_);
  if (!input) {
    return std::make_unique<refused>(std::format("impulsor.precondition input: {}", input.error()));
  }
  if (input->scenario_.empty() || input->outcome_.empty()) {
    return std::make_unique<refused>("impulsor.precondition input: scenario and outcome are required");
  }
  return std::make_unique<precondition_operation>(std::move(*input), std::move(call), with);
}

auto start_await_quiet(request call, services& with) -> std::unique_ptr<operation> {
  auto input = read_input<quiet_input>(call.input_json_);
  if (!input) {
    return std::make_unique<refused>(std::format("impulsor.await_quiet input: {}", input.error()));
  }
  if (input->pane_id_.empty() || input->thread_id_.empty()) {
    return std::make_unique<refused>("impulsor.await_quiet input: pane_id and thread_id are required");
  }
  if (input->claude_) {
    return std::make_unique<claude_quiet_operation>(std::move(*input), with);
  }
  return std::make_unique<quiet_operation>(std::move(*input), with);
}

} // namespace impulsor::activities
/// @endcond
