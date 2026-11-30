/**
 * @file
 * @brief Implements `prompter.await_turn`: wait for one turn, named by its ID, to end (R1), watching the chat and any
 * other panes in scope for an approval or a question (R16), then classify it (design 3.4).
 * @see prompter.activities
 */
module;

#include <glaze/json.hpp>

module prompter.activities;

import :support;
import prompter.backend;
import prompter.host.codex;
import std;

/// @cond internal
// The JSON shapes have module linkage, not internal: glaze can't reflect a type without linkage.
namespace prompter::activities {

struct await_isolation {
  std::vector<std::string> absent_;
};

struct await_input {
  std::string                    pane_id_;
  std::string                    thread_id_;
  std::string                    turn_id_;
  std::vector<std::string>       scope_;
  std::vector<std::string>       watch_panes_;
  std::optional<await_isolation> isolation_;
  std::optional<std::int64_t>    timeout_ms_;
};

struct call_record {
  std::string name_;
  std::string kind_;
  std::string call_id_;
  std::string timestamp_;
};

struct child_record {
  std::string                 thread_id_;
  std::string                 parent_;
  bool                        running_{};
  std::optional<std::int64_t> last_started_at_ms_;
};

struct descendant_record {
  std::string                                thread_id_;
  std::size_t                                depth_{};
  std::string                                parent_;
  std::optional<std::string>                 agent_path_;
  std::optional<bool>                        running_;
  std::optional<bool>                        opening_ready_;
  std::optional<std::map<std::string, bool>> found_;
};

struct await_result {
  std::string                    outcome_;
  std::optional<std::string>     reason_;
  std::string                    thread_id_;
  std::string                    turn_id_;
  std::optional<std::string>     started_at_;
  std::optional<std::int64_t>    started_at_ms_;
  std::optional<std::string>     ended_at_;
  std::optional<std::int64_t>    ended_at_ms_;
  std::optional<std::string>     end_type_;
  std::optional<std::string>     kind_;
  std::optional<std::string>     reply_;
  std::optional<std::string>     reply_sha256_;
  std::vector<call_record>       tool_calls_;
  std::vector<child_record>      subagents_;
  std::vector<descendant_record> descendants_;
  std::vector<std::string>       unsolicited_;
  std::optional<std::string>     final_status_;
  std::optional<blocked_info>    blocked_;
  std::optional<watch_record>    watch_;
  std::optional<std::string>     capture_;
};

} // namespace prompter::activities

template <>
struct glz::meta<prompter::activities::await_isolation>
    : prompter::activities::underscore_keys<prompter::activities::await_isolation> {};
template <>
struct glz::meta<prompter::activities::await_input> : prompter::activities::underscore_keys<prompter::activities::await_input> {};
template <>
struct glz::meta<prompter::activities::call_record> : prompter::activities::underscore_keys<prompter::activities::call_record> {};
template <>
struct glz::meta<prompter::activities::child_record> : prompter::activities::underscore_keys<prompter::activities::child_record> {
};
template <>
struct glz::meta<prompter::activities::descendant_record>
    : prompter::activities::underscore_keys<prompter::activities::descendant_record> {};
template <>
struct glz::meta<prompter::activities::await_result> : prompter::activities::underscore_keys<prompter::activities::await_result> {
};

namespace prompter::activities {
namespace {

namespace codex = host::codex;
using std::chrono::milliseconds;
using clock_point = std::chrono::system_clock::time_point;

class await_operation final : public operation {
  await_input      _input;
  services*        _services;
  bool             _started{};
  clock_point      _began;
  await_result     _result;
  watcher          _watcher;
  rollout_follower _rollout;

  [[nodiscard]] auto now() const -> clock_point {
    return _services->now_();
  }

  auto finish(outcome how, std::optional<std::string> reason = std::nullopt) -> step {
    _result.outcome_      = std::string(to_string(how));
    _result.reason_       = std::move(reason);
    _result.watch_        = _watcher.record();
    _result.final_status_ = _watcher.last_status();
    if (how != outcome::ok) {
      _result.capture_ = _watcher.last_screen();
    }
    return step{.done_ = succeed(write_result(_result)), .wait_ = {}};
  }

  auto classify(codex::turn const& finished, std::vector<codex::turn> const& turns) -> step {
    auto& sessions    = *_services->sessions_;
    _result.ended_at_ = finished.ended_;
    _result.end_type_ = finished.end_type_;
    _result.reply_    = finished.last_message_;
    if (finished.ended_time_) {
      _result.ended_at_ms_ = epoch_ms(*finished.ended_time_);
    }
    if (finished.last_message_) {
      _result.reply_sha256_ = sha256(*finished.last_message_);
    }
    for (auto const& call : finished.calls_) {
      _result.tool_calls_.push_back(
          call_record{.name_ = call.name_, .kind_ = call.kind_, .call_id_ = call.call_id_, .timestamp_ = call.timestamp_});
    }
    // Turns that started after this one, which nothing in this activity sent.
    for (auto const& other : turns) {
      if (other.turn_id_ != finished.turn_id_ && other.started_time_ && finished.started_time_ &&
          *other.started_time_ > *finished.started_time_) {
        _result.unsolicited_.push_back(other.turn_id_);
      }
    }
    // As of the turn's end, however late this round noticed it: a child that finished since doesn't change the kind.
    auto const [kind, children] =
        codex::classify_turn(sessions, _input.thread_id_, finished, _input.scope_, finished.ended_time_);
    _result.kind_ = std::string(codex::to_string(kind));
    for (auto const& child : children) {
      _result.subagents_.push_back(child_record{
          .thread_id_          = child.thread_id_,
          .parent_             = child.parent_,
          .running_            = child.running_,
          .last_started_at_ms_ = child.last_started_ ? std::optional{epoch_ms(*child.last_started_)} : std::nullopt,
      });
    }
    if (_input.isolation_ && !_input.isolation_->absent_.empty()) {
      // R21: every thread in scope, at any depth, is checked once its opening context is present.
      for (auto const& found : sessions.descendants(_input.thread_id_, _input.isolation_->absent_, finished.ended_time_)) {
        auto record = descendant_record{.thread_id_     = found.thread_id_,
                                        .depth_         = found.depth_,
                                        .parent_        = found.parent_,
                                        .agent_path_    = found.agent_path_,
                                        .running_       = found.running_,
                                        .opening_ready_ = std::nullopt,
                                        .found_         = std::nullopt};
        if (found.opening_) {
          record.opening_ready_ = found.opening_->ready_;
          record.found_         = found.opening_->found_;
        }
        _result.descendants_.push_back(std::move(record));
      }
      for (auto const& record : _result.descendants_) {
        for (auto const& [marker, present] : record.found_.value_or(std::map<std::string, bool>{})) {
          if (present) {
            return finish(outcome::needs_session, std::format("isolation: thread {} lists {}", record.thread_id_, marker));
          }
        }
      }
    }
    // An aborted turn is reported by its kind; the scenario decides what it means (design 3.5).
    return finish(outcome::ok);
  }

public:
  await_operation(await_input input, services& with)
      : _input(std::move(input)), _services(&with), _watcher(*with.terminal_, _input.pane_id_, _input.watch_panes_),
        _rollout(*with.sessions_, _input.thread_id_) {
    _result.thread_id_ = _input.thread_id_;
    _result.turn_id_   = _input.turn_id_;
  }

  auto advance() -> step override {
    auto const at = now();
    if (!_started) {
      _began   = at;
      _started = true;
    }
    _rollout.poll();
    auto const turns = codex::read_turns(_rollout.records());
    auto const found = std::ranges::find(turns, _input.turn_id_, &codex::turn::turn_id_);
    if (found != turns.end()) {
      _result.started_at_ = found->started_;
      if (found->started_time_) {
        _result.started_at_ms_ = epoch_ms(*found->started_time_);
      }
      // A question asked during this turn is pending until the turn ends (R3, host evidence).
      if (auto const asked = codex::find_question(_rollout.records(), found->started_time_); asked && found->running()) {
        _result.blocked_ = blocked_info{.pane_id_  = _input.pane_id_,
                                        .evidence_ = "host",
                                        .signal_   = "question",
                                        .matched_  = std::format("rollout line {}", asked->line_),
                                        .screen_   = std::nullopt};
        return finish(outcome::blocked, "the agent asked a question");
      }
    }
    auto const watched = _watcher.check();
    if (watched.error_) {
      return finish(outcome::driver_error, std::format("cannot watch the chat: {}", describe(*watched.error_)));
    }
    if (watched.blocked_) {
      _result.blocked_ = watched.blocked_;
      return finish(outcome::blocked, "an approval or question is showing");
    }
    if (found != turns.end() && !found->running()) {
      return classify(*found, turns);
    }
    auto const timeout = _input.timeout_ms_ ? milliseconds{*_input.timeout_ms_} : _services->timing_.turn_timeout_;
    if (at - _began >= timeout) {
      return finish(outcome::driver_error,
                    std::format("turn {} {} after {} s", _input.turn_id_, found == turns.end() ? "never appeared" : "didn't end",
                                std::chrono::duration_cast<std::chrono::seconds>(timeout).count()));
    }
    return step{.done_ = std::nullopt, .wait_ = _services->timing_.poll_};
  }
};

} // namespace

auto start_await_turn(request call, services& with) -> std::unique_ptr<operation> {
  auto input = read_input<await_input>(call.input_json_);
  if (!input) {
    return std::make_unique<refused>(std::format("prompter.await_turn input: {}", input.error()));
  }
  if (input->pane_id_.empty() || input->thread_id_.empty() || input->turn_id_.empty()) {
    return std::make_unique<refused>("prompter.await_turn input: pane_id, thread_id and turn_id are required");
  }
  return std::make_unique<await_operation>(std::move(*input), with);
}

} // namespace prompter::activities
/// @endcond
