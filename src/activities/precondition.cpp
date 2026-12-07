/**
 * @file
 * @brief Implements `impulsor.precondition` (R22): the activity that looks past one turn, at the campaign's earlier
 * runs, in impulsor's own records. It touches nothing outside them.
 * @see impulsor.activities
 */
module;

#include <glaze/json.hpp>

module impulsor.activities;

import :json;
import impulsor.driver;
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

} // namespace impulsor::activities

template <>
struct glz::meta<impulsor::activities::precondition_input>
    : impulsor::activities::underscore_keys<impulsor::activities::precondition_input> {};
template <>
struct glz::meta<impulsor::activities::precondition_result>
    : impulsor::activities::underscore_keys<impulsor::activities::precondition_result> {};

namespace impulsor::activities {
namespace {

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
        .outcome_ = std::string(driver::to_string(outcome::ok)), .scenario_ = _input.scenario_, .required_ = _input.outcome_};
    auto const finish = [&](outcome how, std::string reason) {
      result.outcome_ = std::string(driver::to_string(how));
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

} // namespace impulsor::activities
/// @endcond
