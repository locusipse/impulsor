/**
 * @file
 * @brief Implements `impulsor.decide` and `impulsor.stop`: history entries that touch nothing outside the engine.
 *
 * A decision is recorded as an activity so that every reply-driven branch, with the values that decided it, is in
 * the run's history for a grader (R5), and a replay that decides differently diverges. A stop is an activity that
 * always fails: the engine fails the run with the failed activity's error, so the run's own failure carries
 * `{"outcome", "reason"}` (G7) instead of the generic message a Lua error gets.
 * @see impulsor.activities
 */
module;

#include <glaze/json.hpp>

module impulsor.activities;

import :support;
import centurion.engine.activity;
import std;

/// @cond internal
// The JSON shapes have module linkage, not internal: glaze can't reflect a type without linkage.
namespace impulsor::activities {

struct decide_input {
  std::string                  name_;
  bool                         value_{};
  std::optional<glz::raw_json> detail_;
};

struct decide_result {
  std::string                  outcome_{"ok"};
  std::string                  name_;
  bool                         value_{};
  std::optional<glz::raw_json> detail_;
};

struct stop_input {
  std::string                  outcome_;
  std::string                  reason_;
  std::optional<glz::raw_json> detail_;
};

struct stop_error {
  std::string                  code_{"stopped"};
  std::string                  outcome_;
  std::string                  reason_;
  std::optional<glz::raw_json> detail_;
  bool                         retryable_{};
};

} // namespace impulsor::activities

template <>
struct glz::meta<impulsor::activities::decide_input> : impulsor::activities::underscore_keys<impulsor::activities::decide_input> {
};
template <>
struct glz::meta<impulsor::activities::decide_result>
    : impulsor::activities::underscore_keys<impulsor::activities::decide_result> {};
template <>
struct glz::meta<impulsor::activities::stop_input> : impulsor::activities::underscore_keys<impulsor::activities::stop_input> {};
template <>
struct glz::meta<impulsor::activities::stop_error> : impulsor::activities::underscore_keys<impulsor::activities::stop_error> {};

namespace impulsor::activities {
namespace {

namespace engine = centurion::engine;

class finished final : public operation {
  engine::activity::execution_result _result;

public:
  explicit finished(engine::activity::execution_result result) : _result(std::move(result)) {
  }
  auto advance() -> step override {
    return step{.done_ = _result, .wait_ = {}};
  }
};

} // namespace

auto start_decide(request call) -> std::unique_ptr<operation> {
  auto input = read_input<decide_input>(call.input_json_);
  if (!input) {
    return std::make_unique<refused>(std::format("impulsor.decide input: {}", input.error()));
  }
  if (input->name_.empty()) {
    return std::make_unique<refused>("impulsor.decide input: name is required");
  }
  return std::make_unique<finished>(succeed(
      write_result(decide_result{.outcome_ = "ok", .name_ = input->name_, .value_ = input->value_, .detail_ = input->detail_})));
}

auto start_stop(request call) -> std::unique_ptr<operation> {
  auto input = read_input<stop_input>(call.input_json_);
  if (!input) {
    return std::make_unique<refused>(std::format("impulsor.stop input: {}", input.error()));
  }
  if (input->outcome_ != "blocked" && input->outcome_ != "driver_error" && input->outcome_ != "needs_session") {
    return std::make_unique<refused>(
        std::format("impulsor.stop input: outcome must be blocked, driver_error or needs_session, not {:?}", input->outcome_));
  }
  auto error_json = write_result(stop_error{.code_      = "stopped",
                                            .outcome_   = input->outcome_,
                                            .reason_    = input->reason_,
                                            .detail_    = input->detail_,
                                            .retryable_ = false});
  return std::make_unique<finished>(engine::activity::execution_result{
      .status_        = engine::activity::execution_status::failed,
      .result_json_   = std::nullopt,
      .error_class_   = "stopped",
      .error_message_ = std::format("{}: {}", input->outcome_, input->reason_),
      .error_json_    = std::move(error_json),
      .retry_after_   = std::nullopt,
  });
}

} // namespace impulsor::activities
/// @endcond
