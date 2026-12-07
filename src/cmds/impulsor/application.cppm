/// @file
/// @brief Assembles the `impulsor` command tree: `version`, `run`, `doctor` and `release` (docs/cli.md).
///
/// `run` builds a scenario's bundle source from the embedded library, starts it as an engine run with the impulsor
/// activities registered over the terminal backend, waits for it, records it in impulsor's tables, and exits with
/// its outcome's code (docs/cli.md). What the commands act on comes from an `environment`, so the tests drive them over
/// the fake backend.
export module impulsor.cmd.impulsor.application;

import std;
import centurion.engine.cli;
import centurion.engine.runtime;
import centurion.engine.store;
import impulsor.activities;
import impulsor.backend;
import impulsor.host.machine;
import impulsor.session;
import impulsor.store;

namespace impulsor::cmd::impulsor {

/// The Lua host surface scenarios are written against: the engine's safe standard library, `json` and `regex`
/// (engine gap G1, ADR-0007 and ADR-0008).
export inline constexpr std::string_view scenario_engine_version = "lua-5.5-v5";

/// What this build offers a tool that drives sessions through it, by stable name, so the tool can refuse a build that
/// lacks one. A name is never reused for another meaning; a release that adds one raises the minor version.
///
/// - `chats-outlive-runs`: whatever a run's outcome, its chats stay open and registered until `impulsor release`
///   closes the campaign; an ended run is never an ended chat (architecture 3.8).
/// - `reuse-chat`: a run with `resume.bindings_of` reuses a Claude Code chat an earlier run of the campaign left open,
///   after checking it is still that chat (architecture 3.9).
/// - `capture-input-ready`: `capture` says whether a Claude Code chat waits at its input box, and reports a showing
///   prompt as `blocked` without answering it.
/// - `session-scenarios`: the generic launch, send and capture scenarios in `scenarios/session/`.
/// - `claude-trust-dialog`: Claude Code's folder-trust dialog stops a launch as `blocked`; it is never accepted.
export inline constexpr std::array<std::string_view, 5> capabilities{
    "chats-outlive-runs", "reuse-chat", "capture-input-ready", "session-scenarios", "claude-trust-dialog",
};

/// Returns impulsor's release version.
/// @return `major.minor.patch`, from the top-level `project(VERSION)`.
export auto version() -> std::string_view;

/// What the commands act on.
export struct environment {
  /// Opens the terminal backend; herdr over its socket in production. The result may be shared between runs.
  std::function<std::expected<std::shared_ptr<backend::terminal>, std::string>()> open_terminal_{};
  /// The host's sessions folder (`~/.codex/sessions`).
  std::filesystem::path sessions_{};
  /// How far back the session index looks; nothing for every day folder.
  std::optional<std::chrono::seconds> sessions_max_age_{std::chrono::hours{48}};
  /// The activities' delays and bounds.
  activities::timing timing_{};
  /// The default database: `$IMPULSOR_DATABASE`, else `impulsor.db` in the data folder. Empty: `impulsor.db` here.
  std::filesystem::path database_{};
  /// The data folder `setup` creates: `impulsor` in `$XDG_DATA_HOME` or `~/.local/share` (see data_folder()).
  std::filesystem::path data_dir_{};
  /// Where `setup` links `impulsor`: `$XDG_BIN_HOME` or `~/.local/bin`.
  std::filesystem::path bin_dir_{};
  /// This binary's own path, for `setup`.
  std::function<std::optional<std::filesystem::path>()> executable_{};
  /// Reads standard input whole, for `claude-hook`.
  std::function<std::string()> read_input_{};
  /// Reads an environment variable, for `${NAME}` in a scenario's configuration.
  std::function<std::optional<std::string>(std::string_view)> variable_{};
  /// Codex's settings (`$CODEX_HOME/config.toml`), which campaign steps may change (architecture 3.13).
  std::filesystem::path codex_config_{};
  /// Claude Code's settings (`$CLAUDE_CONFIG_DIR/.claude.json` or `~/.claude.json`).
  std::filesystem::path claude_config_{};
  /// Reads this user's process table.
  std::function<std::expected<std::vector<host::machine::process>, std::string>()> processes_{};
  /// Opens a process-local session host. Empty when the build has no local backend.
  std::function<std::unique_ptr<session::host>()> open_local_{};
};

/// The environment of the installed binary: herdr at `$HERDR_SOCKET_PATH` or `~/.config/herdr/herdr.sock`, and
/// Codex's sessions under `$CODEX_HOME` or `~/.codex`.
/// @return The environment.
export auto production_environment() -> environment;

/// How a run ended, from its engine record (architecture 3.5).
/// @param run The engine run, once settled.
/// @return The outcome and its reason.
export auto run_outcome(centurion::engine::store::workflow_run const& run) -> std::pair<store::outcome, std::string>;

/// The most result bytes one activity attempt may return: a capture reads the screen and the scrollback, two herdr
/// answers of at most 16 MiB each, and its JSON result may escape them. The engine refuses a larger result as
/// `result_exceeds_reservation` (engine ADR-0012 and ADR-0024).
export inline constexpr std::uint64_t largest_capture_bytes = std::uint64_t{64} << 20U;

/// The live activity attempts a scenario run may hold. A run calls its activities one at a time, so this only leaves
/// room for attempts a lost worker left uncertain.
export inline constexpr std::uint64_t scenario_activity_concurrency = 4;

/// The resource budget `impulsor run` gives each scenario run (engine ADR-0012). Each attempt reserves
/// `result_bytes / activity_concurrency` for its result, which must hold `largest_capture_bytes`; the engine's
/// compiled default (1 MiB of results for the whole run, 256 KiB an attempt) does not hold one scrollback read.
/// Input bytes, the canonical inputs of every attempt, grow with the run's sends. Evidence keeps the engine's
/// default: each completion records one byte.
/// @param attempts Activity attempts the run may make.
/// @param deadline How long the run may take.
/// @return The budget.
export auto scenario_budget(std::uint64_t attempts, std::chrono::milliseconds deadline) -> centurion::engine::runtime::run_budget;

/// Fills `${NAME}` placeholders in a configuration from @p values, then from @p variable.
/// @param text The configuration.
/// @param values Values given on the command line.
/// @param variable Environment lookup.
/// @return The text, or the first name that has no value.
export auto fill_placeholders(std::string_view text, std::map<std::string, std::string, std::less<>> const& values,
                              std::function<std::optional<std::string>(std::string_view)> const& variable)
    -> std::expected<std::string, std::string>;

/// The data folder under a data home: `impulsor`, or `planar-impulsor` when only that one exists, as made before the
/// rename to impulsor (2026-12-05).
/// @param data_home `$XDG_DATA_HOME`, or `~/.local/share`.
/// @return The folder; it need not exist.
export auto data_folder(std::filesystem::path const& data_home) -> std::filesystem::path;

/// Builds the application.
/// @param env What the commands act on.
/// @return The application, or the first registration failure.
export auto make_application(environment env = production_environment())
    -> std::expected<centurion::engine::cli::application, std::string>;

} // namespace impulsor::cmd::impulsor
