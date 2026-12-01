/**
 * @file
 * @brief Implements the herdr client: requests in the shapes of herdr's schema, and checked responses.
 * @see impulsor.backend.herdr
 */
module;

#include <glaze/json.hpp>

module impulsor.backend.herdr;

import impulsor.backend;
import std;

/// @cond internal
namespace impulsor::backend::herdr {
namespace {

using node = glz::generic;

auto quote(std::string_view text) -> std::string {
  return glz::write_json(std::string(text)).value_or(std::string{"\"\""});
}

// Builds one JSON object, member by member.
class object {
  std::string _text{"{"};

  auto key(std::string_view name) -> void {
    _text += _text.size() > 1U ? "," : "";
    _text += quote(name);
    _text += ':';
  }

public:
  auto text(std::string_view name, std::string_view value) -> object& {
    key(name);
    _text += quote(value);
    return *this;
  }
  auto boolean(std::string_view name, bool value) -> object& {
    key(name);
    _text += value ? "true" : "false";
    return *this;
  }
  auto number(std::string_view name, std::uint64_t value) -> object& {
    key(name);
    _text += std::to_string(value);
    return *this;
  }
  auto texts(std::string_view name, std::span<std::string const> values) -> object& {
    key(name);
    _text += '[';
    for (auto const& value : values) {
      _text += _text.back() == '[' ? "" : ",";
      _text += quote(value);
    }
    _text += ']';
    return *this;
  }
  auto raw(std::string_view name, std::string_view json) -> object& {
    key(name);
    _text += json;
    return *this;
  }
  [[nodiscard]] auto str() const -> std::string {
    return _text + "}";
  }
};

auto member(node const& value, std::string_view name) -> node const* {
  if (!value.is_object()) {
    return nullptr;
  }
  auto const& members = value.get_object();
  auto const  found   = members.find(name);
  return found == members.end() ? nullptr : &found->second;
}

auto text_of(node const* value) -> std::optional<std::string> {
  if (value != nullptr && value->is_string()) {
    return value->get_string();
  }
  return std::nullopt;
}

auto unsigned_of(node const* value) -> std::optional<std::uint64_t> {
  if (value == nullptr || !value->is_number()) {
    return std::nullopt;
  }
  auto const number = value->get_number();
  if (number < 0.0 || number != std::floor(number) || number > 9.0e15) {
    return std::nullopt;
  }
  return static_cast<std::uint64_t>(number);
}

auto protocol_error(std::string message) -> error {
  return error{.kind_ = error_kind::protocol, .code_ = {}, .message_ = std::move(message)};
}

// A required string member of @p value, or a protocol error naming it.
auto required_text(node const& value, std::string_view name, std::string_view where) -> result<std::string> {
  if (auto found = text_of(member(value, name))) {
    return std::move(*found);
  }
  return std::unexpected(protocol_error(std::format("herdr's {} has no string {}", where, name)));
}

auto required_object(node const& value, std::string_view name, std::string_view where) -> result<node const*> {
  auto const* found = member(value, name);
  if (found == nullptr || !found->is_object()) {
    return std::unexpected(protocol_error(std::format("herdr's {} has no object {}", where, name)));
  }
  return found;
}

// Sends one request and returns its `result` object, checking the response's ID and, when given, its type.
auto call(transport& via, std::uint64_t& next_id, std::string_view method, std::string const& params,
          std::optional<std::string_view> expected_type) -> result<node> {
  auto const id      = std::format("impulsor-{}", next_id++);
  auto const request = object{}.text("id", id).text("method", method).raw("params", params).str();
  auto       line    = via.exchange(request);
  if (!line) {
    return std::unexpected(std::move(line.error()));
  }
  auto response = node{};
  if (glz::read_json(response, *line) || !response.is_object()) {
    return std::unexpected(protocol_error(std::format("herdr answered {} with something that isn't a JSON object", method)));
  }
  if (text_of(member(response, "id")) != id) {
    return std::unexpected(protocol_error(std::format("herdr answered {} under another request's ID", method)));
  }
  if (auto const* failure = member(response, "error"); failure != nullptr) {
    return std::unexpected(error{.kind_    = error_kind::rejected,
                                 .code_    = text_of(member(*failure, "code")).value_or(std::string{}),
                                 .message_ = text_of(member(*failure, "message")).value_or(std::string{})});
  }
  auto const* answer = member(response, "result");
  if (answer == nullptr || !answer->is_object()) {
    return std::unexpected(protocol_error(std::format("herdr answered {} with neither a result nor an error", method)));
  }
  if (expected_type && text_of(member(*answer, "type")) != *expected_type) {
    return std::unexpected(protocol_error(std::format("herdr answered {} with a result that isn't {}", method, *expected_type)));
  }
  return *answer;
}

auto done(result<node> const& answer) -> result<void> {
  if (!answer) {
    return std::unexpected(answer.error());
  }
  return {};
}

auto pane_params(std::string_view pane_id) -> object {
  auto params = object{};
  params.text("pane_id", pane_id);
  return params;
}

auto read_agent(node const& pane, std::string_view where) -> result<agent_state> {
  auto pane_id = required_text(pane, "pane_id", where);
  if (!pane_id) {
    return std::unexpected(std::move(pane_id.error()));
  }
  auto status = required_text(pane, "agent_status", where);
  if (!status) {
    return std::unexpected(std::move(status.error()));
  }
  auto const parsed = parse_agent_status(*status);
  if (!parsed) {
    return std::unexpected(protocol_error(std::format("herdr reported an agent status this build doesn't know: {}", *status)));
  }
  return agent_state{.pane_id_ = std::move(*pane_id), .agent_ = text_of(member(pane, "agent")), .status_ = *parsed};
}

} // namespace

auto default_socket_path() -> std::optional<std::filesystem::path> {
  // NOLINTNEXTLINE(concurrency-mt-unsafe): read once, before any threads of ours start.
  if (auto const* explicit_path = std::getenv("HERDR_SOCKET_PATH"); explicit_path != nullptr && *explicit_path != '\0') {
    return std::filesystem::path{explicit_path};
  }
  // NOLINTNEXTLINE(concurrency-mt-unsafe): as above.
  if (auto const* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
    return std::filesystem::path{home} / ".config" / "herdr" / "herdr.sock";
  }
  return std::nullopt;
}

client::client(transport& via) : _transport(via) {
}

auto client::check() -> result<server_info> {
  auto server = ping();
  if (server && server->protocol_ != protocol_checked) {
    return std::unexpected(
        error{.kind_    = error_kind::unsupported_protocol,
              .code_    = {},
              .message_ = std::format("herdr {} speaks protocol {}; this build was checked against protocol {} (herdr {})",
                                      server->version_, server->protocol_, protocol_checked, version_checked)});
  }
  return server;
}

auto client::ping() -> result<server_info> {
  auto answer = call(_transport, _next_id, "ping", "{}", "pong");
  if (!answer) {
    return std::unexpected(std::move(answer.error()));
  }
  auto version  = required_text(*answer, "version", "pong");
  auto protocol = unsigned_of(member(*answer, "protocol"));
  if (!version) {
    return std::unexpected(std::move(version.error()));
  }
  if (!protocol || *protocol > std::numeric_limits<std::uint32_t>::max()) {
    return std::unexpected(protocol_error("herdr's pong has no protocol number"));
  }
  return server_info{.version_ = std::move(*version), .protocol_ = static_cast<std::uint32_t>(*protocol)};
}

auto client::create_workspace(std::string_view label, std::filesystem::path const& cwd) -> result<workspace> {
  auto const params = object{}.text("label", label).text("cwd", cwd.string()).boolean("focus", false).str();
  auto       answer = call(_transport, _next_id, "workspace.create", params, "workspace_created");
  if (!answer) {
    return std::unexpected(std::move(answer.error()));
  }
  auto ws   = required_object(*answer, "workspace", "workspace_created");
  auto tb   = required_object(*answer, "tab", "workspace_created");
  auto pane = required_object(*answer, "root_pane", "workspace_created");
  if (!ws || !tb || !pane) {
    return std::unexpected(!ws ? ws.error() : !tb ? tb.error() : pane.error());
  }
  auto workspace_id = required_text(**ws, "workspace_id", "workspace");
  auto tab_id       = required_text(**tb, "tab_id", "tab");
  auto pane_id      = required_text(**pane, "pane_id", "root_pane");
  if (!workspace_id || !tab_id || !pane_id) {
    return std::unexpected(!workspace_id ? workspace_id.error() : !tab_id ? tab_id.error() : pane_id.error());
  }
  return workspace{.workspace_id_ = std::move(*workspace_id), .tab_id_ = std::move(*tab_id), .pane_id_ = std::move(*pane_id)};
}

auto client::create_tab(std::string_view workspace_id, std::string_view label, std::filesystem::path const& cwd) -> result<tab> {
  auto const params =
      object{}.text("workspace_id", workspace_id).text("label", label).text("cwd", cwd.string()).boolean("focus", false).str();
  auto answer = call(_transport, _next_id, "tab.create", params, "tab_created");
  if (!answer) {
    return std::unexpected(std::move(answer.error()));
  }
  auto tb   = required_object(*answer, "tab", "tab_created");
  auto pane = required_object(*answer, "root_pane", "tab_created");
  if (!tb || !pane) {
    return std::unexpected(!tb ? tb.error() : pane.error());
  }
  auto owner   = required_text(**tb, "workspace_id", "tab");
  auto tab_id  = required_text(**tb, "tab_id", "tab");
  auto pane_id = required_text(**pane, "pane_id", "root_pane");
  if (!owner || !tab_id || !pane_id) {
    return std::unexpected(!owner ? owner.error() : !tab_id ? tab_id.error() : pane_id.error());
  }
  return tab{.workspace_id_ = std::move(*owner), .tab_id_ = std::move(*tab_id), .pane_id_ = std::move(*pane_id)};
}

auto client::close_tab(std::string_view tab_id) -> result<void> {
  return done(call(_transport, _next_id, "tab.close", object{}.text("tab_id", tab_id).str(), std::nullopt));
}

auto client::close_workspace(std::string_view workspace_id) -> result<void> {
  return done(call(_transport, _next_id, "workspace.close", object{}.text("workspace_id", workspace_id).str(), std::nullopt));
}

auto client::workspace_label(std::string_view workspace_id) -> result<std::string> {
  auto answer = call(_transport, _next_id, "workspace.get", object{}.text("workspace_id", workspace_id).str(), "workspace_info");
  if (!answer) {
    return std::unexpected(std::move(answer.error()));
  }
  auto ws = required_object(*answer, "workspace", "workspace_info");
  if (!ws) {
    return std::unexpected(std::move(ws.error()));
  }
  return required_text(**ws, "label", "workspace");
}

auto client::run(std::string_view pane_id, std::string_view command) -> result<void> {
  // `herdr pane run` types the line and presses Enter; the API does both in one pane.send_input.
  auto const enter = std::array{std::string{"enter"}};
  return done(call(_transport, _next_id, "pane.send_input", pane_params(pane_id).text("text", command).texts("keys", enter).str(),
                   std::nullopt));
}

auto client::send_text(std::string_view pane_id, std::string_view text) -> result<void> {
  return done(call(_transport, _next_id, "pane.send_text", pane_params(pane_id).text("text", text).str(), std::nullopt));
}

auto client::send_keys(std::string_view pane_id, std::span<std::string const> keys) -> result<void> {
  return done(call(_transport, _next_id, "pane.send_keys", pane_params(pane_id).texts("keys", keys).str(), std::nullopt));
}

auto client::prompt(std::string_view pane_id, std::string_view text) -> result<void> {
  return done(
      call(_transport, _next_id, "agent.prompt", object{}.text("target", pane_id).text("text", text).str(), "agent_prompted"));
}

auto client::read(std::string_view pane_id, read_source source, std::optional<std::uint32_t> lines) -> result<screen> {
  auto params = pane_params(pane_id);
  params.text("source", to_string(source)).text("format", "text").boolean("strip_ansi", true);
  if (lines) {
    params.number("lines", *lines);
  }
  auto answer = call(_transport, _next_id, "pane.read", params.str(), "pane_read");
  if (!answer) {
    return std::unexpected(std::move(answer.error()));
  }
  auto body = required_object(*answer, "read", "pane_read");
  if (!body) {
    return std::unexpected(std::move(body.error()));
  }
  auto text     = required_text(**body, "text", "pane_read");
  auto revision = unsigned_of(member(**body, "revision"));
  if (!text) {
    return std::unexpected(std::move(text.error()));
  }
  auto const* truncated = member(**body, "truncated");
  if (!revision || truncated == nullptr || !truncated->is_boolean()) {
    return std::unexpected(protocol_error("herdr's pane_read has no revision or truncated flag"));
  }
  return screen{.pane_id_   = std::string(pane_id),
                .source_    = source,
                .text_      = std::move(*text),
                .revision_  = *revision,
                .truncated_ = truncated->get_boolean()};
}

auto client::agent(std::string_view pane_id) -> result<agent_state> {
  // pane.get answers for a pane without an agent too; agent.get accepts only panes that host one.
  auto answer = call(_transport, _next_id, "pane.get", pane_params(pane_id).str(), "pane_info");
  if (!answer) {
    return std::unexpected(std::move(answer.error()));
  }
  auto pane = required_object(*answer, "pane", "pane_info");
  if (!pane) {
    return std::unexpected(std::move(pane.error()));
  }
  return read_agent(**pane, "pane_info");
}

auto client::process_info(std::string_view pane_id) -> result<processes> {
  auto answer = call(_transport, _next_id, "pane.process_info", pane_params(pane_id).str(), "pane_process_info");
  if (!answer) {
    return std::unexpected(std::move(answer.error()));
  }
  auto info = required_object(*answer, "process_info", "pane_process_info");
  if (!info) {
    return std::unexpected(std::move(info.error()));
  }
  auto result_info = processes{};
  auto pane        = required_text(**info, "pane_id", "process_info");
  if (!pane) {
    return std::unexpected(std::move(pane.error()));
  }
  result_info.pane_id_ = std::move(*pane);
  if (auto const shell = unsigned_of(member(**info, "shell_pid")); shell && *shell <= std::numeric_limits<std::uint32_t>::max()) {
    result_info.shell_pid_ = static_cast<std::uint32_t>(*shell);
  }
  if (auto const* list = member(**info, "foreground_processes"); list != nullptr && list->is_array()) {
    for (auto const& entry : list->get_array()) {
      auto const pid  = unsigned_of(member(entry, "pid"));
      auto       name = text_of(member(entry, "name"));
      if (!pid || *pid > std::numeric_limits<std::uint32_t>::max() || !name) {
        return std::unexpected(protocol_error("herdr listed a foreground process without a pid or name"));
      }
      auto added = process{.pid_  = static_cast<std::uint32_t>(*pid),
                           .name_ = std::move(*name),
                           .argv_ = {},
                           .cwd_  = text_of(member(entry, "cwd"))};
      if (auto const* argv = member(entry, "argv"); argv != nullptr && argv->is_array()) {
        for (auto const& word : argv->get_array()) {
          if (word.is_string()) {
            added.argv_.push_back(word.get_string());
          }
        }
      }
      result_info.foreground_.push_back(std::move(added));
    }
  }
  return result_info;
}

} // namespace impulsor::backend::herdr
/// @endcond
