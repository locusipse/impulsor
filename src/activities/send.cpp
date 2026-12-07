/**
 * @file
 * @brief Implements `impulsor.send`: wait for the window to open and the chat to be idle, send, and confirm the new
 * turn in the host log (R10, R11); on the first send, check host identity and the opening context (R12, R20, R21).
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

struct host_require {
  std::optional<std::string> source_;
  std::optional<std::string> originator_;
  std::optional<std::string> cli_version_;
  std::optional<std::string> entrypoint_; ///< Claude Code's `entrypoint`, `cli` for the interactive app.
};

struct isolation_rules {
  std::vector<std::string> absent_;
};

struct send_input {
  std::string                    pane_id_;
  std::string                    thread_id_;
  std::string                    text_;
  std::optional<std::int64_t>    not_before_ms_;
  std::optional<std::int64_t>    deadline_ms_;
  bool                           first_{};
  std::optional<host_require>    host_;
  std::optional<isolation_rules> isolation_;
  std::optional<std::int64_t>    confirm_timeout_ms_;
  std::optional<claude_files>    claude_{}; ///< Present for a Claude Code chat: its hook spool and transcript.
  /// Claude Code only: type the text even while the chat works. Claude queues it and hands it to the running turn,
  /// or submits it as a new turn when the running one ends first. The input box must still be showing (R7).
  bool queue_{};
};

struct window_record {
  std::int64_t not_before_ms_{};
  std::int64_t deadline_ms_{};
};

struct disagreement_record {
  std::string backend_; ///< What the backend said, such as `working`.
  std::string host_;    ///< What the host log said: `turn ended`.
};

struct identity_record {
  std::optional<std::string> source_;
  std::optional<std::string> originator_;
  std::optional<std::string> cli_version_;
  std::optional<std::string> entrypoint_;
  std::optional<std::string> cwd_;
  std::optional<std::string> created_;
  std::vector<std::string>   mismatched_;
};

struct opening_record {
  bool                        ready_{};
  bool                        skill_list_{};
  std::map<std::string, bool> found_;
};

struct send_result {
  std::string                        outcome_;
  std::optional<std::string>         reason_;
  std::string                        pane_id_;
  std::string                        thread_id_;
  window_record                      window_;
  std::optional<std::int64_t>        sent_at_ms_;
  std::optional<std::int64_t>        margin_ms_;
  std::optional<std::string>         turn_id_;
  std::optional<std::string>         host_started_at_;
  std::optional<std::int64_t>        host_started_at_ms_;
  std::vector<std::string>           unsolicited_;
  std::optional<disagreement_record> disagreement_;
  std::optional<identity_record>     identity_;
  std::optional<opening_record>      opening_;
  std::optional<std::string>         prompt_error_;
  std::optional<blocked_info>        blocked_;
  std::optional<watch_record>        watch_;
  std::optional<std::string>         capture_;
  /// A queued Claude send: `turn` when it opened a turn, `mid_turn` when Claude handed it to the running one.
  std::optional<std::string> delivery_;
};

} // namespace impulsor::activities

template <>
struct glz::meta<impulsor::activities::host_require> : impulsor::activities::underscore_keys<impulsor::activities::host_require> {
};
template <>
struct glz::meta<impulsor::activities::isolation_rules>
    : impulsor::activities::underscore_keys<impulsor::activities::isolation_rules> {};
template <>
struct glz::meta<impulsor::activities::send_input> : impulsor::activities::underscore_keys<impulsor::activities::send_input> {};
template <>
struct glz::meta<impulsor::activities::window_record>
    : impulsor::activities::underscore_keys<impulsor::activities::window_record> {};
template <>
struct glz::meta<impulsor::activities::disagreement_record>
    : impulsor::activities::underscore_keys<impulsor::activities::disagreement_record> {};
template <>
struct glz::meta<impulsor::activities::identity_record>
    : impulsor::activities::underscore_keys<impulsor::activities::identity_record> {};
template <>
struct glz::meta<impulsor::activities::opening_record>
    : impulsor::activities::underscore_keys<impulsor::activities::opening_record> {};
template <>
struct glz::meta<impulsor::activities::send_result> : impulsor::activities::underscore_keys<impulsor::activities::send_result> {};

namespace impulsor::activities {
namespace {

namespace codex = host::codex;
using std::chrono::milliseconds;
using clock_point = std::chrono::system_clock::time_point;

// Host times are written to the millisecond; a send's time is compared at the same precision, so a turn the host
// stamped in the millisecond of the send still counts as after it.
auto host_time(clock_point at) -> codex::timestamp {
  return codex::timestamp{std::chrono::floor<milliseconds>(at.time_since_epoch())};
}

class send_operation final : public operation {
  enum class phase : std::uint8_t { open_wait, idle_wait, confirm, opening };

  send_input       _input;
  services*        _services;
  evidence_hooks   _hooks;
  phase            _phase{phase::open_wait};
  bool             _started{};
  clock_point      _began;
  clock_point      _not_before;
  clock_point      _deadline;
  clock_point      _sent_at;
  send_result      _result;
  watcher          _watcher;
  rollout_follower _rollout;

  [[nodiscard]] auto now() const -> clock_point {
    return _services->now_();
  }

  auto finish(outcome how, std::optional<std::string> reason = std::nullopt) -> step {
    _result.outcome_ = std::string(to_string(how));
    _result.reason_  = std::move(reason);
    _result.watch_   = _watcher.record();
    if (how != outcome::ok) {
      _result.capture_ = _watcher.last_screen();
    }
    auto json = write_result(_result);
    // After the intent, the outcome is evidence too: it settles the send without the host log.
    if (_result.sent_at_ms_ && _hooks.outcome_) {
      if (auto const recorded = _hooks.outcome_(json); !recorded) {
        _result.reason_ = std::format("{}{}cannot record the outcome: {}", _result.reason_.value_or(""),
                                      _result.reason_ ? "; " : "", recorded.error());
        json            = write_result(_result);
      }
    }
    return step{.done_ = succeed(std::move(json)), .wait_ = {}};
  }

  auto wait(milliseconds delay) -> step {
    return step{.done_ = std::nullopt, .wait_ = std::max(delay, milliseconds{0})};
  }

  // A host question record raises `blocked` with host evidence (R3).
  auto host_question(std::optional<clock_point> since) -> std::optional<step> {
    auto const asked =
        codex::find_question(_rollout.records(), since ? std::optional{host_time(*since)} : std::optional<codex::timestamp>{});
    if (!asked) {
      return std::nullopt;
    }
    _result.blocked_ = blocked_info{.pane_id_  = _input.pane_id_,
                                    .evidence_ = "host",
                                    .signal_   = "question",
                                    .matched_  = std::format("rollout line {}", asked->line_),
                                    .screen_   = std::nullopt};
    return finish(outcome::blocked, "the agent asked a question");
  }

  auto watch() -> std::pair<std::optional<step>, std::optional<backend::agent_state>> {
    auto const found = _watcher.check();
    if (found.error_) {
      return {finish(outcome::driver_error, std::format("cannot watch the chat: {}", describe(*found.error_))), std::nullopt};
    }
    if (found.blocked_) {
      _result.blocked_ = found.blocked_;
      return {finish(outcome::blocked, "an approval or question is showing; nothing was sent after it"), std::nullopt};
    }
    return {std::nullopt, found.state_};
  }

  auto open_wait() -> step {
    auto const at = now();
    if (at >= _not_before) {
      _phase = phase::idle_wait;
      return idle_wait();
    }
    if (auto [stop, state] = watch(); stop) {
      return std::move(*stop);
    }
    return wait(std::min(_services->timing_.poll_, std::chrono::ceil<milliseconds>(_not_before - at)));
  }

  // R11: send only inside the window, once the chat is idle. `done` counts as idle; when the host log shows the last
  // turn ended while the backend still says `working`, the host wins and the disagreement is recorded.
  auto idle_wait() -> step {
    _rollout.poll();
    auto const turns     = codex::read_turns(_rollout.records());
    auto const host_idle = !turns.empty() && !turns.back().running();
    // A question asked in the turn still running, or since this send began, is pending.
    auto since = _began;
    if (!turns.empty() && turns.back().running() && turns.back().started_time_) {
      since = std::min(since, std::chrono::time_point_cast<clock_point::duration>(*turns.back().started_time_));
    }
    if (auto stop = host_question(since); stop) {
      return std::move(*stop);
    }
    auto [stop, state] = watch();
    if (stop) {
      return std::move(*stop);
    }
    auto const ready = backend::ready(state->status_) || host_idle;
    auto const at    = now();
    if (at > _deadline) {
      return finish(outcome::missed_window,
                    std::format("the chat was {} when the window closed", backend::to_string(state->status_)));
    }
    if (!ready) {
      return wait(std::min(_services->timing_.poll_, std::chrono::ceil<milliseconds>(_deadline - at) + milliseconds{1}));
    }
    if (!backend::ready(state->status_)) {
      _result.disagreement_ =
          disagreement_record{.backend_ = std::string(backend::to_string(state->status_)), .host_ = "turn ended"};
    }
    return send(at);
  }

  auto send(clock_point at) -> step {
    if (_hooks.intent_) {
      if (auto const recorded =
              _hooks.intent_(intent_json(_input.pane_id_, _input.thread_id_, _input.text_, at, _input.deadline_ms_));
          !recorded) {
        return finish(outcome::driver_error, std::format("cannot record the intent, so nothing was sent: {}", recorded.error()));
      }
    }
    _sent_at            = at;
    _result.sent_at_ms_ = epoch_ms(at);
    _result.margin_ms_  = epoch_ms(_deadline) - epoch_ms(at);
    if (auto const sent = _services->terminal_->prompt(_input.pane_id_, _input.text_); !sent) {
      if (sent.error().kind_ != backend::error_kind::unreachable) {
        // Refused outright: nothing reached the chat.
        return finish(outcome::driver_error, std::format("the backend refused the prompt: {}", describe(sent.error())));
      }
      // Unreachable mid-call: it may have arrived. The host log decides.
      _result.prompt_error_ = describe(sent.error());
    }
    _phase = phase::confirm;
    return wait(_services->timing_.poll_);
  }

  // R10: a send counts only when the host shows the new turn it opened.
  auto confirm() -> step {
    _rollout.poll();
    auto const seen = codex::observe_send(_rollout.records(), host_time(_sent_at));
    if (seen.outcome_ == codex::send_outcome::steered) {
      return finish(outcome::steered, "the message was folded into a running turn and opened none");
    }
    if (seen.outcome_ == codex::send_outcome::opened) {
      _result.turn_id_     = seen.turn_id_;
      _result.unsolicited_ = seen.unsolicited_;
      if (seen.started_) {
        _result.host_started_at_ms_ = epoch_ms(*seen.started_);
      }
      for (auto const& entry : _rollout.records()) {
        if (entry.type_ == "event_msg" && entry.payload_type_ == "task_started" && entry.turn_id_ == seen.turn_id_) {
          _result.host_started_at_ = entry.timestamp_;
          break;
        }
      }
      if (auto stop = host_question(_sent_at); stop) {
        return std::move(*stop);
      }
      return _input.first_ ? check_identity() : finish(outcome::ok);
    }
    if (auto [stop, state] = watch(); stop) {
      return std::move(*stop);
    }
    auto const timeout =
        _input.confirm_timeout_ms_ ? milliseconds{*_input.confirm_timeout_ms_} : _services->timing_.confirm_timeout_;
    if (now() - _sent_at >= timeout) {
      return finish(outcome::driver_error, std::format("no new turn {} s after sending",
                                                       std::chrono::duration_cast<std::chrono::seconds>(timeout).count()));
    }
    return wait(_services->timing_.poll_);
  }

  // R12: rollout line 1, written at the first turn, against `host.require`.
  auto check_identity() -> step {
    auto const surface = codex::read_surface(_rollout.records());
    auto       record  = identity_record{};
    if (surface) {
      record.source_      = surface->source_;
      record.originator_  = surface->originator_;
      record.cli_version_ = surface->cli_version_;
      record.cwd_         = surface->cwd_;
      record.created_     = surface->created_;
    }
    if (_input.host_) {
      auto const check = [&](std::optional<std::string> const& wanted, std::optional<std::string> const& got,
                             std::string_view name) {
        if (wanted && wanted != got) {
          record.mismatched_.emplace_back(name);
        }
      };
      check(_input.host_->source_, record.source_, "source");
      check(_input.host_->originator_, record.originator_, "originator");
      check(_input.host_->cli_version_, record.cli_version_, "cli_version");
      check(_input.host_->entrypoint_, record.entrypoint_, "entrypoint");
    }
    auto const mismatched = record.mismatched_;
    _result.identity_     = std::move(record);
    if (!mismatched.empty()) {
      auto names = std::string{};
      for (auto const& name : mismatched) {
        names += names.empty() ? "" : ", ";
        names += name;
      }
      return finish(outcome::needs_session, std::format("host identity mismatch: {}", names));
    }
    if (_input.isolation_ && !_input.isolation_->absent_.empty()) {
      _phase = phase::opening;
      return opening();
    }
    return finish(outcome::ok);
  }

  // R20, R21: the opening context, once present, lists none of the markers that must be absent.
  auto opening() -> step {
    _rollout.poll();
    auto const context = codex::read_opening_context(_rollout.records(), _input.isolation_->absent_);
    _result.opening_   = opening_record{.ready_ = context.ready_, .skill_list_ = context.skill_list_, .found_ = context.found_};
    if (!context.ready_) {
      if (now() - _sent_at >= _services->timing_.opening_timeout_) {
        return finish(outcome::driver_error, "the opening context never appeared, so isolation is unknown");
      }
      return wait(_services->timing_.poll_);
    }
    for (auto const& [marker, present] : context.found_) {
      if (present) {
        return finish(outcome::needs_session, std::format("isolation: the opening context lists {}", marker));
      }
    }
    return finish(outcome::ok);
  }

public:
  send_operation(send_input input, services& with, evidence_hooks hooks)
      : _input(std::move(input)), _services(&with), _hooks(std::move(hooks)), _watcher(*with.terminal_, _input.pane_id_),
        _rollout(*with.sessions_, _input.thread_id_) {
    _result.pane_id_   = _input.pane_id_;
    _result.thread_id_ = _input.thread_id_;
  }

  auto advance() -> step override {
    if (!_started) {
      auto const at = now();
      _began        = at;
      _not_before   = _input.not_before_ms_ ? from_epoch_ms(*_input.not_before_ms_) : at;
      _deadline =
          _input.deadline_ms_ ? from_epoch_ms(*_input.deadline_ms_) : std::max(at, _not_before) + _services->timing_.idle_window_;
      _result.window_ = window_record{.not_before_ms_ = epoch_ms(_not_before), .deadline_ms_ = epoch_ms(_deadline)};
      _started        = true;
      if (_deadline < _not_before) {
        return step{.done_ = invalid_input("impulsor.send input: the deadline is before not_before"), .wait_ = {}};
      }
    }
    switch (_phase) {
    case phase::open_wait:
      return open_wait();
    case phase::idle_wait:
      return idle_wait();
    case phase::confirm:
      return confirm();
    case phase::opening:
      return opening();
    }
    return finish(outcome::driver_error, "unreachable send phase");
  }
};

// A send to a Claude Code chat (architecture 3.4): the same window and idle rules as Codex's, with the hooks as the host's
// record. A PermissionRequest (or a permission_prompt notification) is the host's own approval signal; a
// UserPromptSubmit carrying this text's digest confirms the turn the send opened.
class claude_send_operation final : public operation {
  enum class phase : std::uint8_t { open_wait, idle_wait, confirm, identity, opening };

  send_input                          _input;
  services*                           _services;
  evidence_hooks                      _hooks;
  phase                               _phase{phase::open_wait};
  bool                                _started{};
  clock_point                         _began;
  clock_point                         _not_before;
  clock_point                         _deadline;
  clock_point                         _sent_at;
  send_result                         _result;
  watcher                             _watcher;
  host::claude::spool                 _spool;
  std::string                         _text_sha256;
  std::optional<backend::agent_state> _status;
  std::optional<std::string>          _submit_cwd;
  bool                                _typed_while_working{};

  [[nodiscard]] auto now() const -> clock_point {
    return _services->now_();
  }

  static auto at_ms(clock_point at) -> host::claude::timestamp {
    return std::chrono::time_point_cast<std::chrono::milliseconds>(at);
  }

  auto finish(outcome how, std::optional<std::string> reason = std::nullopt) -> step {
    _result.outcome_ = std::string(to_string(how));
    _result.reason_  = std::move(reason);
    _result.watch_   = _watcher.record();
    if (how != outcome::ok) {
      _result.capture_ = _watcher.last_screen();
    }
    auto json = write_result(_result);
    if (_result.sent_at_ms_ && _hooks.outcome_) {
      if (auto const recorded = _hooks.outcome_(json); !recorded) {
        _result.reason_ = std::format("{}{}cannot record the outcome: {}", _result.reason_.value_or(""),
                                      _result.reason_ ? "; " : "", recorded.error());
        json            = write_result(_result);
      }
    }
    return step{.done_ = succeed(std::move(json)), .wait_ = {}};
  }

  auto wait(milliseconds delay) -> step {
    return step{.done_ = std::nullopt, .wait_ = std::max(delay, milliseconds{0})};
  }

  // The host's approval signal, then the screen's, before anything is typed (R3, R7).
  auto blocked(clock_point since) -> std::optional<step> {
    _spool.poll();
    auto const state = host::claude::observe_hooks(_spool.events(), _input.thread_id_, at_ms(since));
    if (state.approval_pending_) {
      auto const& pending = *state.approval_pending_;
      _result.blocked_ =
          blocked_info{.pane_id_  = _input.pane_id_,
                       .evidence_ = "host",
                       .signal_   = pending.event_ == "PermissionRequest" ? "permission_request" : "permission_prompt",
                       .matched_  = pending.tool_name_.value_or(pending.event_),
                       .screen_   = std::nullopt};
      return finish(outcome::blocked, "Claude is waiting for a permission; nothing was sent after it");
    }
    auto const found = _watcher.check();
    if (found.error_) {
      return finish(outcome::driver_error, std::format("cannot watch the chat: {}", describe(*found.error_)));
    }
    if (found.blocked_) {
      _result.blocked_ = found.blocked_;
      return finish(outcome::blocked, "an approval or question is showing; nothing was sent after it");
    }
    _status = found.state_;
    return std::nullopt;
  }

  // The session's last submit or stop: idle when it was a stop.
  [[nodiscard]] auto host_idle() const -> bool {
    auto idle = false;
    for (auto const& event : _spool.events()) {
      if (event.session_id_ != _input.thread_id_) {
        continue;
      }
      if (event.event_ == "Stop") {
        idle = true;
      } else if (event.event_ == "UserPromptSubmit") {
        idle = false;
      }
    }
    return idle;
  }

  auto advance_open() -> step {
    auto const at = now();
    if (at >= _not_before) {
      _phase = phase::idle_wait;
      return advance_idle();
    }
    if (auto stop = blocked(_began)) {
      return std::move(*stop);
    }
    return wait(std::min(_services->timing_.poll_, std::chrono::ceil<milliseconds>(_not_before - at)));
  }

  auto advance_idle() -> step {
    if (auto stop = blocked(_began)) {
      return std::move(*stop);
    }
    auto const backend_ready = _status && backend::ready(_status->status_);
    auto const idle          = host_idle();
    // A queued send types into a working chat too; its input box is still required below.
    auto const ready = backend_ready || idle || _input.queue_;
    // Typed text reaches Claude only through its input box: a dialog of Claude Code's own can replace the box while
    // the chat is idle, and keys typed into it would answer it (R7).
    auto const screen = _watcher.last_screen();
    auto const box    = screen && host::claude::input_box_showing(*screen);
    auto const at     = now();
    if (at > _deadline) {
      if (ready && !box) {
        _result.blocked_ = blocked_info{
            .pane_id_ = _input.pane_id_, .evidence_ = "screen", .signal_ = "dialog", .matched_ = std::nullopt, .screen_ = screen};
        return finish(outcome::blocked, "Claude Code is showing something other than its input box; nothing was typed");
      }
      return finish(outcome::missed_window,
                    std::format("the chat was {} when the window closed",
                                _status ? backend::to_string(_status->status_) : std::string_view{"unknown"}));
    }
    if (!ready || !box) {
      return wait(std::min(_services->timing_.poll_, std::chrono::ceil<milliseconds>(_deadline - at) + milliseconds{1}));
    }
    _typed_while_working = !backend_ready && !idle;
    if (!backend_ready && _status && idle) {
      _result.disagreement_ =
          disagreement_record{.backend_ = std::string(backend::to_string(_status->status_)), .host_ = "turn ended"};
    }
    if (_hooks.intent_) {
      if (auto const recorded =
              _hooks.intent_(intent_json(_input.pane_id_, _input.thread_id_, _input.text_, at, _input.deadline_ms_));
          !recorded) {
        return finish(outcome::driver_error, std::format("cannot record the intent, so nothing was sent: {}", recorded.error()));
      }
    }
    _sent_at            = at;
    _result.sent_at_ms_ = epoch_ms(at);
    _result.margin_ms_  = epoch_ms(_deadline) - epoch_ms(at);
    if (auto const sent = _services->terminal_->prompt(_input.pane_id_, _input.text_); !sent) {
      if (sent.error().kind_ != backend::error_kind::unreachable) {
        return finish(outcome::driver_error, std::format("the backend refused the prompt: {}", describe(sent.error())));
      }
      _result.prompt_error_ = describe(sent.error());
    }
    _phase = phase::confirm;
    return wait(_services->timing_.poll_);
  }

  // R10: the send counts once Claude's UserPromptSubmit carries this text.
  auto advance_confirm() -> step {
    _spool.poll();
    auto const state = host::claude::observe_hooks(_spool.events(), _input.thread_id_, at_ms(_sent_at));
    if (state.prompt_submitted_) {
      auto const& submit = *state.prompt_submitted_;
      if (submit.prompt_sha256_ && *submit.prompt_sha256_ != _text_sha256) {
        return finish(outcome::driver_error, "Claude received a different prompt than the one sent");
      }
      _result.turn_id_ = claude_turn_id(submit);
      _result.host_started_at_ms_ =
          std::chrono::duration_cast<std::chrono::milliseconds>(submit.received_at_.time_since_epoch()).count();
      _result.host_started_at_ = std::format("{:%Y-%m-%dT%H:%M:%S}Z", submit.received_at_);
      if (_input.queue_) {
        _result.delivery_ = _typed_while_working && !stopped_before(submit.received_at_) ? "mid_turn" : "turn";
      }
      if (_input.first_) {
        _submit_cwd = submit.cwd_;
        _phase      = phase::identity;
        return identity();
      }
      return finish(outcome::ok);
    }
    // Handed to the running turn: the transcript records it, and no UserPromptSubmit need follow.
    if (_input.queue_ && _typed_while_working && !_input.first_) {
      if (auto const queued = queued_record()) {
        _result.delivery_ = "mid_turn";
        if (queued->time_) {
          _result.host_started_at_ms_ =
              std::chrono::duration_cast<std::chrono::milliseconds>(queued->time_->time_since_epoch()).count();
          _result.host_started_at_ = std::format("{:%Y-%m-%dT%H:%M:%S}Z", *queued->time_);
        }
        return finish(outcome::ok);
      }
    }
    if (auto stop = blocked(_sent_at)) {
      return std::move(*stop);
    }
    auto const timeout =
        _input.confirm_timeout_ms_ ? milliseconds{*_input.confirm_timeout_ms_} : _services->timing_.confirm_timeout_;
    if (now() - _sent_at >= timeout) {
      return finish(outcome::driver_error, std::format("no UserPromptSubmit {} s after sending",
                                                       std::chrono::duration_cast<std::chrono::seconds>(timeout).count()));
    }
    return wait(_services->timing_.poll_);
  }

  // Whether the session stopped between the send and @p until: a queued text then opened a turn of its own.
  [[nodiscard]] auto stopped_before(host::claude::timestamp until) const -> bool {
    return std::ranges::any_of(_spool.events(), [&](host::claude::hook_event const& event) {
      return event.session_id_ == _input.thread_id_ && event.event_ == "Stop" && event.received_at_ >= at_ms(_sent_at) &&
             event.received_at_ < until;
    });
  }

  // The transcript's record of this text handed to the running turn, written at or after the send.
  [[nodiscard]] auto queued_record() const -> std::optional<host::claude::transcript_record> {
    if (!_input.claude_->transcript_) {
      return std::nullopt;
    }
    auto tail = host::claude::line_tail(*_input.claude_->transcript_);
    tail.poll();
    auto const trim = [](std::string_view text) {
      auto const first = text.find_first_not_of(" \t\r\n");
      auto const last  = text.find_last_not_of(" \t\r\n");
      return first == std::string_view::npos ? std::string_view{} : text.substr(first, last - first + 1);
    };
    for (auto const [index, line] : std::views::enumerate(tail.lines())) {
      auto record = host::claude::parse_transcript_line(line, static_cast<std::size_t>(index) + 1);
      if (record && record->queued_prompt_ && !record->sidechain_ && record->time_ &&
          *record->time_ >= at_ms(_sent_at) - std::chrono::seconds{1} && trim(*record->queued_prompt_) == trim(_input.text_)) {
        return record;
      }
    }
    return std::nullopt;
  }

  // The transcript so far, as an opening context; nothing without a transcript.
  [[nodiscard]] auto transcript_context() const -> std::optional<host::claude::opening_context> {
    if (!_input.claude_->transcript_) {
      return std::nullopt;
    }
    auto tail = host::claude::line_tail(*_input.claude_->transcript_);
    tail.poll();
    auto const markers = _input.isolation_ ? _input.isolation_->absent_ : std::vector<std::string>{};
    return host::claude::read_opening_context(tail.lines(), markers);
  }

  [[nodiscard]] auto timed_out() const -> bool {
    return now() - _sent_at >= _services->timing_.opening_timeout_;
  }

  // R12: Claude Code writes its version and entrypoint on every transcript record; the first one is checked against
  // `host.require` (`cli_version`, `entrypoint`; `source` is `claude`).
  auto identity() -> step {
    auto const asks_identity    = _input.host_ && (_input.host_->source_ || _input.host_->originator_ ||
                                                   _input.host_->cli_version_ || _input.host_->entrypoint_);
    auto const needs_transcript = asks_identity || (_input.isolation_ && !_input.isolation_->absent_.empty());
    auto const context          = transcript_context();
    if (!context) {
      if (needs_transcript) {
        return finish(outcome::driver_error, "the chat has no transcript, so its identity and opening context are unknown");
      }
      _result.identity_ = identity_record{.source_      = "claude",
                                          .originator_  = std::nullopt,
                                          .cli_version_ = std::nullopt,
                                          .entrypoint_  = std::nullopt,
                                          .cwd_         = _submit_cwd,
                                          .created_     = std::nullopt,
                                          .mismatched_  = {}};
      return finish(outcome::ok);
    }
    if (!context->version_) {
      if (timed_out()) {
        return finish(outcome::driver_error, "no transcript record carries Claude Code's version");
      }
      return wait(_services->timing_.poll_);
    }
    auto record = identity_record{.source_      = "claude",
                                  .originator_  = std::nullopt,
                                  .cli_version_ = context->version_,
                                  .entrypoint_  = context->entrypoint_,
                                  .cwd_         = _submit_cwd,
                                  .created_     = std::nullopt,
                                  .mismatched_  = {}};
    if (_input.host_) {
      auto const check = [&](std::optional<std::string> const& wanted, std::optional<std::string> const& got,
                             std::string_view name) {
        if (wanted && wanted != got) {
          record.mismatched_.emplace_back(name);
        }
      };
      check(_input.host_->source_, record.source_, "source");
      check(_input.host_->originator_, record.originator_, "originator");
      check(_input.host_->cli_version_, record.cli_version_, "cli_version");
      check(_input.host_->entrypoint_, record.entrypoint_, "entrypoint");
    }
    auto const mismatched = record.mismatched_;
    _result.identity_     = std::move(record);
    if (!mismatched.empty()) {
      auto names = std::string{};
      for (auto const& name : mismatched) {
        names += names.empty() ? "" : ", ";
        names += name;
      }
      return finish(outcome::needs_session, std::format("host identity mismatch: {}", names));
    }
    if (_input.isolation_ && !_input.isolation_->absent_.empty()) {
      _phase = phase::opening;
      return opening();
    }
    return finish(outcome::ok);
  }

  // R20, R21: once Claude has answered the first prompt, nothing before that answer lists a forbidden marker.
  auto opening() -> step {
    auto const context = transcript_context();
    if (!context) {
      return finish(outcome::driver_error, "the chat has no transcript, so isolation is unknown");
    }
    _result.opening_ = opening_record{.ready_ = context->ready_, .skill_list_ = context->skill_list_, .found_ = context->found_};
    if (!context->ready_) {
      if (timed_out()) {
        return finish(outcome::driver_error, "Claude hasn't answered the first prompt, so isolation is unknown");
      }
      return wait(_services->timing_.poll_);
    }
    for (auto const& [marker, present] : context->found_) {
      if (present) {
        return finish(outcome::needs_session, std::format("isolation: the opening context lists {}", marker));
      }
    }
    return finish(outcome::ok);
  }

public:
  claude_send_operation(send_input input, services& with, evidence_hooks hooks)
      : _input(std::move(input)), _services(&with), _hooks(std::move(hooks)), _watcher(*with.terminal_, _input.pane_id_),
        _spool(_input.claude_->spool_), _text_sha256(sha256(_input.text_)) {
    _result.pane_id_   = _input.pane_id_;
    _result.thread_id_ = _input.thread_id_;
  }

  auto advance() -> step override {
    if (!_started) {
      auto const at = now();
      _began        = at;
      _not_before   = _input.not_before_ms_ ? from_epoch_ms(*_input.not_before_ms_) : at;
      _deadline =
          _input.deadline_ms_ ? from_epoch_ms(*_input.deadline_ms_) : std::max(at, _not_before) + _services->timing_.idle_window_;
      _result.window_ = window_record{.not_before_ms_ = epoch_ms(_not_before), .deadline_ms_ = epoch_ms(_deadline)};
      _started        = true;
      if (_deadline < _not_before) {
        return step{.done_ = invalid_input("impulsor.send input: the deadline is before not_before"), .wait_ = {}};
      }
    }
    switch (_phase) {
    case phase::open_wait:
      return advance_open();
    case phase::idle_wait:
      return advance_idle();
    case phase::confirm:
      return advance_confirm();
    case phase::identity:
      return identity();
    case phase::opening:
      return opening();
    }
    return finish(outcome::driver_error, "unreachable send phase");
  }
};

} // namespace

auto start_send(request call, services& with, evidence_hooks hooks) -> std::unique_ptr<operation> {
  auto input = read_input<send_input>(call.input_json_);
  if (!input) {
    return std::make_unique<refused>(std::format("impulsor.send input: {}", input.error()));
  }
  if (input->pane_id_.empty() || input->thread_id_.empty() || input->text_.empty()) {
    return std::make_unique<refused>("impulsor.send input: pane_id, thread_id and text are required");
  }
  if (input->queue_ && !input->claude_) {
    return std::make_unique<refused>("impulsor.send input: queue is for Claude Code chats");
  }
  if (input->claude_) {
    return std::make_unique<claude_send_operation>(std::move(*input), with, std::move(hooks));
  }
  return std::make_unique<send_operation>(std::move(*input), with, std::move(hooks));
}

} // namespace impulsor::activities
/// @endcond
