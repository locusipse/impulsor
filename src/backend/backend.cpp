/**
 * @file
 * @brief Implements the backend's names, the ownership guard and the scripted fake.
 * @see impulsor.backend
 */
module impulsor.backend;

import std;

/// @cond internal
namespace impulsor::backend {
namespace {

auto not_owned(std::string_view what, std::string_view id) -> error {
  return error{.kind_    = error_kind::not_owned,
               .code_    = {},
               .message_ = std::format("{} {} wasn't created by this run, so it isn't touched", what, id)};
}

auto join(std::span<std::string const> words) -> std::string {
  auto result = std::string{};
  for (auto const& word : words) {
    result += result.empty() ? "" : " ";
    result += word;
  }
  return result;
}

} // namespace

auto to_string(agent_status status) noexcept -> std::string_view {
  switch (status) {
  case agent_status::idle:
    return "idle";
  case agent_status::working:
    return "working";
  case agent_status::blocked:
    return "blocked";
  case agent_status::done:
    return "done";
  case agent_status::unknown:
    return "unknown";
  }
  std::unreachable();
}

auto parse_agent_status(std::string_view text) -> std::optional<agent_status> {
  for (auto const status :
       {agent_status::idle, agent_status::working, agent_status::blocked, agent_status::done, agent_status::unknown}) {
    if (text == to_string(status)) {
      return status;
    }
  }
  return std::nullopt;
}

auto to_string(read_source source) noexcept -> std::string_view {
  switch (source) {
  case read_source::visible:
    return "visible";
  case read_source::recent:
    return "recent";
  case read_source::recent_unwrapped:
    return "recent_unwrapped";
  }
  std::unreachable();
}

auto to_string(error_kind kind) noexcept -> std::string_view {
  switch (kind) {
  case error_kind::unreachable:
    return "unreachable";
  case error_kind::not_owned:
    return "not_owned";
  case error_kind::rejected:
    return "rejected";
  case error_kind::protocol:
    return "protocol";
  case error_kind::unsupported_protocol:
    return "unsupported_protocol";
  case error_kind::unsupported:
    return "unsupported";
  }
  std::unreachable();
}

// ---- owned -------------------------------------------------------------------------------------------------------

owned::owned(terminal& inner) : _inner(inner) {
}

auto owned::owns_pane(std::string_view pane_id) const -> bool {
  return _panes.contains(pane_id);
}

auto owned::require_pane(std::string_view pane_id) const -> result<void> {
  if (!owns_pane(pane_id)) {
    return std::unexpected(not_owned("pane", pane_id));
  }
  return {};
}

auto owned::ping() -> result<server_info> {
  return _inner.ping();
}

auto owned::create_workspace(std::string_view label, std::filesystem::path const& cwd) -> result<workspace> {
  auto created = _inner.create_workspace(label, cwd);
  if (created) {
    _workspaces.insert(created->workspace_id_);
    _tabs.insert_or_assign(created->tab_id_, created->workspace_id_);
    _panes.insert_or_assign(created->pane_id_, created->tab_id_);
  }
  return created;
}

auto owned::create_tab(std::string_view workspace_id, std::string_view label, std::filesystem::path const& cwd) -> result<tab> {
  if (!_workspaces.contains(workspace_id)) {
    return std::unexpected(not_owned("workspace", workspace_id));
  }
  auto created = _inner.create_tab(workspace_id, label, cwd);
  if (created) {
    _tabs.insert_or_assign(created->tab_id_, std::string(workspace_id));
    _panes.insert_or_assign(created->pane_id_, created->tab_id_);
  }
  return created;
}

auto owned::close_tab(std::string_view tab_id) -> result<void> {
  if (!_tabs.contains(tab_id)) {
    return std::unexpected(not_owned("tab", tab_id));
  }
  auto closed = _inner.close_tab(tab_id);
  if (closed) {
    _tabs.erase(_tabs.find(tab_id));
    std::erase_if(_panes, [&](auto const& entry) { return entry.second == tab_id; });
  }
  return closed;
}

auto owned::workspace_label(std::string_view workspace_id) -> result<std::string> {
  return _inner.workspace_label(workspace_id);
}

auto owned::adopt(std::string_view workspace_id) -> void {
  _workspaces.emplace(workspace_id);
}

auto owned::adopt_pane(std::string_view workspace_id, std::string_view pane_id) -> void {
  // The pane's tab isn't known here; the workspace stands in for it, so closing that workspace forgets the pane.
  _panes.insert_or_assign(std::string(pane_id), std::string(workspace_id));
}

auto owned::close_workspace(std::string_view workspace_id) -> result<void> {
  if (!_workspaces.contains(workspace_id)) {
    return std::unexpected(not_owned("workspace", workspace_id));
  }
  auto closed = _inner.close_workspace(workspace_id);
  if (closed) {
    _workspaces.erase(_workspaces.find(workspace_id));
    auto gone = std::set<std::string, std::less<>>{};
    for (auto const& [tab_id, owner] : _tabs) {
      if (owner == workspace_id) {
        gone.insert(tab_id);
      }
    }
    std::erase_if(_tabs, [&](auto const& entry) { return gone.contains(entry.first); });
    std::erase_if(_panes, [&](auto const& entry) { return gone.contains(entry.second); });
  }
  return closed;
}

auto owned::run(std::string_view pane_id, std::string_view command) -> result<void> {
  return require_pane(pane_id).and_then([&] { return _inner.run(pane_id, command); });
}

auto owned::send_text(std::string_view pane_id, std::string_view text) -> result<void> {
  return require_pane(pane_id).and_then([&] { return _inner.send_text(pane_id, text); });
}

auto owned::send_keys(std::string_view pane_id, std::span<std::string const> keys) -> result<void> {
  return require_pane(pane_id).and_then([&] { return _inner.send_keys(pane_id, keys); });
}

auto owned::prompt(std::string_view pane_id, std::string_view text) -> result<void> {
  return require_pane(pane_id).and_then([&] { return _inner.prompt(pane_id, text); });
}

auto owned::read(std::string_view pane_id, read_source source, std::optional<std::uint32_t> lines) -> result<screen> {
  return require_pane(pane_id).and_then([&] { return _inner.read(pane_id, source, lines); });
}

auto owned::agent(std::string_view pane_id) -> result<agent_state> {
  return require_pane(pane_id).and_then([&] { return _inner.agent(pane_id); });
}

auto owned::process_info(std::string_view pane_id) -> result<processes> {
  return require_pane(pane_id).and_then([&] { return _inner.process_info(pane_id); });
}

// ---- fake --------------------------------------------------------------------------------------------------------

auto fake::log(std::string entry) -> void {
  _calls.push_back(std::move(entry));
}

auto fake::take_failure(std::string_view method) -> std::optional<error> {
  auto const found = _failures.find(method);
  if (found == _failures.end() || found->second.empty()) {
    return std::nullopt;
  }
  auto failure = std::move(found->second.front());
  found->second.pop_front();
  return failure;
}

auto fake::react(std::string_view method, std::string_view pane_id) -> void {
  if (auto const found = _reactions.find(std::format("{} {}", method, pane_id)); found != _reactions.end()) {
    // Copied: an action may add reactions of its own.
    auto const actions = found->second;
    for (auto const& action : actions) {
      action();
    }
  }
}

auto fake::on_call(std::string_view method, std::string_view pane_id, std::function<void()> action) -> void {
  _reactions[std::format("{} {}", method, pane_id)].push_back(std::move(action));
}

auto fake::require_open(std::string_view pane_id) const -> result<void> {
  if (!_open_panes.contains(pane_id)) {
    return std::unexpected(
        error{.kind_ = error_kind::rejected, .code_ = "pane_not_found", .message_ = std::format("no pane {}", pane_id)});
  }
  return {};
}

auto fake::set_server(server_info server) -> void {
  _server = std::move(server);
}

auto fake::script_screens(std::string_view pane_id, std::vector<std::string> texts) -> void {
  auto& queue = _screens[std::string(pane_id)];
  std::ranges::move(texts, std::back_inserter(queue));
}

auto fake::script_screens(std::string_view pane_id, read_source source, std::vector<std::string> texts) -> void {
  auto& queue = _source_screens[std::format("{} {}", pane_id, to_string(source))];
  std::ranges::move(texts, std::back_inserter(queue));
}

auto fake::script_agent(std::string_view pane_id, std::optional<std::string> agent, std::vector<agent_status> statuses) -> void {
  auto& queue = _agents[std::string(pane_id)];
  for (auto const status : statuses) {
    queue.push_back(agent_state{.pane_id_ = std::string(pane_id), .agent_ = agent, .status_ = status});
  }
}

auto fake::script_processes(processes info) -> void {
  auto key = info.pane_id_;
  _processes.insert_or_assign(std::move(key), std::move(info));
}

auto fake::fail_next(std::string_view method, error failure) -> void {
  _failures[std::string(method)].push_back(std::move(failure));
}

auto fake::ping() -> result<server_info> {
  log("ping");
  if (auto failure = take_failure("ping")) {
    return std::unexpected(std::move(*failure));
  }
  return _server;
}

auto fake::create_workspace(std::string_view label, std::filesystem::path const& cwd) -> result<workspace> {
  log(std::format("create_workspace {} {}", label, cwd.string()));
  if (auto failure = take_failure("create_workspace")) {
    return std::unexpected(std::move(*failure));
  }
  auto const n = _next++;
  auto       created =
      workspace{.workspace_id_ = std::format("w{}", n), .tab_id_ = std::format("t{}", n), .pane_id_ = std::format("p{}", n)};
  _open_panes.insert_or_assign(created.pane_id_, std::pair{created.tab_id_, created.workspace_id_});
  _labels.insert_or_assign(created.workspace_id_, std::string(label));
  return created;
}

auto fake::create_tab(std::string_view workspace_id, std::string_view label, std::filesystem::path const& cwd) -> result<tab> {
  log(std::format("create_tab {} {} {}", workspace_id, label, cwd.string()));
  if (auto failure = take_failure("create_tab")) {
    return std::unexpected(std::move(*failure));
  }
  auto const n = _next++;
  auto       created =
      tab{.workspace_id_ = std::string(workspace_id), .tab_id_ = std::format("t{}", n), .pane_id_ = std::format("p{}", n)};
  _open_panes.insert_or_assign(created.pane_id_, std::pair{created.tab_id_, created.workspace_id_});
  return created;
}

auto fake::close_tab(std::string_view tab_id) -> result<void> {
  log(std::format("close_tab {}", tab_id));
  if (auto failure = take_failure("close_tab")) {
    return std::unexpected(std::move(*failure));
  }
  std::erase_if(_open_panes, [&](auto const& entry) { return entry.second.first == tab_id; });
  return {};
}

auto fake::workspace_label(std::string_view workspace_id) -> result<std::string> {
  log(std::format("workspace_label {}", workspace_id));
  if (auto failure = take_failure("workspace_label")) {
    return std::unexpected(std::move(*failure));
  }
  auto const found = _labels.find(workspace_id);
  if (found == _labels.end()) {
    return std::unexpected(error{.kind_ = error_kind::rejected, .code_ = "workspace_not_found", .message_ = "no such workspace"});
  }
  return found->second;
}

auto fake::close_workspace(std::string_view workspace_id) -> result<void> {
  log(std::format("close_workspace {}", workspace_id));
  if (auto failure = take_failure("close_workspace")) {
    return std::unexpected(std::move(*failure));
  }
  std::erase_if(_open_panes, [&](auto const& entry) { return entry.second.second == workspace_id; });
  if (auto const found = _labels.find(workspace_id); found != _labels.end()) {
    _labels.erase(found);
  }
  return {};
}

auto fake::set_workspace_label(std::string_view workspace_id, std::string label) -> void {
  _labels.insert_or_assign(std::string(workspace_id), std::move(label));
}

auto fake::run(std::string_view pane_id, std::string_view command) -> result<void> {
  log(std::format("run {} {}", pane_id, command));
  if (auto failure = take_failure("run")) {
    return std::unexpected(std::move(*failure));
  }
  if (auto open = require_open(pane_id); !open) {
    return open;
  }
  react("run", pane_id);
  return {};
}

auto fake::send_text(std::string_view pane_id, std::string_view text) -> result<void> {
  log(std::format("send_text {} {}", pane_id, text));
  if (auto failure = take_failure("send_text")) {
    return std::unexpected(std::move(*failure));
  }
  return require_open(pane_id);
}

auto fake::send_keys(std::string_view pane_id, std::span<std::string const> keys) -> result<void> {
  log(std::format("send_keys {} {}", pane_id, join(keys)));
  if (auto failure = take_failure("send_keys")) {
    return std::unexpected(std::move(*failure));
  }
  return require_open(pane_id);
}

auto fake::prompt(std::string_view pane_id, std::string_view text) -> result<void> {
  log(std::format("prompt {} {}", pane_id, text));
  if (auto failure = take_failure("prompt")) {
    return std::unexpected(std::move(*failure));
  }
  if (auto open = require_open(pane_id); !open) {
    return open;
  }
  react("prompt", pane_id);
  return {};
}

auto fake::read(std::string_view pane_id, read_source source, std::optional<std::uint32_t> lines) -> result<screen> {
  log(std::format("read {} {}{}", pane_id, to_string(source), lines ? std::format(" {}", *lines) : std::string{}));
  if (auto failure = take_failure("read")) {
    return std::unexpected(std::move(*failure));
  }
  if (auto open = require_open(pane_id); !open) {
    return std::unexpected(std::move(open.error()));
  }
  // A screen scripted for this source wins over one scripted for every source.
  auto* queue = static_cast<std::deque<std::string>*>(nullptr);
  if (auto const specific = _source_screens.find(std::format("{} {}", pane_id, to_string(source)));
      specific != _source_screens.end() && !specific->second.empty()) {
    queue = &specific->second;
  } else if (auto const any = _screens.find(pane_id); any != _screens.end() && !any->second.empty()) {
    queue = &any->second;
  }
  auto text = std::string{};
  if (queue != nullptr) {
    text = queue->front();
    if (queue->size() > 1U) {
      queue->pop_front();
    }
  }
  return screen{
      .pane_id_ = std::string(pane_id), .source_ = source, .text_ = std::move(text), .revision_ = 0, .truncated_ = false};
}

auto fake::agent(std::string_view pane_id) -> result<agent_state> {
  log(std::format("agent {}", pane_id));
  if (auto failure = take_failure("agent")) {
    return std::unexpected(std::move(*failure));
  }
  if (auto open = require_open(pane_id); !open) {
    return std::unexpected(std::move(open.error()));
  }
  auto found = _agents.find(pane_id);
  if (found == _agents.end() || found->second.empty()) {
    return agent_state{.pane_id_ = std::string(pane_id), .agent_ = std::nullopt, .status_ = agent_status::unknown};
  }
  auto state = found->second.front();
  if (found->second.size() > 1U) {
    found->second.pop_front();
  }
  return state;
}

auto fake::process_info(std::string_view pane_id) -> result<processes> {
  log(std::format("process_info {}", pane_id));
  if (auto failure = take_failure("process_info")) {
    return std::unexpected(std::move(*failure));
  }
  if (auto open = require_open(pane_id); !open) {
    return std::unexpected(std::move(open.error()));
  }
  auto const found = _processes.find(pane_id);
  if (found == _processes.end()) {
    return processes{.pane_id_ = std::string(pane_id), .shell_pid_ = std::nullopt, .foreground_ = {}};
  }
  return found->second;
}

} // namespace impulsor::backend
/// @endcond
