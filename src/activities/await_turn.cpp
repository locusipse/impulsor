/**
 * @file
 * @brief Implements `impulsor.await_turn`: wait for one turn, named by its ID, to end (R1), watching the chat and any
 * other panes in scope for an approval or a question (R16), then classify it (architecture 3.4).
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
  std::optional<claude_files>    claude_{};   ///< Present for a Claude Code chat: its hook spool and transcript.
  std::optional<bool>            follow_{};   ///< Claude: false ends at the turn's own first Stop, agents still running.
  std::optional<bool>            dispatch_{}; ///< Claude: true ends once the turn starts an agent, the turn still running.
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
  std::vector<std::string>       continued_by_;       // Claude: background tasks whose notification turns continued it.
  std::vector<std::string>       internal_subagents_; // Claude: its own subagents (no type), kept out of subagents.
  std::vector<std::string>       efforts_;            // Claude: each distinct effort its Stops reported, in order.
  std::vector<std::string>       skills_;             // Claude: the folder each skill loaded during it was read from.
  std::vector<std::string>       pending_;            // Claude: background agents it started, not yet delivered.
  std::optional<std::string>     final_status_;
  std::optional<blocked_info>    blocked_;
  std::optional<watch_record>    watch_;
  std::optional<std::string>     capture_;
};

} // namespace impulsor::activities

template <>
struct glz::meta<impulsor::activities::await_isolation>
    : impulsor::activities::underscore_keys<impulsor::activities::await_isolation> {};
template <>
struct glz::meta<impulsor::activities::await_input> : impulsor::activities::underscore_keys<impulsor::activities::await_input> {};
template <>
struct glz::meta<impulsor::activities::call_record> : impulsor::activities::underscore_keys<impulsor::activities::call_record> {};
template <>
struct glz::meta<impulsor::activities::child_record> : impulsor::activities::underscore_keys<impulsor::activities::child_record> {
};
template <>
struct glz::meta<impulsor::activities::descendant_record>
    : impulsor::activities::underscore_keys<impulsor::activities::descendant_record> {};
template <>
struct glz::meta<impulsor::activities::await_result> : impulsor::activities::underscore_keys<impulsor::activities::await_result> {
};

namespace impulsor::activities {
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
    // An aborted turn is reported by its kind; the scenario decides what it means (architecture 3.5).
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

// Waits for a Claude Code turn (architecture 3.4): the Stop after the UserPromptSubmit that opened it. The reply is the
// Stop's last message; tool calls come from the transcript's turn; SubagentStops are its subagents. Background tasks
// still running at the Stop make the turn pre-yield: the parent yielded while work it started goes on.
class claude_await_operation final : public operation {
  await_input         _input;
  services*           _services;
  bool                _started{};
  clock_point         _began;
  await_result        _result;
  watcher             _watcher;
  host::claude::spool _spool;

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

  static auto ms(host::claude::timestamp at) -> std::int64_t {
    return std::chrono::duration_cast<std::chrono::milliseconds>(at.time_since_epoch()).count();
  }

  // The session's transcript records so far; none without a transcript.
  auto transcript_records() -> std::vector<host::claude::transcript_record> {
    auto records = std::vector<host::claude::transcript_record>{};
    if (!_input.claude_->transcript_) {
      return records;
    }
    auto tail = host::claude::line_tail(*_input.claude_->transcript_);
    tail.poll();
    for (auto const [index, line] : std::views::enumerate(tail.lines())) {
      if (auto record = host::claude::parse_transcript_line(line, static_cast<std::size_t>(index) + 1)) {
        records.push_back(std::move(*record));
      }
    }
    return records;
  }

  // R21: each subagent that stopped during the turn has its own transcript, read on its own chain. One that lists a
  // forbidden marker before its first answer stops the run; one Claude gave no transcript is recorded as unknown.
  auto check_subagents(std::span<host::claude::hook_event const> stopped) -> std::optional<step> {
    if (!_input.isolation_ || _input.isolation_->absent_.empty()) {
      return std::nullopt;
    }
    for (auto const& child : stopped) {
      if (child.internal_subagent()) {
        continue;
      }
      auto record = descendant_record{.thread_id_     = child.agent_id_.value_or(""),
                                      .depth_         = 1,
                                      .parent_        = _input.thread_id_,
                                      .agent_path_    = child.agent_type_,
                                      .running_       = false,
                                      .opening_ready_ = std::nullopt,
                                      .found_         = std::nullopt};
      if (child.agent_transcript_path_) {
        auto tail = host::claude::line_tail(*child.agent_transcript_path_);
        tail.poll();
        auto const context    = host::claude::read_opening_context(tail.lines(), _input.isolation_->absent_);
        record.opening_ready_ = context.ready_;
        record.found_         = context.found_;
      }
      _result.descendants_.push_back(record);
      for (auto const& [marker, present] : record.found_.value_or(std::map<std::string, bool>{})) {
        if (present) {
          return finish(outcome::needs_session, std::format("isolation: subagent {} lists {}", record.thread_id_, marker));
        }
      }
    }
    return std::nullopt;
  }

public:
  claude_await_operation(await_input input, services& with)
      : _input(std::move(input)), _services(&with), _watcher(*with.terminal_, _input.pane_id_, _input.watch_panes_),
        _spool(_input.claude_->spool_) {
    _result.thread_id_ = _input.thread_id_;
    _result.turn_id_   = _input.turn_id_;
  }

  auto advance() -> step override {
    auto const at = _services->now_();
    if (!_started) {
      _began   = at;
      _started = true;
    }
    _spool.poll();
    auto const& events = _spool.events();
    auto const  submit = std::ranges::find_if(events, [&](host::claude::hook_event const& event) {
      return event.event_ == "UserPromptSubmit" && event.session_id_ == _input.thread_id_ &&
             claude_turn_id(event) == _input.turn_id_;
    });
    if (submit != events.end()) {
      _result.started_at_    = std::format("{:%Y-%m-%dT%H:%M:%S}Z", submit->received_at_);
      _result.started_at_ms_ = ms(submit->received_at_);
      auto const state       = host::claude::observe_hooks(events, _input.thread_id_, submit->received_at_);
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
      auto const records  = transcript_records();
      auto const progress = host::claude::follow_turn(events, _input.thread_id_, submit->received_at_, records);
      // Following, the turn ends once its background agents have delivered and the last notification turn stopped;
      // not following, at its own first Stop, the agents it started still out (a pre-yield end).
      auto const dispatch = _input.dispatch_.value_or(false);
      auto const follow   = _input.follow_.value_or(true) && !dispatch;
      // Waiting for a dispatch: the first agent with a type (Claude Code's own have none) that started in the turn,
      // before its first Stop. The run is in flight from there, whether or not the turn ever yields with it out.
      if (dispatch) {
        auto const started = std::ranges::find_if(events, [&](host::claude::hook_event const& event) {
          return event.session_id_ == _input.thread_id_ && event.event_ == "SubagentStart" &&
                 event.received_at_ >= submit->received_at_ && !event.internal_subagent() &&
                 (!progress.first_stop_ || event.received_at_ <= progress.first_stop_->received_at_);
        });
        if (started != events.end()) {
          _result.ended_at_    = std::format("{:%Y-%m-%dT%H:%M:%S}Z", started->received_at_);
          _result.ended_at_ms_ = ms(started->received_at_);
          _result.end_type_    = "dispatch";
          _result.kind_        = "dispatched";
          _result.pending_.push_back(started->agent_id_.value_or(""));
          // The skills the turn loaded before it: the run skill, for one.
          for (auto const& record : records) {
            if (!record.sidechain_ && record.skill_base_ && record.time_ &&
                *record.time_ >= submit->received_at_ - std::chrono::seconds{1} &&
                !std::ranges::contains(_result.skills_, *record.skill_base_)) {
              _result.skills_.push_back(*record.skill_base_);
            }
          }
          return finish(outcome::ok);
        }
      }
      auto const ending = follow ? progress.stopped_ : progress.first_stop_;
      if (ending) {
        auto const& stop = *ending;
        if (!follow) {
          // Those already delivered aren't out: a notification can come mid-turn, before the first Stop.
          auto delivered = std::vector<std::string>{};
          for (auto const& event : events) {
            if (event.session_id_ == _input.thread_id_ && event.event_ == "UserPromptSubmit" && event.task_id_ &&
                event.received_at_ <= stop.received_at_) {
              delivered.push_back(*event.task_id_);
            }
          }
          for (auto const& record : records) {
            if (!record.sidechain_ && record.time_ && *record.time_ >= submit->received_at_ - std::chrono::seconds{1} &&
                *record.time_ <= stop.received_at_) {
              for (auto const& agent : record.async_agents_) {
                if (!std::ranges::contains(delivered, agent)) {
                  _result.pending_.push_back(agent);
                }
              }
            }
          }
        }
        _result.ended_at_    = std::format("{:%Y-%m-%dT%H:%M:%S}Z", stop.received_at_);
        _result.ended_at_ms_ = ms(stop.received_at_);
        _result.end_type_    = "stop";
        _result.reply_       = stop.last_message_;
        if (stop.last_message_) {
          _result.reply_sha256_ = sha256(*stop.last_message_);
        }
        _result.kind_ = stop.background_tasks_.value_or(0) > 0 || !_result.pending_.empty() ? "pre-yield" : "run-idle";
        if (follow) {
          _result.continued_by_ = progress.continued_by_;
        }
        // The effort in force, as each Stop of the turn (its own and every notification turn's) reports it.
        for (auto const& event : events) {
          if (event.session_id_ == _input.thread_id_ && event.event_ == "Stop" && event.received_at_ >= submit->received_at_ &&
              event.received_at_ <= stop.received_at_ && event.effort_ &&
              !std::ranges::contains(_result.efforts_, *event.effort_)) {
            _result.efforts_.push_back(*event.effort_);
          }
        }
        auto during = std::vector<host::claude::hook_event>{};
        for (auto const& child : state.subagents_stopped_) {
          if (child.received_at_ > stop.received_at_) {
            continue;
          }
          if (child.internal_subagent()) {
            _result.internal_subagents_.push_back(child.agent_id_.value_or(""));
            continue;
          }
          during.push_back(child);
          _result.subagents_.push_back(child_record{.thread_id_          = child.agent_id_.value_or(""),
                                                    .parent_             = _input.thread_id_,
                                                    .running_            = false,
                                                    .last_started_at_ms_ = std::nullopt});
        }
        if (auto stopped = check_subagents(during)) {
          return std::move(*stopped);
        }
        // The folder each skill was read from, the main conversation's and its subagents' (R21: which copy served it).
        auto const note_skill = [&](host::claude::transcript_record const& record) {
          if (record.skill_base_ && !std::ranges::contains(_result.skills_, *record.skill_base_)) {
            _result.skills_.push_back(*record.skill_base_);
          }
        };
        for (auto const& record : records) {
          if (!record.sidechain_ && record.time_ && *record.time_ >= submit->received_at_ - std::chrono::seconds{1} &&
              *record.time_ <= stop.received_at_) {
            note_skill(record);
          }
        }
        for (auto const& child : during) {
          if (!child.agent_transcript_path_) {
            continue;
          }
          auto tail = host::claude::line_tail(*child.agent_transcript_path_);
          tail.poll();
          for (auto const [index, line] : std::views::enumerate(tail.lines())) {
            if (auto record = host::claude::parse_transcript_line(line, static_cast<std::size_t>(index) + 1)) {
              note_skill(*record);
            }
          }
        }
        // The tools of every transcript turn it spans: its own and each notification turn.
        for (auto const& found : host::claude::read_turns(records)) {
          if (found.started_ < submit->received_at_ - std::chrono::seconds{1} || found.started_ > stop.received_at_) {
            continue;
          }
          for (auto const& name : found.tool_uses_) {
            _result.tool_calls_.push_back(call_record{.name_ = name, .kind_ = "tool_use", .call_id_ = {}, .timestamp_ = {}});
          }
        }
        // Background tasks don't block a wait; the same watching as a running turn applies to everything after.
        static_cast<void>(_watcher.check());
        return finish(outcome::ok);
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
    auto const timeout = _input.timeout_ms_ ? milliseconds{*_input.timeout_ms_} : _services->timing_.turn_timeout_;
    if (at - _began >= timeout) {
      return finish(outcome::driver_error, std::format("turn {} {} after {} s", _input.turn_id_,
                                                       submit == events.end() ? "never appeared" : "didn't end",
                                                       std::chrono::duration_cast<std::chrono::seconds>(timeout).count()));
    }
    return step{.done_ = std::nullopt, .wait_ = _services->timing_.poll_};
  }
};

} // namespace

auto start_await_turn(request call, services& with) -> std::unique_ptr<operation> {
  auto input = read_input<await_input>(call.input_json_);
  if (!input) {
    return std::make_unique<refused>(std::format("impulsor.await_turn input: {}", input.error()));
  }
  if (input->pane_id_.empty() || input->thread_id_.empty() || input->turn_id_.empty()) {
    return std::make_unique<refused>("impulsor.await_turn input: pane_id, thread_id and turn_id are required");
  }
  if (input->claude_) {
    return std::make_unique<claude_await_operation>(std::move(*input), with);
  }
  return std::make_unique<await_operation>(std::move(*input), with);
}

} // namespace impulsor::activities
/// @endcond
