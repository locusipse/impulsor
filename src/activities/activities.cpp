/**
 * @file
 * @brief Implements `start` and the engine adapter: each attempt advances its operation, sleeping between rounds on
 * the executor, and a send records its effect evidence through the engine's publisher.
 * @see impulsor.activities
 */
module impulsor.activities;

import centurion.engine.activity;
import centurion.engine.async;
import centurion.engine.extension;
import centurion.engine.store;
import std;

/// @cond internal
namespace impulsor::activities {
namespace {

namespace engine = centurion::engine;

auto store_time(std::chrono::system_clock::time_point at) -> engine::store::timestamp {
  return std::chrono::time_point_cast<std::chrono::milliseconds>(at);
}

auto cancelled() -> engine::activity::execution_result {
  return engine::activity::execution_result{
      .status_        = engine::activity::execution_status::failed,
      .result_json_   = std::nullopt,
      .error_class_   = "cancelled",
      .error_message_ = "the run was cancelled while the activity waited",
      .error_json_    = R"({"code":"cancelled","message":"the run was cancelled while the activity waited","retryable":false})",
      .retry_after_   = std::nullopt,
  };
}

// A send's intent and outcome go to the engine's effect evidence, under the attempt's fences.
auto evidence_for(services& with, engine::activity::activity_context const& context) -> evidence_hooks {
  if (with.evidence_ == nullptr || !with.identifiers_) {
    return {};
  }
  auto publisher = std::make_shared<engine::extension::evidence_publisher>(*with.evidence_, context, with.identifiers_);
  auto now       = with.now_;
  return evidence_hooks{
      .intent_ = [publisher, now](std::string const& content) -> std::expected<void, std::string> {
        if (auto published = publisher->publish_intent("send", content, store_time(now())); !published) {
          return std::unexpected(std::string(published.error().message()));
        }
        return {};
      },
      .outcome_ = [publisher, now](std::string const& content) -> std::expected<void, std::string> {
        if (auto published = publisher->publish_evidence("send/outcome", content, true, std::nullopt, store_time(now()));
            !published) {
          return std::unexpected(std::string(published.error().message()));
        }
        return {};
      },
  };
}

class handler final : public engine::extension::activity_handler {
  kind      _kind;
  services* _services;

public:
  handler(kind which, services& with) : _kind(which), _services(&with) {
  }

  auto execute(engine::async::task_scope& /*owned_work*/, engine::activity::activity_context context)
      -> engine::async::task<engine::activity::execution_result> override {
    auto const& claimed   = context.claim_.activity_;
    auto        operation = start(
        _kind, request{.run_id_ = claimed.run_id_, .command_key_ = claimed.command_key_, .input_json_ = claimed.input_json_},
        *_services, _kind == kind::send ? evidence_for(*_services, context) : evidence_hooks{});
    while (true) {
      auto next = operation->advance();
      if (next.done_) {
        co_return to_engine(std::move(*next.done_));
      }
      if (co_await engine::async::sleep_for(next.wait_, context.cancellation_) == engine::async::wait_status::cancelled) {
        co_return cancelled();
      }
    }
  }
};

} // namespace

auto to_engine(result done) -> engine::activity::execution_result {
  return engine::activity::execution_result{
      .status_        = done.status_ == result_status::succeeded ? engine::activity::execution_status::succeeded
                                                                 : engine::activity::execution_status::failed,
      .result_json_   = std::move(done.result_json_),
      .error_class_   = std::move(done.error_class_),
      .error_message_ = std::move(done.error_message_),
      .error_json_    = std::move(done.error_json_),
      .retry_after_   = std::nullopt,
      .park_          = false,
      .park_timeout_  = std::nullopt,
  };
}

refused::refused(std::string message) : _message(std::move(message)) {
}

auto refused::advance() -> step {
  return step{.done_ = invalid_input(_message), .wait_ = {}};
}

auto start(kind which, request call, services& with, evidence_hooks hooks) -> std::unique_ptr<operation> {
  if (which == kind::decide) {
    return start_decide(std::move(call));
  }
  if (which == kind::stop) {
    return start_stop(std::move(call));
  }
  if (which == kind::precondition) {
    return start_precondition(std::move(call), with);
  }
  if (which == kind::fixture) {
    return start_fixture(std::move(call), with);
  }
  if (which == kind::host_config) {
    return start_host_config(std::move(call), with);
  }
  if (which == kind::release) {
    if (with.terminal_ == nullptr) {
      return std::make_unique<refused>("the impulsor activities have no backend");
    }
    return start_release(std::move(call), with);
  }
  if (with.terminal_ == nullptr || with.sessions_ == nullptr) {
    return std::make_unique<refused>("the impulsor activities have no backend or host reader");
  }
  switch (which) {
  case kind::launch:
    return start_launch(std::move(call), with);
  case kind::send:
    return start_send(std::move(call), with, std::move(hooks));
  case kind::await_turn:
    return start_await_turn(std::move(call), with);
  case kind::capture:
    return start_capture(std::move(call), with);
  case kind::await_quiet:
    return start_await_quiet(std::move(call), with);
  case kind::decide:
  case kind::stop:
  case kind::precondition:
  case kind::fixture:
  case kind::host_config:
  case kind::release:
    break;
  }
  return std::make_unique<refused>("unknown impulsor activity");
}

auto grants() -> std::vector<engine::store::capability_grant> {
  return {{.capability_ = std::string(host_capability), .limits_json_ = "{}"},
          {.capability_ = std::string(machine_capability), .limits_json_ = "{}"},
          {.capability_ = std::string(terminal_capability), .limits_json_ = "{}"}};
}

auto register_activities(engine::extension::registry& into, services& with, engine::async::executor& on)
    -> std::expected<void, engine::extension::error> {
  for (auto const which : all_kinds) {
    auto contract = descriptor(which);
    auto needs    = contract.required_capabilities_;
    auto name     = contract.qualified_name();
    if (auto registered = into.register_extension(
            std::move(contract), [which, &with] { return std::make_unique<handler>(which, with); }, on);
        !registered) {
      return std::unexpected(std::move(registered.error()));
    }
    if (auto authorized = into.authorize(name, std::move(needs)); !authorized) {
      return std::unexpected(std::move(authorized.error()));
    }
  }
  return {};
}

} // namespace impulsor::activities
/// @endcond
