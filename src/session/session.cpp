/// @file
/// @brief `terminal_host`: a terminal backend behind the session interface (ADR 0009, architecture 5).
module impulsor.session;

import impulsor.backend;
import std;

namespace impulsor::session {

namespace {

auto unsupported(std::string_view what) -> error {
  return error{
      .kind_ = error_kind::unsupported, .code_ = {}, .message_ = std::format("{} isn't available through this terminal", what)};
}

} // namespace

auto host::open_empty_group(std::string_view) -> result<group> {
  return std::unexpected(unsupported("an empty session group"));
}

auto host::take_stdout(std::string_view) -> result<stdout_capture> {
  return std::unexpected(unsupported("separate standard output"));
}

auto host::recording_status(std::string_view) -> result<void> {
  return std::unexpected(unsupported("recording"));
}

terminal_host::terminal_host(backend::terminal& inner) : _inner(inner) {
}

auto terminal_host::info() -> result<server_info> {
  return _inner.ping();
}

auto terminal_host::open_group(std::string_view label, std::filesystem::path const& cwd) -> result<group> {
  auto created = _inner.create_workspace(label, cwd);
  if (!created) {
    return std::unexpected(std::move(created.error()));
  }
  _sessions.insert_or_assign(created->pane_id_, std::pair{created->workspace_id_, created->tab_id_});
  return group{.group_id_ = created->workspace_id_, .tab_id_ = created->tab_id_, .session_id_ = created->pane_id_};
}

auto terminal_host::group_label(std::string_view group_id) -> result<std::string> {
  return _inner.workspace_label(group_id);
}

auto terminal_host::close_group(std::string_view group_id) -> result<void> {
  auto closed = _inner.close_workspace(group_id);
  if (closed) {
    std::erase_if(_sessions, [&](auto const& entry) { return entry.second.first == group_id; });
  }
  return closed;
}

auto terminal_host::spawn(spawn_request const& request) -> spawn_result {
  if (!request.argv_.empty()) {
    return std::unexpected(spawn_error{.error_ = unsupported("direct argument-vector launch"), .opened_ = std::nullopt});
  }
  if (!request.env_.empty()) {
    return std::unexpected(spawn_error{.error_ = unsupported("extra environment variables"), .opened_ = std::nullopt});
  }
  if (request.size_) {
    return std::unexpected(spawn_error{.error_ = unsupported("a size at spawn"), .opened_ = std::nullopt});
  }
  if (request.recording_path_ || request.recording_policy_) {
    return std::unexpected(spawn_error{.error_ = unsupported("recording"), .opened_ = std::nullopt});
  }
  if (request.stdout_limit_) {
    return std::unexpected(spawn_error{.error_ = unsupported("separate standard output"), .opened_ = std::nullopt});
  }
  if (!request.terminal_replies_ || !request.inherit_environment_) {
    return std::unexpected(spawn_error{.error_ = unsupported("local terminal or environment settings"), .opened_ = std::nullopt});
  }
  auto opened = _inner.create_tab(request.group_id_, request.label_, request.cwd_);
  if (!opened) {
    return std::unexpected(spawn_error{.error_ = std::move(opened.error()), .opened_ = std::nullopt});
  }
  auto started = spawned{.group_id_ = opened->workspace_id_, .tab_id_ = opened->tab_id_, .session_id_ = opened->pane_id_};
  _sessions.insert_or_assign(started.session_id_, std::pair{started.group_id_, started.tab_id_});
  if (auto const ran = _inner.run(started.session_id_, request.command_); !ran) {
    return std::unexpected(spawn_error{.error_ = ran.error(), .opened_ = std::move(started)});
  }
  return started;
}

auto terminal_host::send_text(std::string_view session_id, std::string_view text) -> result<void> {
  return _inner.send_text(session_id, text);
}

auto terminal_host::send_keys(std::string_view session_id, std::span<std::string const> keys) -> result<void> {
  return _inner.send_keys(session_id, keys);
}

auto terminal_host::prompt(std::string_view session_id, std::string_view text) -> result<void> {
  return _inner.prompt(session_id, text);
}

auto terminal_host::resize(std::string_view, size) -> result<void> {
  return std::unexpected(unsupported("resize"));
}

auto terminal_host::read(std::string_view session_id, read_source source, std::optional<std::uint32_t> lines) -> result<screen> {
  return _inner.read(session_id, source, lines);
}

auto terminal_host::take_snapshot(std::string_view session_id) -> result<snapshot> {
  auto read = _inner.read(session_id, read_source::visible, std::nullopt);
  if (!read) {
    return std::unexpected(std::move(read.error()));
  }
  return snapshot{.session_id_ = std::move(read->pane_id_), .text_ = std::move(read->text_), .revision_ = read->revision_};
}

auto terminal_host::status(std::string_view session_id) -> result<agent_state> {
  return _inner.agent(session_id);
}

auto terminal_host::list_processes(std::string_view session_id) -> result<processes> {
  return _inner.process_info(session_id);
}

auto terminal_host::events(std::string_view, std::uint64_t) -> result<std::vector<event>> {
  return std::vector<event>{};
}

auto terminal_host::subscribe(std::string_view, event_sink sink) -> result<std::uint64_t> {
  auto const id = _next_sink++;
  _sinks.emplace(id, std::move(sink));
  return id;
}

auto terminal_host::unsubscribe(std::uint64_t subscription) -> result<void> {
  if (_sinks.erase(subscription) == 0) {
    return std::unexpected(
        error{.kind_ = error_kind::rejected, .code_ = {}, .message_ = std::format("no subscription {}", subscription)});
  }
  return {};
}

auto terminal_host::kill(std::string_view, stop_signal) -> result<void> {
  return std::unexpected(unsupported("kill"));
}

auto terminal_host::exit_status_of(std::string_view) -> result<std::optional<exit_status>> {
  return std::unexpected(unsupported("the exit status"));
}

auto terminal_host::close(std::string_view session_id) -> result<void> {
  auto const known = _sessions.find(session_id);
  if (known == _sessions.end()) {
    return std::unexpected(error{.kind_    = error_kind::not_owned,
                                 .code_    = {},
                                 .message_ = std::format("session {} wasn't opened through this host", session_id)});
  }
  auto closed = _inner.close_tab(known->second.second);
  if (closed) {
    _sessions.erase(known);
  }
  return closed;
}

} // namespace impulsor::session
