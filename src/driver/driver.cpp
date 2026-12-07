/**
 * @file
 * @brief Implements `start`, which dispatches a call to its operation's starter with the guards each kind needs, and
 * the operation that fails at once.
 * @see impulsor.driver
 */
module impulsor.driver;

import std;

/// @cond internal
namespace impulsor::driver {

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

refused::refused(std::string message) : _message(std::move(message)) {
}

auto refused::advance() -> step {
  return step{.done_ = invalid_input(_message), .wait_ = {}};
}

auto start(kind which, request call, services& with, evidence_hooks hooks) -> std::unique_ptr<operation> {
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
  case kind::fixture:
  case kind::host_config:
  case kind::release:
    break;
  }
  return std::make_unique<refused>("unknown impulsor activity");
}

} // namespace impulsor::driver
/// @endcond
