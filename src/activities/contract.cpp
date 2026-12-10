/**
 * @file
 * @brief Implements the activities' names and frozen contracts: the input and result schemas, `descriptor` and the
 * engine's digests of the schemas.
 * @see impulsor.activities
 */
module impulsor.activities;

import centurion.engine.crypto;
import centurion.engine.extension;
import centurion.engine.store;
import std;

/// @cond internal
namespace impulsor::activities {
namespace {

// The input schemas. Times are epoch milliseconds; durations are milliseconds.
constexpr auto launch_input = std::string_view{
    R"({"type":"object","additionalProperties":false,"required":["label","cwd","command"],"properties":{)"
    R"("label":{"type":"string","minLength":1},"cwd":{"type":"string","minLength":1},)"
    R"("command":{"type":"string","minLength":1},"agent":{"type":"string"},"server":{"type":"string"},)"
    R"("permissions":{"type":"string"},"ready_timeout_ms":{"type":"integer","minimum":1},"grade":{"type":"boolean"},)"
    R"("only_registered":{"type":"boolean"},"no_children":{"type":"boolean"},)"
    R"("plugins_disabled":{"type":"array","items":{"type":"string","minLength":1}},"settings":{"type":"object"}}})"};
constexpr auto send_input = std::string_view{
    R"({"type":"object","additionalProperties":false,"required":["pane_id","thread_id","text"],"properties":{)"
    R"("pane_id":{"type":"string","minLength":1},"thread_id":{"type":"string","minLength":1},)"
    R"("text":{"type":"string","minLength":1},"not_before_ms":{"type":"integer"},"deadline_ms":{"type":"integer"},)"
    R"("first":{"type":"boolean"},"host":{"type":"object","additionalProperties":false,"properties":{)"
    R"("source":{"type":"string"},"originator":{"type":"string"},"cli_version":{"type":"string"},)"
    R"("entrypoint":{"type":"string"}}},)"
    R"("isolation":{"type":"object","additionalProperties":false,"properties":{"absent":{"type":"array","items":{"type":"string"}}}},)"
    R"("claude":{"type":"object","additionalProperties":false,"required":["spool"],"properties":{"spool":{"type":"string"},"transcript":{"type":"string"}}},)"
    R"("confirm_timeout_ms":{"type":"integer","minimum":1},"queue":{"type":"boolean"}}})"};
constexpr auto await_turn_input = std::string_view{
    R"({"type":"object","additionalProperties":false,"required":["pane_id","thread_id","turn_id"],"properties":{)"
    R"("pane_id":{"type":"string","minLength":1},"thread_id":{"type":"string","minLength":1},)"
    R"("turn_id":{"type":"string","minLength":1},"scope":{"type":"array","items":{"type":"string"}},)"
    R"("watch_panes":{"type":"array","items":{"type":"string"}},)"
    R"("isolation":{"type":"object","additionalProperties":false,"properties":{"absent":{"type":"array","items":{"type":"string"}}}},)"
    R"("claude":{"type":"object","additionalProperties":false,"required":["spool"],"properties":{"spool":{"type":"string"},"transcript":{"type":"string"}}},)"
    R"("timeout_ms":{"type":"integer","minimum":1},"follow":{"type":"boolean"},"dispatch":{"type":"boolean"}}})"};
constexpr auto capture_input =
    std::string_view{R"({"type":"object","additionalProperties":false,"required":["pane_id"],"properties":{)"
                     R"("pane_id":{"type":"string","minLength":1},"lines":{"type":"integer","minimum":1}}})"};

constexpr auto decide_input =
    std::string_view{R"({"type":"object","additionalProperties":false,"required":["name","value"],"properties":{)"
                     R"("name":{"type":"string","minLength":1},"value":{"type":"boolean"},"detail":{}}})"};
constexpr auto stop_input =
    std::string_view{R"({"type":"object","additionalProperties":false,"required":["outcome","reason"],"properties":{)"
                     R"("outcome":{"enum":["blocked","driver_error","needs_session"]},"reason":{"type":"string"},"detail":{}}})"};

constexpr auto precondition_input = std::string_view{
    R"({"type":"object","additionalProperties":false,"required":["campaign","scenario","outcome"],"properties":{)"
    R"("campaign":{"type":"string"},"scenario":{"type":"string","minLength":1},"outcome":{"type":"string","minLength":1}}})"};
constexpr auto await_quiet_input =
    std::string_view{R"({"type":"object","additionalProperties":false,"required":["pane_id","thread_id"],"properties":{)"
                     R"("pane_id":{"type":"string","minLength":1},"thread_id":{"type":"string","minLength":1},)"
                     R"("scope":{"type":"array","items":{"type":"string"}},"timeout_ms":{"type":"integer","minimum":1},)"
                     R"("claude":{"type":"object","additionalProperties":false,"required":["spool"],"properties":{)"
                     R"("spool":{"type":"string"},"transcript":{"type":"string"}}}}})"};

constexpr auto fixture_input =
    std::string_view{R"({"type":"object","additionalProperties":false,"required":["action"],"properties":{)"
                     R"("action":{"enum":["restore","archive"]},"snapshot":{"type":"string","minLength":1},)"
                     R"("listing":{"type":"string","minLength":1},"to":{"type":"string","minLength":1}}})"};
constexpr auto host_config_input = std::string_view{
    R"({"type":"object","additionalProperties":false,"required":["host"],"properties":{)"
    R"("host":{"enum":["codex","claude"]},"restore":{"type":"boolean"},"trust":{"type":"boolean"},"plugin":{"type":"string","minLength":1},)"
    R"("enabled":{"type":"boolean"}}})"};
constexpr auto release_input = std::string_view{
    R"({"type":"object","additionalProperties":false,"properties":{"timeout_ms":{"type":"integer","minimum":1}}})"};

// Every result names its outcome; the members beyond that are each activity's own (architecture 3.2, products:
// impulsor/architecture/architecture.md).
constexpr auto any_result =
    std::string_view{R"({"type":"object","required":["outcome"],"properties":{"outcome":{"enum":["ok","blocked","missed_window",)"
                     R"("steered","driver_error","needs_session"]},"reason":{"type":"string"}}})"};

} // namespace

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
  case kind::decide:
    return "decide";
  case kind::stop:
    return "stop";
  case kind::precondition:
    return "precondition";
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

auto qualified_name(kind which) -> std::string {
  return std::format("{}.{}@{}", activity_namespace, to_string(which), contract_version);
}

auto input_schema(kind which) noexcept -> std::string_view {
  switch (which) {
  case kind::launch:
    return launch_input;
  case kind::send:
    return send_input;
  case kind::await_turn:
    return await_turn_input;
  case kind::capture:
    return capture_input;
  case kind::decide:
    return decide_input;
  case kind::stop:
    return stop_input;
  case kind::precondition:
    return precondition_input;
  case kind::await_quiet:
    return await_quiet_input;
  case kind::fixture:
    return fixture_input;
  case kind::host_config:
    return host_config_input;
  case kind::release:
    return release_input;
  }
  return {};
}

auto result_schema(kind /*which*/) noexcept -> std::string_view {
  return any_result;
}

auto descriptor(kind which) -> centurion::engine::extension::activity_descriptor {
  namespace store = centurion::engine::store;
  auto effect     = store::activity_effect::pure;
  auto needs      = std::vector<std::string>{std::string(terminal_capability)};
  switch (which) {
  case kind::launch:
    // Starting an agent twice would leave two chats: an ambiguous launch is never repeated.
    effect = store::activity_effect::at_most_once;
    break;
  case kind::send:
    // A send is settled from the host log, not resent (reconcile_send).
    effect = store::activity_effect::reconcilable;
    needs.emplace_back(host_capability);
    break;
  case kind::await_turn:
    // Observation only: repeating it reads the same host log.
    needs.emplace_back(host_capability);
    break;
  case kind::capture:
    break;
  case kind::decide:
  case kind::stop:
  case kind::precondition:
    // Bookkeeping in the history, and a read of impulsor's own records: nothing outside is touched.
    needs.clear();
    break;
  case kind::await_quiet:
    // Observation only, like await_turn.
    needs.emplace_back(host_capability);
    break;
  case kind::fixture:
    // A restore refuses an existing fixture, so an ambiguous one isn't repeated blindly either.
    effect = store::activity_effect::at_most_once;
    needs  = {std::string(machine_capability)};
    break;
  case kind::host_config:
    // Setting a value it already has changes nothing.
    effect = store::activity_effect::idempotent;
    needs  = {std::string(machine_capability)};
    break;
  case kind::release:
    // A closed workspace reads as closed, and a released campaign has nothing more to release.
    effect = store::activity_effect::idempotent;
    needs.emplace_back(machine_capability);
    break;
  }
  return centurion::engine::extension::activity_descriptor{
      .namespace_               = std::string(activity_namespace),
      .name_                    = std::string(to_string(which)),
      .contract_version_        = contract_version,
      .input_schema_digest_     = centurion::engine::crypto::sha256_hex(input_schema(which)),
      .result_schema_digest_    = centurion::engine::crypto::sha256_hex(result_schema(which)),
      .result_nullable_         = false,
      .effect_                  = effect,
      .required_capabilities_   = std::move(needs),
      .max_concurrent_attempts_ = 16,
  };
}

} // namespace impulsor::activities
/// @endcond
