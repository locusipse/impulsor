/**
 * @file
 * @brief Implements `impulsor.capture`: a chat's screen, agent status and processes, read once.
 * @see impulsor.activities
 */
module;

#include <glaze/json.hpp>

module impulsor.activities;

import :support;
import impulsor.backend;
import impulsor.host.claude;
import std;

/// @cond internal
// The JSON shapes have module linkage, not internal: glaze can't reflect a type without linkage.
namespace impulsor::activities {

struct capture_input {
  std::string                  pane_id_;
  std::optional<std::uint32_t> lines_;
};

struct process_entry {
  std::uint32_t              pid_{};
  std::string                name_;
  std::vector<std::string>   argv_;
  std::optional<std::string> cwd_;
};

struct capture_result {
  std::string                  outcome_;
  std::optional<std::string>   reason_;
  std::string                  pane_id_;
  std::optional<std::string>   agent_;
  std::optional<std::string>   status_;
  std::optional<std::string>   screen_;
  std::optional<std::string>   screen_sha256_;
  std::optional<std::string>   recent_;
  std::optional<std::uint32_t> shell_pid_;
  std::vector<process_entry>   foreground_;
  std::optional<bool>          input_ready_; ///< Claude: its input box shows under a rule, so it waits for a message.
  std::optional<blocked_info>  blocked_;     ///< A prompt showing, as a send would see it; reported, never answered.
};

} // namespace impulsor::activities

template <>
struct glz::meta<impulsor::activities::capture_input>
    : impulsor::activities::underscore_keys<impulsor::activities::capture_input> {};
template <>
struct glz::meta<impulsor::activities::process_entry>
    : impulsor::activities::underscore_keys<impulsor::activities::process_entry> {};
template <>
struct glz::meta<impulsor::activities::capture_result>
    : impulsor::activities::underscore_keys<impulsor::activities::capture_result> {};

namespace impulsor::activities {
namespace {

class capture_operation final : public operation {
  capture_input _input;
  services*     _services;

public:
  capture_operation(capture_input input, services& with) : _input(std::move(input)), _services(&with) {
  }

  auto advance() -> step override {
    auto& terminal  = *_services->terminal_;
    auto  result    = capture_result{};
    result.outcome_ = std::string(to_string(outcome::ok));
    result.pane_id_ = _input.pane_id_;
    auto failed     = [&](std::string reason) {
      result.outcome_ = std::string(to_string(outcome::driver_error));
      result.reason_  = std::move(reason);
      return step{.done_ = succeed(write_result(result)), .wait_ = {}};
    };

    // One watcher check reads the status and the visible screen, and finds a showing prompt as a send would (R7).
    auto       watch = watcher(terminal, _input.pane_id_);
    auto const found = watch.check();
    if (found.error_) {
      return failed(std::format("cannot read the chat: {}", describe(*found.error_)));
    }
    result.agent_         = found.state_->agent_;
    result.status_        = std::string(backend::to_string(found.state_->status_));
    auto const& screen    = watch.last_screen().value_or("");
    result.screen_        = screen;
    result.screen_sha256_ = sha256(screen);
    result.blocked_       = found.blocked_;
    if (found.state_->agent_ == "claude") {
      result.input_ready_ = !found.blocked_ && host::claude::input_box_showing(screen);
    }

    if (_input.lines_) {
      auto const recent = terminal.read(_input.pane_id_, backend::read_source::recent, _input.lines_);
      if (!recent) {
        return failed(std::format("cannot read the scrollback: {}", describe(recent.error())));
      }
      result.recent_ = recent->text_;
    }

    auto const info = terminal.process_info(_input.pane_id_);
    if (!info) {
      return failed(std::format("cannot read the processes: {}", describe(info.error())));
    }
    result.shell_pid_ = info->shell_pid_;
    for (auto const& entry : info->foreground_) {
      result.foreground_.push_back(
          process_entry{.pid_ = entry.pid_, .name_ = entry.name_, .argv_ = entry.argv_, .cwd_ = entry.cwd_});
    }
    return step{.done_ = succeed(write_result(result)), .wait_ = {}};
  }
};

} // namespace

auto start_capture(request call, services& with) -> std::unique_ptr<operation> {
  auto input = read_input<capture_input>(call.input_json_);
  if (!input) {
    return std::make_unique<refused>(std::format("impulsor.capture input: {}", input.error()));
  }
  if (input->pane_id_.empty()) {
    return std::make_unique<refused>("impulsor.capture input: pane_id is required");
  }
  return std::make_unique<capture_operation>(std::move(*input), with);
}

} // namespace impulsor::activities
/// @endcond
