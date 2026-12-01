/**
 * @file
 * @brief Implements turn kinds, send outcomes and host question records (R1, R3, R18, R19).
 * @see impulsor.host.codex
 */
module impulsor.host.codex;

import std;

/// @cond internal
namespace impulsor::host::codex {
namespace {

auto at_or_after(record const& entry, std::optional<timestamp> since) -> bool {
  return !since || (entry.time_ && *entry.time_ >= *since);
}

auto is_user_message(record const& entry) -> bool {
  return entry.type_ == "response_item" && entry.payload_type_ == "message" && entry.role_ == "user";
}

} // namespace

auto to_string(turn_kind kind) noexcept -> std::string_view {
  switch (kind) {
  case turn_kind::aborted:
    return "aborted";
  case turn_kind::pre_yield:
    return "pre-yield";
  case turn_kind::still_running:
    return "still-running";
  case turn_kind::run_idle:
    return "run-idle";
  }
  std::unreachable();
}

auto classify(turn const& finished, std::span<child_state const> children) -> turn_kind {
  // Anything but a completion is aborted, so an aborted turn is never pre-yield (gate 10 F2).
  if (finished.end_type_ != "task_complete") {
    return turn_kind::aborted;
  }
  auto running = false;
  for (auto const& child : children) {
    if (!child.running_) {
      continue;
    }
    running = true;
    if (child.last_started_ && finished.started_time_ && *child.last_started_ >= *finished.started_time_) {
      return turn_kind::pre_yield;
    }
  }
  return running ? turn_kind::still_running : turn_kind::run_idle;
}

auto observe_send(std::span<record const> records, timestamp sent_at) -> send_result {
  auto result = send_result{};
  auto open   = std::optional<std::string>{}; // the turn running when each record was written
  for (auto const& entry : records) {
    auto const after = at_or_after(entry, sent_at);
    if (entry.type_ == "event_msg" && entry.payload_type_ == "task_started") {
      if (after) {
        if (result.outcome_ == send_outcome::pending) {
          result.outcome_ = send_outcome::opened;
          result.turn_id_ = entry.turn_id_;
          result.started_ = entry.time_;
        } else if (result.outcome_ == send_outcome::opened) {
          result.unsolicited_.push_back(entry.turn_id_);
        }
      }
      open = entry.turn_id_;
    } else if (entry.type_ == "event_msg" && (entry.payload_type_ == "task_complete" || entry.payload_type_ == "turn_aborted")) {
      if (!open || entry.turn_id_.empty() || entry.turn_id_ == *open) {
        open.reset();
      }
    } else if (after && is_user_message(entry) && open && result.outcome_ == send_outcome::pending) {
      // A user message inside a turn that was already running: the send was folded in and opened nothing.
      result.outcome_ = send_outcome::steered;
    }
  }
  return result;
}

auto find_question(std::span<record const> records, std::optional<timestamp> since) -> std::optional<question_record> {
  auto found = std::optional<question_record>{};
  for (auto const& entry : records) {
    if (!at_or_after(entry, since)) {
      continue;
    }
    auto const call = entry.type_ == "response_item" && entry.payload_type_ == "function_call" &&
                      (entry.name_ == "request_user_input" || entry.name_ == "request_user_input_async");
    auto const item = entry.item_has_questions_;
    if (!call && !item) {
      continue;
    }
    if (!found) {
      found = question_record{.line_ = entry.line_, .timestamp_ = entry.timestamp_, .call_id_ = {}, .has_questions_ = false};
    }
    if (call && found->call_id_.empty()) {
      found->call_id_ = entry.call_id_;
    }
    found->has_questions_ = found->has_questions_ || item;
  }
  return found;
}

auto child_states(session_index& index, std::string_view thread_id, std::optional<timestamp> until) -> std::vector<child_state> {
  auto parent_records = std::vector<record>{};
  if (auto const path = index.find(thread_id)) {
    if (auto loaded = load(*path)) {
      parent_records = std::move(loaded->records_);
    }
  }
  auto result = std::vector<child_state>{};
  for (auto const& child : index.children(thread_id, parent_records)) {
    auto state       = child_state{};
    state.thread_id_ = child.thread_id_;
    state.parent_    = std::string(thread_id);
    if (child.path_) {
      if (auto loaded = load(*child.path_)) {
        auto const turns = read_turns(loaded->records_, until);
        if (!turns.empty()) {
          state.running_      = turns.back().running();
          state.last_started_ = turns.back().started_time_;
        }
      }
    }
    result.push_back(std::move(state));
  }
  return result;
}

auto classify_turn(session_index& index, std::string_view thread_id, turn const& finished, std::span<std::string const> scope,
                   std::optional<timestamp> until) -> std::pair<turn_kind, std::vector<child_state>> {
  auto children = child_states(index, thread_id, until);
  for (auto const& other : scope) {
    std::ranges::move(child_states(index, other, until), std::back_inserter(children));
  }
  auto const kind = classify(finished, children);
  return {kind, std::move(children)};
}

} // namespace impulsor::host::codex
/// @endcond
