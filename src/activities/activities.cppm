/// @file
/// @brief The impulsor activities: launch a chat, send to it, wait for a turn, and capture it (architecture 3.2).
///
/// Each activity is registered with the engine's extension registry under the `impulsor` namespace, with a frozen
/// contract: an effect class, input and result schema digests and the capabilities it needs. A scenario calls one as
/// `workflow.activity(step, "impulsor.send@1", input)`.
///
/// The terminal and host work is `impulsor.driver`'s: its operations, services and results, which this module
/// re-exports under its own namespace. What is engine-bound is here: the registration, the contracts, the engine
/// adapter that runs an operation on the executor and sleeps between its rounds, and the activities that touch only
/// the engine's records (`decide`, `stop`, `precondition`).
///
/// An activity is an `operation`: a state machine whose `advance` does one short round of backend and host reads,
/// then either finishes or asks to be called again after a delay. The tests call `advance` directly with a manual
/// clock.
///
/// Expected stops (`blocked`, `missed_window`, `steered`, `driver_error`, `needs_session`) are successful results
/// carrying the evidence; the scenario library turns them into the run's outcome. Only malformed input fails the
/// activity itself.
export module impulsor.activities;

import centurion.engine.activity;
import centurion.engine.async;
import centurion.engine.extension;
import centurion.engine.store;
import impulsor.driver;
import impulsor.host.codex;
import std;

namespace impulsor::activities {

/// The namespace every impulsor activity is registered under.
export inline constexpr std::string_view activity_namespace = "impulsor";

/// The contract version of every activity in this build.
export inline constexpr std::uint32_t contract_version = 1;

/// The capability to drive the terminal: open tabs, type into panes, read screens.
export inline constexpr std::string_view terminal_capability = "impulsor.terminal";

/// The capability to read the host's session files (Codex rollouts).
export inline constexpr std::string_view host_capability = "impulsor.host.codex";

/// The capability to change the machine around the chats: the campaign's fixture and the agents' trust and plugin
/// settings (architecture 3.13).
export inline constexpr std::string_view machine_capability = "impulsor.machine";

/// The activities.
export enum class kind : std::uint8_t {
  launch,       ///< Opens a tab, starts the agent, waits for it to be ready, prechecks it and binds its thread.
  send,         ///< Waits for the window and for the chat to be idle, sends, and confirms the turn it opened (R10, R11).
  await_turn,   ///< Waits for one turn to end and classifies it (R1).
  capture,      ///< Reads the screen, the agent status and the processes of a chat.
  decide,       ///< Records a reply-driven decision and its deciding values in the history (R5). Touches nothing.
  stop,         ///< Fails, carrying the run's outcome and reason, so a stopped run fails with that payload (G7).
  precondition, ///< Checks that the latest run of another scenario in the campaign ended as required (R22).
  await_quiet,  ///< Waits until no subagent in a chat's scope is running (R23).
  fixture,      ///< Restores the campaign's fixture from its snapshot and verifies it, or archives it (architecture 3.13).
  host_config,  ///< Trusts the fixture in an agent's settings or switches a Codex plugin, or restores both (architecture 3.13).
  release,      ///< Closes the campaign's chats, confirms their processes exited, and releases the campaign (R23).
};

/// Every activity, in registration order.
export inline constexpr std::array all_kinds{kind::launch,  kind::send,        kind::await_turn,   kind::capture,
                                             kind::decide,  kind::stop,        kind::precondition, kind::await_quiet,
                                             kind::fixture, kind::host_config, kind::release};

/// Returns an activity's name within the namespace, such as `await_turn`.
/// @param which The activity.
/// @return Its name.
export auto to_string(kind which) noexcept -> std::string_view;

/// Returns the name a scenario calls an activity by, such as `impulsor.send@1`.
/// @param which The activity.
/// @return `impulsor.<name>@<contract_version>`.
export auto qualified_name(kind which) -> std::string;

/// Returns the JSON Schema of an activity's input; its digest is part of the frozen contract.
/// @param which The activity.
/// @return The schema text.
export auto input_schema(kind which) noexcept -> std::string_view;

/// Returns the JSON Schema of an activity's result; its digest is part of the frozen contract.
/// @param which The activity.
/// @return The schema text.
export auto result_schema(kind which) noexcept -> std::string_view;

/// Returns an activity's frozen contract.
/// @param which The activity.
/// @return Its descriptor: identity, schema digests, effect class and required capabilities.
export auto descriptor(kind which) -> centurion::engine::extension::activity_descriptor;

// ---- The driver's names, re-exported ----------------------------------------------------------------------------

/// The delays and bounds of an operation, as `impulsor.driver` defines them.
export using driver::timing;
/// A chat a launch bound to its run, as `impulsor.driver` defines it.
export using driver::launched_chat;
/// The latest run of a scenario, as `impulsor.driver` defines it.
export using driver::earlier_run;
/// How an activity ended, in its result's `outcome` member, as `impulsor.driver` defines it.
export using driver::outcome;
/// Returns an outcome's name, such as `missed_window`.
/// @param value The outcome.
/// @return Its name.
export inline auto to_string(outcome value) noexcept -> std::string_view {
  return driver::to_string(value);
}
/// Where a send records its effect evidence, as `impulsor.driver` defines it.
export using driver::evidence_hooks;
/// One activity call, as `impulsor.driver` defines it.
export using driver::request;
/// How an operation finished, as `impulsor.driver` defines it.
export using driver::result_status;
/// How an operation ended, as `impulsor.driver` defines it.
export using driver::result;
/// What one `advance` decided, as `impulsor.driver` defines it.
export using driver::step;
/// One activity in progress, as `impulsor.driver` defines it.
export using driver::operation;
/// An operation that fails at once with `invalid_input`, as `impulsor.driver` defines it.
export using driver::refused;
/// A successful result, as `impulsor.driver` builds it.
/// @param result_json The result's JSON.
/// @return A succeeded result carrying it.
export inline auto succeed(std::string result_json) -> result {
  return driver::succeed(std::move(result_json));
}

/// The result of a call whose input did not parse, as `impulsor.driver` builds it.
/// @param message The one-line diagnostic.
/// @return A failed result with class `invalid_input`.
export inline auto invalid_input(std::string message) -> result {
  return driver::invalid_input(std::move(message));
}

/// The approval overlay texts, as `impulsor.driver` defines them.
export using driver::overlay_texts;
/// The dialog texts that wait for a person, as `impulsor.driver` defines them.
export using driver::claude_dialog_texts;
/// Finds an approval overlay text, or a Claude Code dialog text, on a screen, as `impulsor.driver` does.
/// @param screen The visible screen.
/// @return The first overlay text found, or nothing.
export inline auto find_overlay(std::string_view screen) -> std::optional<std::string_view> {
  return driver::find_overlay(screen);
}

/// What Codex's `/status` screen showed, as `impulsor.driver` defines it.
export using driver::status_screen;
/// Reads the last `/status` block on a screen, as `impulsor.driver` does.
/// @param text The screen, with scrollback.
/// @param directory The fixture directory.
/// @param server The expected server text.
/// @param permissions The expected permissions text.
/// @return What it showed; all false when no block is on the screen.
export inline auto parse_status_screen(std::string_view text, std::string_view directory, std::string_view server,
                                       std::string_view permissions) -> status_screen {
  return driver::parse_status_screen(text, directory, server, permissions);
}

/// Reads the creation time a UUIDv7 carries, as `impulsor.driver` does.
/// @param uuid The UUID.
/// @return Its time, or nothing when it isn't a version-7 UUID.
export inline auto uuid_v7_time(std::string_view uuid) -> std::optional<std::chrono::system_clock::time_point> {
  return driver::uuid_v7_time(uuid);
}

/// What the host log says about an ambiguous send, as `impulsor.driver` defines it.
export using driver::send_finding;
/// Settles an ambiguous send from the host log, as `impulsor.driver` does.
/// @param intent_json The intent record's content, as a send wrote it.
/// @param sessions The host's sessions folder.
/// @return What the host log shows, or why the intent couldn't be read.
export inline auto reconcile_send(std::string_view intent_json, host::codex::session_index& sessions)
    -> std::expected<send_finding, std::string> {
  return driver::reconcile_send(intent_json, sessions);
}

/// What the activities act on: the driver's services, and the engine's records. The handlers of one process share it,
/// and the engine adapter runs them all on one executor thread, so none of it needs locking.
export struct services : driver::services {
  /// Finds the latest run of a scenario in a campaign, other than the asking run (R22).
  std::function<std::expected<std::optional<earlier_run>, std::string>(std::string_view campaign, std::string_view scenario,
                                                                       std::string_view excluding)>
      latest_run_{};
  /// Where a send records its intent and outcome as effect evidence; none in unit tests.
  centurion::engine::store::activity_repository* evidence_{};
  /// Identifiers for evidence records; required with `evidence_`.
  std::function<std::string()> identifiers_{};
};

/// Starts an activity: `decide`, `stop` and `precondition` here, every other kind as `driver::start` with the matching
/// driver kind. Malformed input gives an operation whose first `advance` fails with `invalid_input`.
/// @param which The activity.
/// @param call The call.
/// @param with The services, which must outlive the operation.
/// @param hooks Where to record effect evidence.
/// @return The operation.
export auto start(kind which, request call, services& with, evidence_hooks hooks = {}) -> std::unique_ptr<driver::operation>;

/// The engine adapter's result mapping: one to one, with no retry delay and no park, as `succeed` and `invalid_input`
/// build their results.
/// @param done The operation's result.
/// @return The engine's execution result.
export auto to_engine(result done) -> centurion::engine::activity::execution_result;

/// Registers and authorizes every activity. Each attempt runs as an operation on @p on, which must support timers
/// (an `async::thread_executor`); with `with.evidence_` set, sends record their effect evidence there.
/// @param into The registry, handed to the engine runtime afterwards.
/// @param with The services, which must outlive the registry's use.
/// @param on The executor the activities run on.
/// @return Nothing, or the registry's refusal.
export auto register_activities(centurion::engine::extension::registry& into, services& with,
                                centurion::engine::async::executor& on)
    -> std::expected<void, centurion::engine::extension::error>;

/// The grants a run must hold to call impulsor's activities: one for each capability they require, with no limits
/// (engine ADR-0030 §5). The engine fails an activity whose run lacks one, without running it.
/// @return The terminal, host and machine grants.
export [[nodiscard]] auto grants() -> std::vector<centurion::engine::store::capability_grant>;

/// @cond internal
// Not exported: the starters of the activities that touch only the engine's records, defined in their own units.
auto start_decide(request call) -> std::unique_ptr<driver::operation>;
auto start_stop(request call) -> std::unique_ptr<driver::operation>;
auto start_precondition(request call, services& with) -> std::unique_ptr<driver::operation>;
/// @endcond

} // namespace impulsor::activities
