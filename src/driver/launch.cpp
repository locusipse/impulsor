/**
 * @file
 * @brief Implements `impulsor.launch`: open a tab in the run's workspace, start the agent, wait for it to be ready,
 * precheck it through `/status` and the pane's processes, and bind its thread (architecture 3.2, addendum 7, R2).
 * @see impulsor.driver
 */
module;

#include <glaze/json.hpp>

module impulsor.driver;

import :support;
import impulsor.backend;
import impulsor.host.claude;
import impulsor.host.machine;
import impulsor.session;
import std;

/// @cond internal
// The JSON shapes have module linkage, not internal: glaze can't reflect a type without linkage.
namespace impulsor::driver {

/// An earlier run's chat to reuse instead of launching one (architecture 3.9).
struct reuse_ref {
  std::string run_id_; ///< The run that launched it, in this campaign.
  std::string chat_;   ///< Its label in that run.
};

struct launch_input {
  std::string                 label_;
  std::string                 cwd_;
  std::string                 command_;
  std::string                 agent_{"codex"};
  std::string                 server_{"Local background server"};
  std::string                 permissions_{"Workspace (Ask for approval)"};
  std::optional<std::int64_t> ready_timeout_ms_;
  bool                        grade_{true};       ///< False for a probe: its threads are excluded from grading (docs/cli.md).
  bool                        only_registered_{}; ///< R13: no agent works in the fixture unless a run registered it.
  bool                        no_children_{};     ///< The agent has no child processes once it is ready.
  std::vector<std::string>    plugins_disabled_;  ///< R21: Codex plugins its settings must have switched off.
  std::optional<glz::generic> settings_{};        ///< Claude: more settings for the chat's own file, beside the hooks.
  std::optional<reuse_ref>    reuse_{};           ///< Reuse an earlier run's chat after checking it (architecture 3.9).
};

struct seen_process {
  std::int64_t pid_{};
  std::string  command_;
};

struct precheck_record {
  bool                     status_screen_{}; ///< A `/status` block was read.
  bool                     server_{};
  bool                     directory_{};
  bool                     permissions_{};
  bool                     cwd_{};         ///< The agent process runs in the fixture.
  bool                     one_process_{}; ///< Exactly one foreground agent process.
  bool                     thread_time_{}; ///< The thread was created between launch and ready.
  std::uint32_t            status_reads_{};
  std::vector<std::string> lines_;
  // R13 and R21, when the scenario asks for them: what was read, so a grader sees the evidence, not only the verdict.
  std::optional<std::vector<std::int64_t>>   registered_{};     ///< The registered chats' agent processes.
  std::optional<std::vector<seen_process>>   fixture_agents_{}; ///< Agent processes working in the fixture.
  std::optional<std::vector<std::int64_t>>   strays_{};         ///< Those no run registered.
  std::optional<std::vector<seen_process>>   children_{};       ///< The agent's child processes.
  std::optional<std::map<std::string, bool>> plugins_{};        ///< Each required plugin's `enabled`, if named.
};

struct backend_record {
  std::string   name_;
  std::string   version_;
  std::uint32_t protocol_{};
};

struct launch_result {
  std::string                   outcome_;
  std::optional<std::string>    reason_;
  std::string                   label_;
  bool                          grade_{true};
  std::optional<std::string>    workspace_id_;
  std::optional<std::string>    tab_id_;
  std::optional<std::string>    pane_id_;
  std::string                   command_;
  std::string                   cwd_;
  std::optional<std::int64_t>   launched_at_ms_;
  std::optional<std::int64_t>   ready_at_ms_;
  std::optional<std::uint32_t>  pid_;
  std::vector<std::string>      argv_;
  std::optional<std::string>    process_cwd_;
  std::optional<std::string>    thread_id_;
  std::optional<std::string>    host_;       ///< `claude` for a Claude Code chat; absent for Codex.
  std::optional<std::string>    spool_;      ///< A Claude chat's hook spool.
  std::optional<std::string>    transcript_; ///< A Claude chat's transcript.
  std::optional<std::string>    model_;      ///< A Claude chat's model, from SessionStart.
  std::optional<std::int64_t>   thread_created_at_ms_;
  precheck_record               precheck_;
  std::optional<backend_record> backend_;
  std::optional<blocked_info>   blocked_;
  std::optional<watch_record>   watch_;
  std::optional<std::string>    capture_;
  std::optional<std::string>    reused_from_; ///< The earlier run whose chat this launch reused (architecture 3.9).
};

} // namespace impulsor::driver

template <> struct glz::meta<impulsor::driver::reuse_ref> : impulsor::driver::underscore_keys<impulsor::driver::reuse_ref> {};
template <>
struct glz::meta<impulsor::driver::launch_input> : impulsor::driver::underscore_keys<impulsor::driver::launch_input> {};
template <>
struct glz::meta<impulsor::driver::seen_process> : impulsor::driver::underscore_keys<impulsor::driver::seen_process> {};
template <>
struct glz::meta<impulsor::driver::precheck_record> : impulsor::driver::underscore_keys<impulsor::driver::precheck_record> {};
template <>
struct glz::meta<impulsor::driver::backend_record> : impulsor::driver::underscore_keys<impulsor::driver::backend_record> {};
template <>
struct glz::meta<impulsor::driver::launch_result> : impulsor::driver::underscore_keys<impulsor::driver::launch_result> {};

namespace impulsor::driver {
namespace {

using std::chrono::milliseconds;

// Codex 0.174 paints the prompt above its status line and shortcut hint (the default composer snapshot).
auto visible_codex_composer(std::string_view visible) -> bool {
  auto bottom = std::array<std::string_view, 4>{};
  for (auto const piece : std::views::split(visible, '\n')) {
    auto       line  = std::string_view(piece.begin(), piece.end());
    auto const first = line.find_first_not_of(" \t\r");
    if (first != std::string_view::npos) {
      std::ranges::rotate(bottom, bottom.begin() + 1);
      bottom.back() = line.substr(first, line.find_last_not_of(" \t\r") - first + 1);
    }
  }
  return bottom.back().contains("? for shortcuts") &&
         std::ranges::any_of(std::span{bottom}.first<3>(),
                             [](std::string_view line) { return line == "›" || line.starts_with("› "); });
}

class launch_operation final : public operation {
  enum class phase : std::uint8_t {
    open,
    wait_ready,
    settle,
    status_text,
    status_enter,
    status_read,
    status_configuration,
    status_session,
    status_closed,
    claude_bind
  };

  launch_input                          _input;
  request                               _call;
  services*                             _services;
  phase                                 _phase{phase::open};
  bool                                  _status_submitted{};
  launch_result                         _result;
  std::optional<watcher>                _watcher;
  std::chrono::system_clock::time_point _launched_at;
  std::chrono::system_clock::time_point _ready_at;
  std::optional<host::claude::spool>    _spool;

  [[nodiscard]] auto claude() const -> bool {
    return _input.agent_ == "claude";
  }

  // A Claude chat gets its own hook settings file and spool, outside the fixture, and starts with --settings.
  auto claude_command() -> std::expected<std::string, std::string> {
    if (_services->claude_dir_.empty() || _services->claude_hook_command_.empty()) {
      return std::unexpected(std::string{"this process has no folder or hook command for Claude chats"});
    }
    auto error = std::error_code{};
    std::filesystem::create_directories(_services->claude_dir_, error);
    if (error) {
      return std::unexpected(std::format("cannot create {}: {}", _services->claude_dir_.string(), error.message()));
    }
    auto const stem     = std::format("{}-{}", _call.run_id_, _input.label_);
    auto const spool    = _services->claude_dir_ / (stem + ".spool.jsonl");
    auto const settings = _services->claude_dir_ / (stem + ".settings.json");
    auto text = host::claude::settings_json(std::format("{} --spool '{}'", _services->claude_hook_command_, spool.string()));
    // The scenario's own settings for the chat (such as a plugin switched off, a permission allowlist or an
    // environment variable) go in the same file. The hooks are impulsor's: a scenario can't replace them.
    if (_input.settings_) {
      if (!_input.settings_->is_object()) {
        return std::unexpected(std::string{"host.settings must be a JSON object"});
      }
      if (_input.settings_->get_object().contains("hooks")) {
        return std::unexpected(std::string{"host.settings can't set hooks: the chat's hooks are impulsor's"});
      }
      auto merged = glz::generic{};
      if (glz::read_json(merged, text)) {
        return std::unexpected(std::string{"cannot read the generated hook settings"});
      }
      for (auto const& [key, value] : _input.settings_->get_object()) {
        merged.get_object()[key] = value;
      }
      text = glz::write_json(merged).value_or(text);
    }
    auto out = std::ofstream(settings, std::ios::binary | std::ios::trunc);
    out << text;
    if (!out) {
      return std::unexpected(std::format("cannot write {}", settings.string()));
    }
    _result.spool_ = spool.string();
    _spool.emplace(spool);
    return std::format("{} --settings '{}'", _input.command_, settings.string());
  }

  [[nodiscard]] auto now() const -> std::chrono::system_clock::time_point {
    return _services->now_();
  }

  [[nodiscard]] auto visible_status_modal() const -> std::optional<status_modal> {
    auto const& visible = _watcher->last_screen();
    return visible && !claude() ? parse_status_modal(*visible, _input.cwd_, _input.server_, _input.permissions_) : std::nullopt;
  }

  [[nodiscard]] auto status_screen_is_sensitive() const -> bool {
    return _status_submitted || visible_status_modal().has_value();
  }

  auto finish(outcome how, std::optional<std::string> reason = std::nullopt) -> step {
    _result.outcome_ = std::string(to_string(how));
    _result.reason_  = std::move(reason);
    if (_watcher) {
      _result.watch_ = _watcher->record();
      if (how != outcome::ok) {
        // Once submitted, even a partly drawn status screen can show account data (R14).
        if (!status_screen_is_sensitive()) {
          _result.capture_ = _watcher->last_screen();
        } else if (_result.blocked_) {
          _result.blocked_->screen_ = _result.blocked_->matched_.value_or("");
        }
      }
    }
    return step{.done_ = succeed(write_result(_result)), .wait_ = {}};
  }

  auto wait(milliseconds delay) -> step {
    return step{.done_ = std::nullopt, .wait_ = delay};
  }

  // Watches before anything is typed (R7); a finding or a failure ends the launch.
  auto watched() -> std::optional<step> {
    auto const found = _watcher->check();
    if (found.error_) {
      return finish(outcome::driver_error, std::format("cannot watch the chat: {}", describe(*found.error_)));
    }
    if (found.blocked_) {
      _result.blocked_ = found.blocked_;
      return finish(outcome::blocked, std::format("chat {}: an approval or question is showing", _input.label_));
    }
    return std::nullopt;
  }

  // Whether a process is this chat's kind of agent: by argv[0], since Claude Code titles its process with its version.
  [[nodiscard]] auto agent_process(host::machine::process const& entry) const -> bool {
    return !entry.argv_.empty() && std::filesystem::path(entry.argv_.front()).filename() == _input.agent_;
  }

  static auto command_of(host::machine::process const& entry) -> std::string {
    auto text = std::string{};
    for (auto const& part : entry.argv_) {
      text += text.empty() ? part : " " + part;
    }
    return text;
  }

  // R21 and R13, before anything is created: the host's settings, and no agent in the fixture that no run registered.
  auto check_environment() -> std::optional<step> {
    if (!_input.plugins_disabled_.empty()) {
      auto in = std::ifstream(_services->codex_config_, std::ios::binary);
      if (_services->codex_config_.empty() || !in) {
        return finish(outcome::driver_error,
                      std::format("cannot read Codex's settings at {}", _services->codex_config_.string()));
      }
      auto const text    = std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
      auto       plugins = std::map<std::string, bool>{};
      auto       enabled = std::vector<std::string>{};
      for (auto const& name : _input.plugins_disabled_) {
        // A plugin the settings don't name isn't installed, so it can't load.
        if (auto const value = host::machine::codex_plugin_enabled(text, name)) {
          plugins.emplace(name, *value);
          if (*value) {
            enabled.push_back(name);
          }
        }
      }
      _result.precheck_.plugins_ = std::move(plugins);
      if (!enabled.empty()) {
        return finish(outcome::needs_session, std::format("chat {}: plugin {} is enabled in {}", _input.label_, enabled.front(),
                                                          _services->codex_config_.string()));
      }
    }
    if (_input.only_registered_) {
      if (!_services->processes_ || !_services->all_registered_chats_) {
        return finish(outcome::driver_error, "this process can't read the process table or the registered chats");
      }
      auto const table = _services->processes_();
      if (!table) {
        return finish(outcome::driver_error, std::format("cannot read the process table: {}", table.error()));
      }
      auto const chats = _services->all_registered_chats_();
      if (!chats) {
        return finish(outcome::driver_error, std::format("cannot read the registered chats: {}", chats.error()));
      }
      auto registered = std::vector<std::int64_t>{};
      for (auto const& chat : *chats) {
        if (chat.pid_) {
          registered.push_back(*chat.pid_);
        }
      }
      auto agents = std::vector<seen_process>{};
      auto strays = std::vector<std::int64_t>{};
      for (auto const& entry : *table) {
        if (!agent_process(entry) || !entry.cwd_ || !host::machine::within(*entry.cwd_, _input.cwd_)) {
          continue;
        }
        agents.push_back(seen_process{.pid_ = entry.pid_, .command_ = command_of(entry)});
        if (std::ranges::find(registered, entry.pid_) == registered.end()) {
          strays.push_back(entry.pid_);
        }
      }
      _result.precheck_.registered_     = registered;
      _result.precheck_.fixture_agents_ = std::move(agents);
      _result.precheck_.strays_         = strays;
      if (!strays.empty()) {
        return finish(outcome::needs_session,
                      std::format("chat {}: {} {} process(es) work in the fixture that no run registered, "
                                  "such as pid {}",
                                  _input.label_, strays.size(), _input.agent_, strays.front()));
      }
    }
    return std::nullopt;
  }

  // The agent's children, once it is ready: a fresh agent has none.
  auto check_children(std::int64_t pid) -> std::optional<step> {
    if (!_input.no_children_) {
      return std::nullopt;
    }
    if (!_services->processes_) {
      return finish(outcome::driver_error, "this process can't read the process table");
    }
    auto const table = _services->processes_();
    if (!table) {
      return finish(outcome::driver_error, std::format("cannot read the process table: {}", table.error()));
    }
    auto children = std::vector<seen_process>{};
    for (auto const& entry : *table) {
      if (entry.ppid_ == pid) {
        children.push_back(seen_process{.pid_ = entry.pid_, .command_ = command_of(entry)});
      }
    }
    _result.precheck_.children_ = children;
    if (!children.empty()) {
      return finish(outcome::needs_session,
                    std::format("chat {}: the {} process has {} child process(es), such as {:?}", _input.label_, _input.agent_,
                                children.size(), children.front().command_));
    }
    return std::nullopt;
  }

  // Architecture 3.9: binds an earlier run's chat, still open, to this run after checking it is the chat recorded: the run
  // is in this campaign, the chat is still registered to it, its workspace still carries that run's label, its pane
  // runs exactly one agent with the recorded pid in the directory asked for, and its spool's SessionStart names the
  // recorded session. Anything else stops with needs_session; nothing is opened, started or typed.
  auto reuse() -> step {
    auto const& from     = *_input.reuse_;
    auto&       terminal = *_services->terminal_;
    auto        server   = terminal.info();
    if (!server) {
      return finish(outcome::driver_error, std::format("the backend didn't answer: {}", describe(server.error())));
    }
    _result.backend_ =
        backend_record{.name_ = _services->backend_name_, .version_ = server->version_, .protocol_ = server->protocol_};
    _result.reused_from_ = from.run_id_;
    if (!claude()) {
      return finish(outcome::driver_error, std::format("chat {}: reuse is built for Claude Code chats only", _input.label_));
    }
    _result.host_ = "claude";
    if (!_services->campaign_runs_ || !_services->registered_chats_ || !_services->adopt_pane_ ||
        _services->claude_dir_.empty()) {
      return finish(outcome::driver_error, "this process can't read the campaign's runs and chats to reuse one");
    }
    auto const runs = _services->campaign_runs_(_services->campaign_);
    if (!runs) {
      return finish(outcome::driver_error, std::format("cannot read the campaign's runs: {}", runs.error()));
    }
    if (std::ranges::none_of(*runs, [&](earlier_run const& run) { return run.run_id_ == from.run_id_; })) {
      return finish(outcome::needs_session,
                    std::format("chat {}: run {} isn't in campaign {}", _input.label_, from.run_id_, _services->campaign_));
    }
    auto const chats = _services->registered_chats_(from.run_id_);
    if (!chats) {
      return finish(outcome::driver_error, std::format("cannot read run {}'s chats: {}", from.run_id_, chats.error()));
    }
    auto const recorded = std::ranges::find_if(*chats, [&](launched_chat const& chat) { return chat.chat_ == from.chat_; });
    if (recorded == chats->end() || !recorded->pid_ || !recorded->thread_id_) {
      return finish(outcome::needs_session, std::format("chat {}: chat {} of run {} isn't registered (released, or never bound)",
                                                        _input.label_, from.chat_, from.run_id_));
    }
    // herdr reuses IDs: the workspace must still be that run's before anything in it is touched.
    auto const expected = std::format("impulsor-{}", from.run_id_);
    auto const label    = terminal.group_label(recorded->workspace_id_);
    if (!label || *label != expected) {
      return finish(outcome::needs_session,
                    std::format("chat {}: workspace {} is no longer {}", _input.label_, recorded->workspace_id_, expected));
    }
    _services->adopt_pane_(recorded->workspace_id_, recorded->pane_id_);
    _result.workspace_id_ = recorded->workspace_id_;
    _result.pane_id_      = recorded->pane_id_;
    _watcher.emplace(terminal, recorded->pane_id_);
    if (auto stop = watched()) {
      return std::move(*stop);
    }
    auto const info = terminal.list_processes(recorded->pane_id_);
    if (!info) {
      return finish(outcome::needs_session,
                    std::format("chat {}: cannot read pane {}: {}", _input.label_, recorded->pane_id_, describe(info.error())));
    }
    auto const is_agent = [&](backend::process const& entry) {
      return entry.name_ == _input.agent_ ||
             (!entry.argv_.empty() && std::filesystem::path(entry.argv_.front()).filename() == _input.agent_);
    };
    auto       agents              = info->foreground_ | std::views::filter(is_agent);
    auto const count               = std::ranges::distance(agents);
    _result.precheck_.one_process_ = count == 1;
    if (count != 1) {
      return finish(outcome::needs_session, std::format("chat {}: pane {} runs {} {} process(es), not one", _input.label_,
                                                        recorded->pane_id_, count, _input.agent_));
    }
    auto const& agent    = *agents.begin();
    _result.pid_         = agent.pid_;
    _result.argv_        = agent.argv_;
    _result.process_cwd_ = agent.cwd_;
    if (static_cast<std::int64_t>(agent.pid_) != *recorded->pid_) {
      return finish(outcome::needs_session, std::format("chat {}: pane {} runs pid {}, not the recorded pid {}", _input.label_,
                                                        recorded->pane_id_, agent.pid_, *recorded->pid_));
    }
    _result.precheck_.cwd_ = agent.cwd_.has_value() && std::filesystem::path(*agent.cwd_).lexically_normal() ==
                                                           std::filesystem::path(_input.cwd_).lexically_normal();
    // The session, from the chat's own spool: its latest SessionStart for the recorded session (a resume or a
    // compaction starts the same session again).
    auto const spool = _services->claude_dir_ / std::format("{}-{}.spool.jsonl", from.run_id_, from.chat_);
    _spool.emplace(spool);
    _spool->poll();
    auto const* started = static_cast<host::claude::hook_event const*>(nullptr);
    for (auto const& event : _spool->events()) {
      if (event.event_ == "SessionStart" && event.session_id_ == *recorded->thread_id_) {
        started = &event;
      }
    }
    if (started == nullptr) {
      return finish(outcome::needs_session, std::format("chat {}: {} has no SessionStart for session {}", _input.label_,
                                                        spool.string(), *recorded->thread_id_));
    }
    _result.spool_                 = spool.string();
    _result.thread_id_             = started->session_id_;
    _result.transcript_            = started->transcript_path_;
    _result.model_                 = started->model_;
    _result.precheck_.directory_   = started->cwd_ && std::filesystem::path(*started->cwd_).lexically_normal() ==
                                                          std::filesystem::path(_input.cwd_).lexically_normal();
    _result.precheck_.server_      = true;
    _result.precheck_.permissions_ = true;
    _result.precheck_.thread_time_ = true; // bound at its own launch; the recorded session stands in for the time check
    _launched_at                   = recorded->launched_at_;
    _ready_at                      = now();
    _result.launched_at_ms_        = epoch_ms(recorded->launched_at_);
    _result.ready_at_ms_           = epoch_ms(_ready_at);
    return bind();
  }

  auto open() -> step {
    if (_input.reuse_) {
      return reuse();
    }
    auto& terminal = *_services->terminal_;
    auto  server   = terminal.info();
    if (!server) {
      return finish(outcome::driver_error, std::format("the backend didn't answer: {}", describe(server.error())));
    }
    _result.backend_ =
        backend_record{.name_ = _services->backend_name_, .version_ = server->version_, .protocol_ = server->protocol_};
    if (auto stop = check_environment()) {
      return std::move(*stop);
    }

    // Each run gets its own workspace (architecture 3.3); its first tab stays a plain shell, and each chat gets a tab.
    auto workspace = _services->workspaces_.find(_call.run_id_);
    if (workspace == _services->workspaces_.end()) {
      auto created = terminal.open_group(std::format("impulsor-{}", _call.run_id_), _input.cwd_);
      if (!created) {
        return finish(outcome::driver_error, std::format("cannot create the run's workspace: {}", describe(created.error())));
      }
      workspace = _services->workspaces_.emplace(_call.run_id_, created->group_id_).first;
    }

    // The Claude command is built before the tab is opened: a launch that can't build it opens nothing (architecture 3.2).
    auto command = _input.command_;
    if (claude()) {
      _result.host_ = "claude";
      auto built    = claude_command();
      if (!built) {
        return finish(outcome::driver_error, built.error());
      }
      command = std::move(*built);
    }
    auto const started = terminal.spawn(session::spawn_request{.group_id_ = workspace->second,
                                                               .label_    = _input.label_,
                                                               .cwd_      = _input.cwd_,
                                                               .command_  = std::move(command),
                                                               .env_      = {},
                                                               .size_     = std::nullopt});
    if (!started) {
      // A spawn that failed after the tab opened still records where it is, and is watched, as a failed run was before.
      auto const& failure = started.error();
      if (failure.opened_) {
        _result.workspace_id_ = failure.opened_->group_id_;
        _result.tab_id_       = failure.opened_->tab_id_;
        _result.pane_id_      = failure.opened_->session_id_;
        _watcher.emplace(terminal, failure.opened_->session_id_);
        return finish(outcome::driver_error, std::format("cannot start the agent: {}", describe(failure.error_)));
      }
      return finish(outcome::driver_error, std::format("cannot open a tab: {}", describe(failure.error_)));
    }
    _result.workspace_id_ = started->group_id_;
    _result.tab_id_       = started->tab_id_;
    _result.pane_id_      = started->session_id_;
    _watcher.emplace(terminal, started->session_id_);
    _launched_at            = now();
    _result.launched_at_ms_ = epoch_ms(_launched_at);
    _phase                  = phase::wait_ready;
    return wait(_services->timing_.poll_);
  }

  auto wait_ready() -> step {
    auto const found = _watcher->check();
    if (found.error_) {
      return finish(outcome::driver_error, std::format("cannot watch the chat: {}", describe(*found.error_)));
    }
    if (found.blocked_) {
      _result.blocked_ = found.blocked_;
      return finish(outcome::blocked, std::format("chat {}: the agent asked something at launch", _input.label_));
    }
    auto const at      = now();
    auto const timeout = _input.ready_timeout_ms_ ? milliseconds{*_input.ready_timeout_ms_} : _services->timing_.ready_timeout_;
    if (found.state_->agent_ != _input.agent_ || !backend::ready(found.state_->status_)) {
      if (at - _launched_at >= timeout) {
        return finish(outcome::driver_error, std::format("chat {}: {} not ready in {} s", _input.label_, _input.agent_,
                                                         std::chrono::duration_cast<std::chrono::seconds>(timeout).count()));
      }
      return wait(_services->timing_.poll_);
    }
    _ready_at            = at;
    _result.ready_at_ms_ = epoch_ms(at);
    return check_processes();
  }

  auto check_processes() -> step {
    auto const info = _services->terminal_->list_processes(*_result.pane_id_);
    if (!info) {
      return finish(outcome::driver_error, std::format("cannot read the pane's processes: {}", describe(info.error())));
    }
    // The agent by its process name or its argv[0]: Claude Code titles its process with its version (live, 2.1.333).
    auto const is_agent = [&](backend::process const& entry) {
      return entry.name_ == _input.agent_ ||
             (!entry.argv_.empty() && std::filesystem::path(entry.argv_.front()).filename() == _input.agent_);
    };
    auto       agents              = info->foreground_ | std::views::filter(is_agent);
    auto const count               = std::ranges::distance(agents);
    _result.precheck_.one_process_ = count == 1;
    if (count != 1) {
      return finish(outcome::driver_error,
                    std::format("chat {}: expected one {} foreground process, found {}", _input.label_, _input.agent_, count));
    }
    auto const& agent      = *agents.begin();
    _result.pid_           = agent.pid_;
    _result.argv_          = agent.argv_;
    _result.process_cwd_   = agent.cwd_;
    _result.precheck_.cwd_ = agent.cwd_.has_value() && std::filesystem::path(*agent.cwd_).lexically_normal() ==
                                                           std::filesystem::path(_input.cwd_).lexically_normal();
    if (auto stop = check_children(agent.pid_)) {
      return std::move(*stop);
    }
    if (claude()) {
      _phase = phase::claude_bind;
      return claude_bind();
    }
    _phase = phase::settle;
    return wait(_services->timing_.status_settle_);
  }

  // A Claude chat is bound by its SessionStart hook: an event received after launch, in the fixture.
  auto claude_bind() -> step {
    if (auto stop = watched()) {
      return std::move(*stop);
    }
    _spool->poll();
    auto const since = std::chrono::time_point_cast<std::chrono::milliseconds>(_launched_at - _services->timing_.bind_tolerance_);
    for (auto const& event : _spool->events()) {
      if (event.event_ != "SessionStart" || event.received_at_ < since) {
        continue;
      }
      _result.thread_id_  = event.session_id_;
      _result.transcript_ = event.transcript_path_;
      _result.model_      = event.model_;
      _result.thread_created_at_ms_ =
          std::chrono::duration_cast<std::chrono::milliseconds>(event.received_at_.time_since_epoch()).count();
      _result.precheck_.thread_time_ = true;
      _result.precheck_.directory_   = event.cwd_ && std::filesystem::path(*event.cwd_).lexically_normal() ==
                                                         std::filesystem::path(_input.cwd_).lexically_normal();
      // Codex's /status rows have no Claude equivalent: the hook's own fields stand in for them.
      _result.precheck_.server_        = true;
      _result.precheck_.permissions_   = true;
      _result.precheck_.status_screen_ = false;
      return bind();
    }
    if (now() - _ready_at >= _services->timing_.ready_timeout_) {
      return finish(outcome::driver_error,
                    std::format("chat {}: no SessionStart hook in {}; check that Claude Code runs hooks from --settings",
                                _input.label_, _result.spool_.value_or("?")));
    }
    return wait(_services->timing_.poll_);
  }

  auto before_status_command_input() -> std::optional<step> {
    if (auto stop = watched()) {
      return stop;
    }
    if (visible_status_modal()) {
      return finish(outcome::needs_session, "the Codex /status modal was already open before the status command");
    }
    return std::nullopt;
  }

  auto status_text() -> step {
    if (auto stop = before_status_command_input()) {
      return std::move(*stop);
    }
    if (auto const typed = _services->terminal_->send_text(*_result.pane_id_, "/status"); !typed) {
      return finish(outcome::driver_error, std::format("cannot type /status: {}", describe(typed.error())));
    }
    _phase = phase::status_enter;
    return wait(_services->timing_.status_keys_);
  }

  auto status_enter() -> step {
    if (auto stop = before_status_command_input()) {
      return std::move(*stop);
    }
    auto const enter = std::array{std::string{"enter"}};
    // A write may reach the terminal even if it returns an error.
    _status_submitted = true;
    if (auto const pressed = _services->terminal_->send_keys(*_result.pane_id_, enter); !pressed) {
      return finish(outcome::driver_error, std::format("cannot submit /status: {}", describe(pressed.error())));
    }
    _phase = phase::status_read;
    return wait(_services->timing_.status_render_);
  }

  // Only called after this advance's watcher read confirmed the expected visible tab.
  auto status_tab_key(std::string_view key, phase next) -> step {
    auto const keys = std::array{std::string{key}};
    if (auto const sent = _services->terminal_->send_keys(*_result.pane_id_, keys); !sent) {
      return finish(outcome::driver_error, std::format("cannot navigate the Codex /status modal: {}", describe(sent.error())));
    }
    _phase = next;
    return wait(_services->timing_.status_render_);
  }

  auto status_modal_read() -> step {
    if (auto stop = watched()) {
      return std::move(*stop);
    }
    auto shown = visible_status_modal();
    if (_phase == phase::status_closed) {
      auto const& visible = _watcher->last_screen();
      if (shown || !visible || !visible_codex_composer(*visible)) {
        return finish(outcome::needs_session, "cannot confirm the Codex composer after closing /status");
      }
      if (!_result.thread_id_) {
        return finish(outcome::needs_session, "the Codex /status Session tab did not identify a session");
      }
      return bind();
    }

    ++_result.precheck_.status_reads_;
    if (_phase == phase::status_configuration) {
      if (!shown || shown->tab_ != status_tab::configuration) {
        return finish(outcome::needs_session, "cannot identify the Codex /status Configuration tab");
      }
      _result.precheck_.server_      = shown->fields_.server_;
      _result.precheck_.directory_   = shown->fields_.directory_;
      _result.precheck_.permissions_ = shown->fields_.permissions_;
      _result.precheck_.lines_       = std::move(shown->fields_.lines_);
      return status_tab_key("right", phase::status_session);
    }
    if (!shown || shown->tab_ != status_tab::session) {
      return finish(outcome::needs_session, "cannot identify the Codex /status Session tab");
    }
    _result.thread_id_ = std::move(shown->fields_.session_);
    if (_result.thread_id_) {
      _result.precheck_.lines_.push_back(std::format("Session: {}", *_result.thread_id_));
    }
    return status_tab_key("esc", phase::status_closed);
  }

  auto status_read() -> step {
    if (auto stop = watched()) {
      return std::move(*stop);
    }
    if (auto const shown = visible_status_modal()) {
      ++_result.precheck_.status_reads_;
      if (shown->tab_ != status_tab::overview) {
        return finish(outcome::needs_session, "cannot identify the Codex /status Overview tab");
      }
      _result.precheck_.status_screen_ = true;
      return status_tab_key("right", phase::status_configuration);
    }
    auto const screen =
        _services->terminal_->read(*_result.pane_id_, backend::read_source::recent, _services->timing_.status_lines_);
    if (!screen) {
      return finish(outcome::driver_error, std::format("cannot read the /status screen: {}", describe(screen.error())));
    }
    ++_result.precheck_.status_reads_;
    auto const shown = parse_status_screen(screen->text_, _input.cwd_, _input.server_, _input.permissions_);
    if (!shown.session_) {
      // A /status read that fails is retried with a bound (R2).
      if (_result.precheck_.status_reads_ < _services->timing_.status_attempts_) {
        _phase = phase::status_text;
        return wait(_services->timing_.status_settle_);
      }
      _result.precheck_.lines_         = shown.lines_;
      _result.precheck_.status_screen_ = shown.found_;
      return finish(outcome::needs_session,
                    std::format("chat {}: no session in /status after {} reads", _input.label_, _result.precheck_.status_reads_));
    }
    _result.precheck_.status_screen_ = shown.found_;
    _result.precheck_.server_        = shown.server_;
    _result.precheck_.directory_     = shown.directory_;
    _result.precheck_.permissions_   = shown.permissions_;
    _result.precheck_.lines_         = shown.lines_;
    _result.thread_id_               = shown.session_;
    return bind();
  }

  // Binds strictly (R2): the thread's creation time, which its UUIDv7 carries, falls between launch and ready.
  auto bind() -> step {
    auto const created = claude() ? std::nullopt : uuid_v7_time(*_result.thread_id_);
    auto const slack   = _services->timing_.bind_tolerance_;
    if (created) {
      _result.thread_created_at_ms_  = epoch_ms(*created);
      _result.precheck_.thread_time_ = *created >= _launched_at - slack && *created <= _ready_at + slack;
    }
    auto failed = std::vector<std::string_view>{};
    for (auto const& [ok, name] :
         {std::pair{_result.precheck_.server_, "server"}, std::pair{_result.precheck_.directory_, "directory"},
          std::pair{_result.precheck_.permissions_, "permissions"}, std::pair{_result.precheck_.cwd_, "process cwd"},
          std::pair{_result.precheck_.thread_time_, "thread creation time"}}) {
      if (!ok) {
        failed.emplace_back(name);
      }
    }
    if (!failed.empty()) {
      auto names = std::string{};
      for (auto const name : failed) {
        names += names.empty() ? "" : ", ";
        names += name;
      }
      return finish(outcome::needs_session, std::format("chat {}: precheck failed: {}", _input.label_, names));
    }
    // The run's records keep the binding, so later runs of the campaign and a resume can find the chat (architecture 3.8).
    if (_services->bind_chat_) {
      auto const bound =
          _services->bind_chat_(launched_chat{.run_id_       = _call.run_id_,
                                              .chat_         = _input.label_,
                                              .workspace_id_ = _result.workspace_id_.value_or(""),
                                              .pane_id_      = *_result.pane_id_,
                                              .pid_ = _result.pid_ ? std::optional<std::int64_t>{*_result.pid_} : std::nullopt,
                                              .thread_id_   = _result.thread_id_,
                                              .launched_at_ = _launched_at});
      if (!bound) {
        return finish(outcome::driver_error,
                      std::format("chat {}: launched, but its binding wasn't recorded: {}", _input.label_, bound.error()));
      }
    }
    return finish(outcome::ok);
  }

public:
  launch_operation(launch_input input, request call, services& with)
      : _input(std::move(input)), _call(std::move(call)), _services(&with) {
    _result.label_   = _input.label_;
    _result.grade_   = _input.grade_;
    _result.command_ = _input.command_;
    _result.cwd_     = _input.cwd_;
  }

  auto advance() -> step override {
    switch (_phase) {
    case phase::open:
      return open();
    case phase::wait_ready:
      return wait_ready();
    case phase::settle:
    case phase::status_text:
      return status_text();
    case phase::status_enter:
      return status_enter();
    case phase::status_read:
      return status_read();
    case phase::status_configuration:
    case phase::status_session:
    case phase::status_closed:
      return status_modal_read();
    case phase::claude_bind:
      return claude_bind();
    }
    return finish(outcome::driver_error, "unreachable launch phase");
  }
};

} // namespace

auto start_launch(request call, services& with) -> std::unique_ptr<operation> {
  auto input = read_input<launch_input>(call.input_json_);
  if (!input) {
    return std::make_unique<refused>(std::format("impulsor.launch input: {}", input.error()));
  }
  if (input->label_.empty() || input->cwd_.empty() || input->command_.empty()) {
    return std::make_unique<refused>("impulsor.launch input: label, cwd and command are required");
  }
  return std::make_unique<launch_operation>(std::move(*input), std::move(call), with);
}

} // namespace impulsor::driver
/// @endcond
