/// @file
/// @brief The terminal backend: workspaces, tabs and panes, prompts, screens, agent status and processes (architecture 3.3).
///
/// Activities reach the terminal only through `terminal`. `herdr` (impulsor.backend.herdr) is the real one; `fake`
/// here is scripted for tests. `owned` wraps either and refuses to touch anything the run didn't create (handoff
/// section 9: never touch tabs or workspaces the tool didn't create). Every failure is a value: a backend that
/// can't be reached or answers wrongly is a `driver_error`, never an exception.
///
/// Nothing here answers anything. A backend sends what an activity asks it to send; deciding never to answer an
/// approval is the activities' rule, and herdr's `blocked` status is reported here as it is.
export module impulsor.backend;

import std;

namespace impulsor::backend {

/// An agent's status as herdr reports it. Advisory: it lagged the host once, and it reports `done`, not `idle`,
/// after a turn (architecture 3.4); the host wins for timing.
export enum class agent_status : std::uint8_t {
  idle,    ///< Waiting for input.
  working, ///< Busy.
  blocked, ///< Waiting on the person: an approval or a question.
  done,    ///< Finished a turn.
  unknown, ///< No agent, or herdr can't tell.
};

/// Returns the status's name, as herdr spells it.
/// @param status The status.
/// @return `idle`, `working`, `blocked`, `done` or `unknown`.
export auto to_string(agent_status status) noexcept -> std::string_view;

/// Parses a status name.
/// @param text herdr's spelling.
/// @return The status, or nothing for a name this build doesn't know.
export auto parse_agent_status(std::string_view text) -> std::optional<agent_status>;

/// Whether an agent with this status is ready for input: `idle` or `done` (the prototype's launch rule).
/// @param status The status.
/// @return Whether it is ready.
export constexpr auto ready(agent_status status) noexcept -> bool {
  return status == agent_status::idle || status == agent_status::done;
}

/// Which part of a pane's screen to read.
export enum class read_source : std::uint8_t {
  visible,          ///< The visible screen.
  recent,           ///< The visible screen and recent scrollback, as wrapped on screen.
  recent_unwrapped, ///< The same, with wrapped lines joined.
};

/// Returns the source's name, as herdr spells it.
/// @param source The source.
/// @return `visible`, `recent` or `recent_unwrapped`.
export auto to_string(read_source source) noexcept -> std::string_view;

/// What went wrong.
export enum class error_kind : std::uint8_t {
  unreachable,          ///< The backend couldn't be reached: no socket, a refused connection, a timeout.
  not_owned,            ///< The target wasn't created by this run, so it is never touched.
  rejected,             ///< The backend answered with an error (`code_` and `message_` are its own).
  protocol,             ///< The backend's answer wasn't what its protocol promises.
  unsupported_protocol, ///< The backend speaks a protocol version this build wasn't checked against.
  unsupported,          ///< The backend can't do what was asked, such as a resize through herdr's adapter.
};

/// Returns the kind's name.
/// @param kind The kind.
/// @return Its name, such as `not_owned`.
export auto to_string(error_kind kind) noexcept -> std::string_view;

/// A backend failure.
export struct error {
  error_kind  kind_{error_kind::protocol}; ///< What went wrong.
  std::string code_;                       ///< The backend's own error code, for `rejected`.
  std::string message_;                    ///< What happened, for logs.
};

/// A backend result.
export template <class T> using result = std::expected<T, error>;

/// What the backend says about itself.
export struct server_info {
  std::string   version_;  ///< Its release, such as `0.8.2`.
  std::uint32_t protocol_; ///< Its API protocol version.
};

/// A workspace and the tab and pane it was created with.
export struct workspace {
  std::string workspace_id_; ///< The workspace.
  std::string tab_id_;       ///< Its first tab.
  std::string pane_id_;      ///< That tab's pane.
};

/// A tab and its pane.
export struct tab {
  std::string workspace_id_; ///< The workspace holding it.
  std::string tab_id_;       ///< The tab.
  std::string pane_id_;      ///< Its pane.
};

/// Text read from a pane.
export struct screen {
  std::string   pane_id_;   ///< The pane.
  read_source   source_;    ///< What was read.
  std::string   text_;      ///< The text, without ANSI sequences.
  std::uint64_t revision_;  ///< The pane's revision when read.
  bool          truncated_; ///< Whether the text was cut to the line limit.
};

/// A pane's agent, if it hosts one.
export struct agent_state {
  std::string                pane_id_; ///< The pane.
  std::optional<std::string> agent_;   ///< The agent herdr detected, such as `codex`, or nothing.
  agent_status               status_;  ///< Its status.
};

/// One foreground process of a pane.
export struct process {
  std::uint32_t              pid_;  ///< Process ID.
  std::string                name_; ///< Process name.
  std::vector<std::string>   argv_; ///< Its argument vector, when herdr could read it.
  std::optional<std::string> cwd_;  ///< Its working directory, when herdr could read it.
};

/// A pane's processes (the launch check wants exactly one foreground agent process).
export struct processes {
  std::string                  pane_id_;    ///< The pane.
  std::optional<std::uint32_t> shell_pid_;  ///< The pane's shell.
  std::vector<process>         foreground_; ///< Its foreground process group.
};

/// A terminal backend. Panes, tabs and workspaces are named by the IDs the backend gave them.
export class terminal {
public:
  /// Destroys the backend.
  virtual ~terminal() = default;

  /// Returns what the backend says about itself; reaching it at all is the check.
  /// @return The server's version and protocol, or why it couldn't be reached.
  virtual auto ping() -> result<server_info> = 0;

  /// Creates a workspace with one tab, without focusing it.
  /// @param label The workspace's label.
  /// @param cwd The first pane's working directory.
  /// @return The workspace, its tab and pane.
  virtual auto create_workspace(std::string_view label, std::filesystem::path const& cwd) -> result<workspace> = 0;

  /// Creates a tab in a workspace, without focusing it.
  /// @param workspace_id The workspace.
  /// @param label The tab's label.
  /// @param cwd The pane's working directory.
  /// @return The tab and its pane.
  virtual auto create_tab(std::string_view workspace_id, std::string_view label, std::filesystem::path const& cwd)
      -> result<tab> = 0;

  /// Closes a tab and whatever runs in it.
  /// @param tab_id The tab.
  /// @return Success, or why not.
  virtual auto close_tab(std::string_view tab_id) -> result<void> = 0;

  /// Closes a workspace and everything in it.
  /// @param workspace_id The workspace.
  /// @return Success, or why not.
  virtual auto close_workspace(std::string_view workspace_id) -> result<void> = 0;

  /// Returns a workspace's label, so a later run can check a workspace is still the one it recorded.
  /// @param workspace_id The workspace.
  /// @return Its label, or `rejected` when it doesn't exist.
  virtual auto workspace_label(std::string_view workspace_id) -> result<std::string> = 0;

  /// Types a command line into a pane's shell and presses Enter: how a chat is launched, with the exact command
  /// line (prototype finding 1: never a launcher that may add arguments).
  /// @param pane_id The pane.
  /// @param command The command line.
  /// @return Success, or why not.
  virtual auto run(std::string_view pane_id, std::string_view command) -> result<void> = 0;

  /// Types text into a pane without pressing Enter.
  /// @param pane_id The pane.
  /// @param text The text.
  /// @return Success, or why not.
  virtual auto send_text(std::string_view pane_id, std::string_view text) -> result<void> = 0;

  /// Presses keys in a pane, such as `enter`.
  /// @param pane_id The pane.
  /// @param keys The keys, in order.
  /// @return Success, or why not.
  virtual auto send_keys(std::string_view pane_id, std::span<std::string const> keys) -> result<void> = 0;

  /// Submits a prompt to the agent in a pane.
  /// @param pane_id The pane.
  /// @param text The prompt.
  /// @return Success, or why not. Success means the backend accepted it, not that the host received it: the host
  /// confirms a send (requirement R1).
  virtual auto prompt(std::string_view pane_id, std::string_view text) -> result<void> = 0;

  /// Reads a pane's screen.
  /// @param pane_id The pane.
  /// @param source What to read.
  /// @param lines At most this many lines, or the backend's default.
  /// @return The text.
  virtual auto read(std::string_view pane_id, read_source source, std::optional<std::uint32_t> lines) -> result<screen> = 0;

  /// Returns a pane's agent and its status.
  /// @param pane_id The pane.
  /// @return The agent, or `unknown` with no agent.
  virtual auto agent(std::string_view pane_id) -> result<agent_state> = 0;

  /// Returns a pane's processes.
  /// @param pane_id The pane.
  /// @return Its shell and foreground processes.
  virtual auto process_info(std::string_view pane_id) -> result<processes> = 0;

protected:
  /// Constructs the base.
  terminal() = default;
  /// Copies the base.
  terminal(terminal const&) = default;
  /// Moves the base.
  terminal(terminal&&) = default;
  /// Copies the base.
  /// @return This backend.
  auto operator=(terminal const&) -> terminal& = default;
  /// Moves the base.
  /// @return This backend.
  auto operator=(terminal&&) -> terminal& = default;
};

/// Wraps a backend so that only what this run created can be touched (handoff section 9). Workspaces and tabs it
/// creates, and their panes, are recorded; every other call names a recorded target or fails `not_owned` without
/// reaching the backend. `ping` is always allowed. Closing forgets what was closed.
export class owned final : public terminal {
  terminal&                                       _inner;
  std::map<std::string, std::string, std::less<>> _tabs;  // tab -> workspace
  std::map<std::string, std::string, std::less<>> _panes; // pane -> tab
  std::set<std::string, std::less<>>              _workspaces;

  [[nodiscard]] auto require_pane(std::string_view pane_id) const -> result<void>;

public:
  /// Wraps @p inner, which must outlive this object.
  /// @param inner The backend.
  explicit owned(terminal& inner);

  /// Returns whether a pane was created through this object and is still open.
  /// @param pane_id The pane.
  /// @return Whether it may be touched.
  [[nodiscard]] auto owns_pane(std::string_view pane_id) const -> bool;

  /// Takes over a workspace an earlier run of the campaign created, after its label was checked against the run's
  /// records: it can then be closed. Reading a label is allowed for any workspace; nothing else is.
  /// @param workspace_id The workspace.
  auto adopt(std::string_view workspace_id) -> void;

  /// Takes over one pane of a workspace an earlier run of the campaign created, after the workspace's label and the
  /// pane's chat were checked against the run's records (architecture 3.9): the pane can then be read, typed into and
  /// watched, as if this object had opened it. Nothing else in that workspace can be touched until it is adopted.
  /// @param workspace_id The workspace.
  /// @param pane_id The pane.
  auto adopt_pane(std::string_view workspace_id, std::string_view pane_id) -> void;

  auto ping() -> result<server_info> override;
  auto create_workspace(std::string_view label, std::filesystem::path const& cwd) -> result<workspace> override;
  auto create_tab(std::string_view workspace_id, std::string_view label, std::filesystem::path const& cwd)
      -> result<tab> override;
  auto close_tab(std::string_view tab_id) -> result<void> override;
  auto close_workspace(std::string_view workspace_id) -> result<void> override;
  auto workspace_label(std::string_view workspace_id) -> result<std::string> override;
  auto run(std::string_view pane_id, std::string_view command) -> result<void> override;
  auto send_text(std::string_view pane_id, std::string_view text) -> result<void> override;
  auto send_keys(std::string_view pane_id, std::span<std::string const> keys) -> result<void> override;
  auto prompt(std::string_view pane_id, std::string_view text) -> result<void> override;
  auto read(std::string_view pane_id, read_source source, std::optional<std::uint32_t> lines) -> result<screen> override;
  auto agent(std::string_view pane_id) -> result<agent_state> override;
  auto process_info(std::string_view pane_id) -> result<processes> override;
};

/// A scripted backend for tests: it creates IDs (`w1`, `t1`, `p1`, ...), keeps a log of every call, and answers
/// reads, statuses and process lists from scripts. A scripted sequence is consumed one answer per call, and its last
/// answer repeats. Nothing is ever started.
export class fake final : public terminal {
  std::vector<std::string>                                                _calls;
  std::map<std::string, std::deque<std::string>, std::less<>>             _screens;
  std::map<std::string, std::deque<std::string>, std::less<>>             _source_screens; // "pane source" -> screens
  std::map<std::string, std::deque<agent_state>, std::less<>>             _agents;
  std::map<std::string, processes, std::less<>>                           _processes;
  std::map<std::string, std::deque<error>, std::less<>>                   _failures;
  std::map<std::string, std::pair<std::string, std::string>, std::less<>> _open_panes; // pane -> tab, workspace
  std::map<std::string, std::string, std::less<>>                         _labels;     // workspace -> label
  std::map<std::string, std::vector<std::function<void()>>, std::less<>>  _reactions;  // "method pane" -> actions
  server_info                                                             _server{.version_ = "fake", .protocol_ = 0};
  std::size_t                                                             _next{1};

  auto               log(std::string entry) -> void;
  auto               take_failure(std::string_view method) -> std::optional<error>;
  auto               react(std::string_view method, std::string_view pane_id) -> void;
  [[nodiscard]] auto require_open(std::string_view pane_id) const -> result<void>;

public:
  /// Returns every call so far, one line each, such as `prompt p1 Continue.`.
  /// @return The calls, in order.
  [[nodiscard]] auto calls() const noexcept -> std::span<std::string const> {
    return _calls;
  }

  /// Sets what `ping` answers.
  /// @param server The answer.
  auto set_server(server_info server) -> void;

  /// Appends screens that successive `read`s of @p pane_id return, whatever the source.
  /// @param pane_id The pane.
  /// @param texts The screens, in order; the last one repeats.
  auto script_screens(std::string_view pane_id, std::vector<std::string> texts) -> void;

  /// Appends screens that successive `read`s of @p pane_id from @p source return, ahead of the screens scripted for
  /// every source.
  /// @param pane_id The pane.
  /// @param source The source they answer.
  /// @param texts The screens, in order; the last one repeats.
  auto script_screens(std::string_view pane_id, read_source source, std::vector<std::string> texts) -> void;

  /// Appends statuses that successive `agent` calls for @p pane_id return.
  /// @param pane_id The pane.
  /// @param agent The agent's name, or nothing.
  /// @param statuses The statuses, in order; the last one repeats.
  auto script_agent(std::string_view pane_id, std::optional<std::string> agent, std::vector<agent_status> statuses) -> void;

  /// Sets what `process_info` returns for a pane.
  /// @param info The processes; `pane_id_` names the pane.
  auto script_processes(processes info) -> void;

  /// Makes the next call of @p method (such as `prompt`) fail with @p failure, without effect.
  /// @param method The method's name.
  /// @param failure The error.
  auto fail_next(std::string_view method, error failure) -> void;

  /// Runs @p action after each later successful `run` or `prompt` (@p method) in @p pane_id, as the agent there would
  /// react to it: a test scripts what the agent shows, or writes to its host log, at the moment it happens.
  /// @param method `run` or `prompt`.
  /// @param pane_id The pane.
  /// @param action What happens; it may script this fake.
  auto on_call(std::string_view method, std::string_view pane_id, std::function<void()> action) -> void;

  /// Gives a workspace another label, as herdr does when it reuses a closed workspace's ID for a new one.
  /// @param workspace_id The workspace.
  /// @param label Its new label.
  auto set_workspace_label(std::string_view workspace_id, std::string label) -> void;

  auto ping() -> result<server_info> override;
  auto create_workspace(std::string_view label, std::filesystem::path const& cwd) -> result<workspace> override;
  auto create_tab(std::string_view workspace_id, std::string_view label, std::filesystem::path const& cwd)
      -> result<tab> override;
  auto close_tab(std::string_view tab_id) -> result<void> override;
  auto close_workspace(std::string_view workspace_id) -> result<void> override;
  auto workspace_label(std::string_view workspace_id) -> result<std::string> override;
  auto run(std::string_view pane_id, std::string_view command) -> result<void> override;
  auto send_text(std::string_view pane_id, std::string_view text) -> result<void> override;
  auto send_keys(std::string_view pane_id, std::span<std::string const> keys) -> result<void> override;
  auto prompt(std::string_view pane_id, std::string_view text) -> result<void> override;
  auto read(std::string_view pane_id, read_source source, std::optional<std::uint32_t> lines) -> result<screen> override;
  auto agent(std::string_view pane_id) -> result<agent_state> override;
  auto process_info(std::string_view pane_id) -> result<processes> override;
};

} // namespace impulsor::backend
