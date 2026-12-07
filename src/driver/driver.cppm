/// @file
/// @brief The terminal and host work: launch a chat, send to it, wait for a turn, capture it, and the campaign's
/// machine steps, as operations that name no engine type (architecture 3.2, 5.2).
///
/// An operation is a state machine whose `advance` does one short round of backend and host reads, then either
/// finishes or asks to be called again after a delay. Whatever runs operations sleeps between rounds: the engine
/// adapter in `impulsor.activities` does so on its executor, so a wait of minutes holds no thread; the tests call
/// `advance` directly with a manual clock.
///
/// Every waiting round watches its chat for an approval or a question (R7, R16): the host's question records first,
/// then herdr's `blocked` status, then the exact overlay texts on the visible screen (R3). A finding stops the
/// operation with outcome `blocked` before anything more is sent. Expected stops (`blocked`, `missed_window`,
/// `steered`, `driver_error`, `needs_session`) are successful results carrying the evidence; the scenario library
/// turns them into the run's outcome. Only malformed input fails an operation itself.
///
/// The interface is JSON in and JSON out, as the activities' contracts are. It reaches the terminal only through `session::host`
/// (architecture 5.1); the typed operations on it come with architecture 5.3.
export module impulsor.driver;

import impulsor.backend;
import impulsor.host.codex;
import impulsor.host.machine;
import impulsor.session;
import std;

namespace impulsor::driver {

/// The operations.
export enum class kind : std::uint8_t {
  launch,      ///< Opens a tab, starts the agent, waits for it to be ready, prechecks it and binds its thread.
  send,        ///< Waits for the window and for the chat to be idle, sends, and confirms the turn it opened (R10, R11).
  await_turn,  ///< Waits for one turn to end and classifies it (R1).
  capture,     ///< Reads the screen, the agent status and the processes of a chat.
  await_quiet, ///< Waits until no subagent in a chat's scope is running (R23).
  fixture,     ///< Restores the campaign's fixture from its snapshot and verifies it, or archives it (architecture 3.13).
  host_config, ///< Trusts the fixture in an agent's settings or switches a Codex plugin, or restores both (architecture 3.13).
  release,     ///< Closes the campaign's chats, confirms their processes exited, and releases the campaign (R23).
};

/// Returns an operation's name, such as `await_turn`.
/// @param which The operation.
/// @return Its name.
export auto to_string(kind which) noexcept -> std::string_view;

/// How an operation ended, in its result's `outcome` member. The names match the run outcomes of docs/cli.md.
export enum class outcome : std::uint8_t {
  ok,            ///< It did what it was asked.
  blocked,       ///< An approval or a question is pending. Never answered.
  missed_window, ///< A send's window closed before the chat was idle.
  steered,       ///< A send was folded into a running turn and opened none.
  driver_error,  ///< The backend or the host failed: unreachable, no confirmation, a timeout.
  needs_session, ///< The chat isn't what the scenario expects: a failed precheck, identity or isolation check.
};

/// Returns an outcome's name, such as `missed_window`.
/// @param value The outcome.
/// @return Its name.
export auto to_string(outcome value) noexcept -> std::string_view;

/// Delays and bounds. The defaults are the prototype's (handoff section 7).
export struct timing {
  std::chrono::milliseconds poll_{std::chrono::seconds{1}};             ///< Between watching rounds.
  std::chrono::milliseconds ready_timeout_{std::chrono::seconds{60}};   ///< Launch: until the agent is ready.
  std::chrono::milliseconds status_settle_{std::chrono::seconds{3}};    ///< Launch: before typing `/status`.
  std::chrono::milliseconds status_keys_{std::chrono::seconds{1}};      ///< Launch: between `/status` and Enter.
  std::chrono::milliseconds status_render_{std::chrono::seconds{3}};    ///< Launch: before reading the status screen.
  std::size_t               status_attempts_{3};                        ///< Launch: `/status` reads before giving up.
  std::chrono::milliseconds bind_tolerance_{std::chrono::seconds{5}};   ///< Launch: slack on the thread's creation time.
  std::chrono::milliseconds idle_window_{std::chrono::seconds{30}};     ///< Send: the window when none is given.
  std::chrono::milliseconds confirm_timeout_{std::chrono::seconds{30}}; ///< Send: until the new turn shows (R10).
  std::chrono::milliseconds opening_timeout_{std::chrono::seconds{30}}; ///< Send: until the opening context shows (R20).
  std::chrono::milliseconds turn_timeout_{std::chrono::hours{2}};       ///< Await: when the input gives none.
  std::chrono::milliseconds quiet_settle_{std::chrono::seconds{2}};     ///< Claude quiet: hooks silent this long first.
  std::uint32_t             status_lines_{200};                         ///< Launch: scrollback lines read for `/status`.
};

/// A chat a launch bound to its run, for the run's records (architecture 3.8).
export struct launched_chat {
  std::string                           run_id_;       ///< The run.
  std::string                           chat_;         ///< Its label.
  std::string                           workspace_id_; ///< Its workspace.
  std::string                           pane_id_;      ///< Its pane.
  std::optional<std::int64_t>           pid_{};        ///< The agent's process.
  std::optional<std::string>            thread_id_{};  ///< Its host thread.
  std::chrono::system_clock::time_point launched_at_;  ///< When it was started.
};

/// The latest run of a scenario, as a precondition sees it.
export struct earlier_run {
  std::string                run_id_;    ///< The run.
  std::optional<std::string> outcome_{}; ///< How it ended (`completed`, `needs_session`, ...), or nothing while it runs.
};

/// What the operations act on. The operations of one process share it, and whatever runs them does so on one thread, so
/// none of it needs locking.
export struct services {
  session::host*                                         terminal_{}; ///< The terminal, behind the ownership guard.
  host::codex::session_index*                            sessions_{}; ///< The host's sessions folder.
  std::function<std::chrono::system_clock::time_point()> now_{[] { return std::chrono::system_clock::now(); }}; ///< The clock.
  timing                                                 timing_{};              ///< Delays and bounds.
  std::string                                            backend_name_{"herdr"}; ///< Recorded with each launch.
  /// Records each chat a launch binds; none in unit tests.
  std::function<std::expected<void, std::string>(launched_chat const&)> bind_chat_{};
  /// Claude Code chats (architecture 3.4): where each chat's hook settings file and spool are written.
  std::filesystem::path claude_dir_{};
  /// The command a Claude hook runs, up to `--spool`, such as `'/path/impulsor' claude-hook`.
  std::string claude_hook_command_{};
  /// Each run's workspace, created at its first launch. Held in memory until the impulsor tables arrive (G6).
  std::map<std::string, std::string, std::less<>> workspaces_{};

  // ---- The machine around the chats (architecture 3.13) ----

  /// The campaign this process runs. `release` acts on it alone.
  std::string campaign_{};
  /// The campaign's fixture, locked by the run: the only folder `fixture` and `host_config` act on.
  std::filesystem::path fixture_{};
  /// Codex's settings (`$CODEX_HOME/config.toml`).
  std::filesystem::path codex_config_{};
  /// Claude Code's settings (`~/.claude.json`).
  std::filesystem::path claude_config_{};
  /// Where each settings file's original is copied before its first change in the campaign.
  std::filesystem::path backups_{};
  /// Reads this user's process table.
  std::function<std::expected<std::vector<host::machine::process>, std::string>()> processes_{};
  /// The runs of a campaign, oldest first.
  std::function<std::expected<std::vector<earlier_run>, std::string>(std::string_view campaign)> campaign_runs_{};
  /// Every chat still registered, in any run (R13).
  std::function<std::expected<std::vector<launched_chat>, std::string>()> all_registered_chats_{};
  /// The chats a run launched that are still registered.
  std::function<std::expected<std::vector<launched_chat>, std::string>(std::string_view run_id)> registered_chats_{};
  /// Lets the ownership guard close a workspace an earlier run created, once its label was checked.
  std::function<void(std::string_view workspace_id)> adopt_workspace_{};
  /// Lets the ownership guard touch one pane of an earlier run's workspace, once its chat was checked (architecture 3.9).
  std::function<void(std::string_view workspace_id, std::string_view pane_id)> adopt_pane_{};
  /// Releases a campaign: its chats and its fixture lock.
  std::function<std::expected<std::size_t, std::string>(std::string_view campaign)> release_campaign_{};
};

/// Where an operation records effect evidence. A send records its intent before it types anything and its outcome
/// once known, so a crash in between is classified `ambiguous_start` and settled from the host log, never resent.
export struct evidence_hooks {
  /// Records the intent; a failure stops the send before anything is typed.
  std::function<std::expected<void, std::string>(std::string const& content_json)> intent_{};
  /// Records the terminal outcome.
  std::function<std::expected<void, std::string>(std::string const& content_json)> outcome_{};
};

/// One operation call.
export struct request {
  std::string run_id_;      ///< The run that scheduled it.
  std::string command_key_; ///< The scenario's step ID.
  std::string input_json_;  ///< Its input.
};

/// How an operation finished. The engine adapter maps it one to one onto the engine's execution status.
export enum class result_status : std::uint8_t {
  succeeded, ///< A result: an expected stop is a success too, carrying its outcome.
  failed,    ///< A failure no retry could fix: malformed input, or a `stop`.
};

/// How an operation ended, in terms no engine type appears in.
export struct result {
  result_status              status_{};        ///< Whether it succeeded.
  std::optional<std::string> result_json_{};   ///< For a success, the result's JSON.
  std::string                error_class_{};   ///< For a failure, its stable class.
  std::string                error_message_{}; ///< For a failure, its one-line diagnostic.
  std::optional<std::string> error_json_{};    ///< For a failure, its structured JSON.
};

/// What one `advance` decided.
export struct step {
  std::optional<result>     done_;   ///< The result, once finished.
  std::chrono::milliseconds wait_{}; ///< Otherwise, the delay before the next round.
};

/// One operation in progress.
export class operation {
public:
  /// Destroys the operation.
  virtual ~operation() = default;

  /// Does one round: a few backend and host reads, at most one thing typed.
  /// @return The result, or the delay before the next round.
  virtual auto advance() -> step = 0;

protected:
  /// Constructs the base.
  operation() = default;
  /// Copies the base.
  operation(operation const&) = default;
  /// Moves the base.
  operation(operation&&) = default;
  /// Copies the base.
  /// @return This operation.
  auto operator=(operation const&) -> operation& = default;
  /// Moves the base.
  /// @return This operation.
  auto operator=(operation&&) -> operation& = default;
};

/// An operation that fails at once with `invalid_input`, for a call that cannot start.
export class refused final : public operation {
  std::string _message;

public:
  /// Refuses with @p message.
  /// @param message The one-line diagnostic.
  explicit refused(std::string message);

  /// Fails with `invalid_input` and the message.
  /// @return The failed result.
  auto advance() -> step override;
};

/// A successful result.
/// @param result_json The result's JSON.
/// @return A succeeded result carrying it.
export auto succeed(std::string result_json) -> result;

/// The result of a call whose input did not parse: a failure with class `invalid_input`.
/// @param message The one-line diagnostic.
/// @return A failed result.
export auto invalid_input(std::string message) -> result;

/// Starts an operation. Malformed input gives an operation whose first `advance` fails with `invalid_input`. A release
/// refuses without a terminal; a launch, send, await_turn, capture or await_quiet refuses without a terminal or a host
/// reader; a fixture or host_config step has no guard.
/// @param which The operation.
/// @param call The call.
/// @param with The services, which must outlive the operation.
/// @param hooks Where to record effect evidence.
/// @return The operation.
export auto start(kind which, request call, services& with, evidence_hooks hooks = {}) -> std::unique_ptr<operation>;

// ---- Pure parts, exported for their tests ---------------------------------------------------------------------

/// The approval overlay texts of Codex 0.172.0, exactly (handoff section 7). A fallback only: replies can quote them.
export inline constexpr std::array<std::string_view, 7> overlay_texts{
    "Would you like to run the following command?",
    "Would you like to make the following edits?",
    "Would you like to grant these permissions?",
    "Would you like to send input to",
    "Yes, just this once",
    "Yes, and don't ask again for",
    "No, and tell Codex what to do differently",
};

/// The dialog texts of Claude Code 2.1.335 that wait for a person, exactly: its folder-trust dialog's first option.
/// A launch never accepts one; it is reported like an approval overlay.
export inline constexpr std::array<std::string_view, 1> claude_dialog_texts{
    "Yes, I trust this folder",
};

/// Finds an approval overlay or a Codex or Claude Code trust dialog on a screen.
/// @param screen The visible screen.
/// @return The first overlay text found, or nothing.
export auto find_overlay(std::string_view screen) -> std::optional<std::string_view>;

/// What Codex's `/status` screen showed (addendum 7).
export struct status_screen {
  bool                       found_{};       ///< An `OpenAI Codex` status block was on the screen.
  bool                       server_{};      ///< It names the expected server, such as `Local background server`.
  bool                       directory_{};   ///< It names the fixture directory.
  bool                       permissions_{}; ///< It shows the expected permissions, such as `Workspace (Ask for approval)`.
  std::optional<std::string> session_;       ///< The `Session:` UUID: the chat's thread.
  /// Its `Server`, `Model`, `Directory`, `Permissions` and `Session` lines. Account lines are never kept (R14).
  std::vector<std::string> lines_;
};

/// Reads the last `/status` block on a screen.
/// @param text The screen, with scrollback.
/// @param directory The fixture directory.
/// @param server The expected server text.
/// @param permissions The expected permissions text.
/// @return What it showed; all false when no block is on the screen.
export auto parse_status_screen(std::string_view text, std::string_view directory, std::string_view server,
                                std::string_view permissions) -> status_screen;

/// Reads the creation time a UUIDv7 carries, the thread's creation time for a Codex thread ID.
/// @param uuid The UUID.
/// @return Its time, or nothing when it isn't a version-7 UUID.
export auto uuid_v7_time(std::string_view uuid) -> std::optional<std::chrono::system_clock::time_point>;

/// What the host log says about a send whose intent was recorded and whose outcome wasn't (`ambiguous_start`).
export struct send_finding {
  host::codex::send_outcome  outcome_{host::codex::send_outcome::pending}; ///< `opened`, `steered`, or `pending` (nothing).
  std::optional<std::string> turn_id_;                                     ///< For `opened`, the turn.
  bool                       rollout_{};                                   ///< Whether the thread's rollout was found at all.
};

/// Settles an ambiguous send from the host log: did a turn open after the recorded intent?
/// @param intent_json The intent record's content, as a send wrote it.
/// @param sessions The host's sessions folder.
/// @return What the host log shows, or why the intent couldn't be read.
export auto reconcile_send(std::string_view intent_json, host::codex::session_index& sessions)
    -> std::expected<send_finding, std::string>;

/// @cond internal
/// The positively identified tab of a Codex status modal. Unknown includes a cropped panel or nondefault key hints.
enum class status_tab : std::uint8_t { unknown, overview, configuration, session };

/// A status modal in a visible screen, with the fields read from its current tab.
struct status_modal {
  status_tab    tab_{status_tab::unknown};
  status_screen fields_;
};

/// Finds the status modal in the visible screen. A recognized title alone guards against typing, while identifying a
/// tab requires the tab bar, default navigation hints at the bottom, and that tab's field labels.
auto parse_status_modal(std::string_view visible, std::string_view directory, std::string_view server,
                        std::string_view permissions) -> std::optional<status_modal>;

// Not exported: each operation's starter, defined in its own implementation unit.
auto start_launch(request call, services& with) -> std::unique_ptr<operation>;
auto start_send(request call, services& with, evidence_hooks hooks) -> std::unique_ptr<operation>;
auto start_await_turn(request call, services& with) -> std::unique_ptr<operation>;
auto start_capture(request call, services& with) -> std::unique_ptr<operation>;
auto start_await_quiet(request call, services& with) -> std::unique_ptr<operation>;
auto start_fixture(request call, services& with) -> std::unique_ptr<operation>;
auto start_host_config(request call, services& with) -> std::unique_ptr<operation>;
auto start_release(request call, services& with) -> std::unique_ptr<operation>;
/// @endcond

} // namespace impulsor::driver
