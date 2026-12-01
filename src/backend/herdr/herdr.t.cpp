// Contract tests for the herdr backend against herdr's own API schema (testdata/herdr-api-schema.json, from
// `herdr api schema --json`, herdr 0.8.2, protocol 20): every request the client sends, and every answer it is
// tested with, validates against that schema. herdr is never started; the socket transport is tested against a
// listener in this process.
#include <catch2/catch_test_macros.hpp>
#include <glaze/json.hpp>

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

import impulsor.backend;
import impulsor.backend.herdr;
import std;

namespace {

namespace backend = impulsor::backend;
namespace herdr   = impulsor::backend::herdr;
using node        = glz::generic;

auto const fixture = std::filesystem::path{"/FIXTURE"};

auto read_file(std::filesystem::path const& path) -> std::string {
  auto file = std::ifstream(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

auto parse(std::string_view text) -> node {
  auto value = node{};
  REQUIRE_FALSE(glz::read_json(value, text));
  return value;
}

auto member(node const& value, std::string_view name) -> node const* {
  if (!value.is_object()) {
    return nullptr;
  }
  auto const& members = value.get_object();
  auto const  found   = members.find(name);
  return found == members.end() ? nullptr : &found->second;
}

// ---- A JSON Schema validator for the keywords herdr's schema uses ----------------------------------------------
// type, const, enum, required, properties, additionalProperties, items, $ref, anyOf, oneOf and minimum. Objects are
// closed: a member that neither the schema nor one of its anyOf/oneOf alternatives names is an error even where the
// schema allows extras, so a misspelt parameter fails here instead of being ignored by herdr. format, default,
// pattern and the property-count keywords are not checked.
class validator {
  node const& _root;

  auto resolve(std::string_view reference) const -> node const* {
    if (!reference.starts_with("#/")) {
      return nullptr;
    }
    auto const* at   = &_root;
    auto        rest = reference.substr(2);
    while (!rest.empty() && at != nullptr) {
      auto const slash = rest.find('/');
      at               = member(*at, rest.substr(0, slash));
      rest             = slash == std::string_view::npos ? std::string_view{} : rest.substr(slash + 1);
    }
    return at;
  }

  static auto type_matches(node const& value, std::string_view type) -> bool {
    if (type == "object") {
      return value.is_object();
    }
    if (type == "array") {
      return value.is_array();
    }
    if (type == "string") {
      return value.is_string();
    }
    if (type == "boolean") {
      return value.is_boolean();
    }
    if (type == "null") {
      return value.is_null();
    }
    if (type == "number") {
      return value.is_number();
    }
    if (type == "integer") {
      return value.is_number() && value.get_number() == std::floor(value.get_number());
    }
    return false;
  }

  // The member names @p schema declares, with those of its $ref target and its anyOf/oneOf alternatives.
  auto declared_names(node const& schema, std::set<std::string>& names) const -> void {
    if (auto const* reference = member(schema, "$ref"); reference != nullptr) {
      if (auto const* target = resolve(reference->get_string()); target != nullptr) {
        declared_names(*target, names);
      }
    }
    if (auto const* properties = member(schema, "properties"); properties != nullptr) {
      for (auto const& [name, ignored] : properties->get_object()) {
        names.insert(name);
      }
    }
    for (auto const keyword : {std::string_view{"anyOf"}, std::string_view{"oneOf"}}) {
      if (auto const* alternatives = member(schema, keyword); alternatives != nullptr) {
        for (auto const& alternative : alternatives->get_array()) {
          declared_names(alternative, names);
        }
      }
    }
  }

  static auto equal(node const& left, node const& right) -> bool {
    return glz::write_json(left).value_or("") == glz::write_json(right).value_or("");
  }

public:
  explicit validator(node const& root) : _root(root) {
  }

  // Appends what is wrong with @p value under @p schema to @p errors.
  // @p closed is false for a $ref target or a combinator's alternative, whose names the caller has already checked.
  auto check(node const& value, node const& schema, std::string const& where, std::vector<std::string>& errors,
             bool closed = true) const -> void {
    if (closed && value.is_object()) {
      auto names = std::set<std::string>{};
      declared_names(schema, names);
      for (auto const& [name, ignored] : value.get_object()) {
        if (!names.contains(name)) {
          errors.push_back(std::format("{}: {} isn't in the schema", where, name));
        }
      }
    }
    if (auto const* reference = member(schema, "$ref"); reference != nullptr) {
      auto const* target = resolve(reference->get_string());
      if (target == nullptr) {
        errors.push_back(std::format("{}: unresolved {}", where, reference->get_string()));
        return;
      }
      check(value, *target, where, errors, false);
    }
    if (auto const* type = member(schema, "type"); type != nullptr) {
      auto matched = false;
      if (type->is_string()) {
        matched = type_matches(value, type->get_string());
      } else if (type->is_array()) {
        for (auto const& each : type->get_array()) {
          matched = matched || type_matches(value, each.get_string());
        }
      }
      if (!matched) {
        errors.push_back(std::format("{}: {} is not of type {}", where, glz::write_json(value).value_or(""),
                                     glz::write_json(*type).value_or("")));
        return;
      }
    }
    if (auto const* constant = member(schema, "const"); constant != nullptr && !equal(value, *constant)) {
      errors.push_back(std::format("{}: expected {}", where, glz::write_json(*constant).value_or("")));
    }
    if (auto const* choices = member(schema, "enum"); choices != nullptr) {
      if (std::ranges::none_of(choices->get_array(), [&](node const& choice) { return equal(value, choice); })) {
        errors.push_back(std::format("{}: {} is not one of {}", where, glz::write_json(value).value_or(""),
                                     glz::write_json(*choices).value_or("")));
      }
    }
    if (auto const* minimum = member(schema, "minimum");
        minimum != nullptr && value.is_number() && value.get_number() < minimum->get_number()) {
      errors.push_back(std::format("{}: below the minimum", where));
    }
    if (value.is_object()) {
      auto const* properties = member(schema, "properties");
      if (auto const* required = member(schema, "required"); required != nullptr) {
        for (auto const& name : required->get_array()) {
          if (member(value, name.get_string()) == nullptr) {
            errors.push_back(std::format("{}: missing {}", where, name.get_string()));
          }
        }
      }
      auto const* extra = member(schema, "additionalProperties");
      for (auto const& [name, child] : value.get_object()) {
        auto const* declared = properties == nullptr ? nullptr : member(*properties, name);
        if (declared != nullptr) {
          check(child, *declared, where + "." + name, errors);
        } else if (extra != nullptr && extra->is_object()) {
          check(child, *extra, where + "." + name, errors);
        }
      }
    }
    if (auto const* items = member(schema, "items"); items != nullptr && value.is_array()) {
      auto index = std::size_t{};
      for (auto const& child : value.get_array()) {
        check(child, *items, std::format("{}[{}]", where, index++), errors);
      }
    }
    for (auto const keyword : {std::string_view{"anyOf"}, std::string_view{"oneOf"}}) {
      if (auto const* alternatives = member(schema, keyword); alternatives != nullptr) {
        auto matches = std::size_t{};
        for (auto const& alternative : alternatives->get_array()) {
          auto inner = std::vector<std::string>{};
          check(value, alternative, where, inner, false);
          matches += inner.empty() ? 1U : 0U;
        }
        if (matches == 0U || (keyword == "oneOf" && matches > 1U)) {
          errors.push_back(std::format("{}: {} alternatives of {} match", where, matches, keyword));
        }
      }
    }
  }
};

// The committed schema, parsed once.
auto schema() -> node const& {
  static auto const parsed = parse(read_file(std::filesystem::path{IMPULSOR_HERDR_TESTDATA} / "herdr-api-schema.json"));
  return parsed;
}

auto errors_against(std::string_view text, std::string_view which) -> std::vector<std::string> {
  auto const  value  = parse(text);
  auto const* target = member(*member(schema(), "schemas"), which);
  REQUIRE(target != nullptr);
  auto errors = std::vector<std::string>{};
  validator(schema()).check(value, *target, std::string(which), errors);
  return errors;
}

// ---- A transport that answers from a script, checking every request against the schema -------------------------

// Builds a response line for a request, given the request's ID.
using responder = std::function<std::string(std::string const& id)>;

class scripted final : public herdr::transport {
public:
  std::vector<std::string> requests_;
  std::deque<responder>    answers_;

  auto exchange(std::string_view request) -> backend::result<std::string> override {
    requests_.emplace_back(request);
    auto const errors = errors_against(request, "request");
    INFO(request);
    for (auto const& each : errors) {
      UNSCOPED_INFO(each);
    }
    CHECK(errors.empty());
    if (answers_.empty()) {
      return std::unexpected(
          backend::error{.kind_ = backend::error_kind::unreachable, .code_ = {}, .message_ = "no answer scripted"});
    }
    auto const id     = member(parse(request), "id")->get_string();
    auto       answer = answers_.front()(id);
    answers_.pop_front();
    return answer;
  }
};

// A success response with @p result, checked against the schema before the client sees it.
auto success(std::string result) -> responder {
  return [result = std::move(result)](std::string const& id) {
    auto       line   = std::format(R"({{"id":"{}","result":{}}})", id, result);
    auto const errors = errors_against(line, "success_response");
    INFO(line);
    for (auto const& each : errors) {
      UNSCOPED_INFO(each);
    }
    CHECK(errors.empty());
    return line;
  };
}

auto failure(std::string_view code, std::string_view message) -> responder {
  return [code = std::string(code), message = std::string(message)](std::string const& id) {
    auto line = std::format(R"({{"id":"{}","error":{{"code":"{}","message":"{}"}}}})", id, code, message);
    CHECK(errors_against(line, "error_response").empty());
    return line;
  };
}

constexpr auto pong = R"({"type":"pong","version":"0.8.2","protocol":20,"capabilities":{"live_handoff":false}})";
constexpr auto workspace_info =
    R"({"workspace_id":"w7","number":3,"label":"impulsor-run","focused":false,"pane_count":1,"tab_count":1,"active_tab_id":"t7","agent_status":"unknown"})";
constexpr auto tab_info =
    R"({"tab_id":"t7","workspace_id":"w7","number":1,"label":"A","focused":false,"pane_count":1,"agent_status":"unknown"})";
constexpr auto pane_info =
    R"({"pane_id":"p7","terminal_id":"term7","workspace_id":"w7","tab_id":"t7","focused":false,"agent_status":"done","agent":"codex","revision":12})";
constexpr auto agent_info =
    R"({"pane_id":"p7","terminal_id":"term7","workspace_id":"w7","tab_id":"t7","focused":false,"agent_status":"working","revision":13})";

} // namespace

TEST_CASE("the committed schema is protocol 20, and has every method the client calls", "[herdr][contract]") {
  CHECK(member(schema(), "protocol")->get_number() == herdr::protocol_checked);
  auto methods = std::set<std::string>{};
  for (auto const& alternative : member(*member(*member(schema(), "schemas"), "request"), "oneOf")->get_array()) {
    methods.insert(member(*member(*member(alternative, "properties"), "method"), "const")->get_string());
  }
  for (auto const* used :
       {"ping", "workspace.create", "workspace.close", "tab.create", "tab.close", "pane.send_input", "pane.send_text",
        "pane.send_keys", "agent.prompt", "pane.read", "pane.get", "pane.process_info", "workspace.get"}) {
    INFO(used);
    CHECK(methods.contains(used));
  }
}

TEST_CASE("the validator rejects what herdr's schema forbids", "[herdr][contract]") {
  CHECK_FALSE(errors_against(R"({"id":"1","method":"pane.send_text","params":{"pane_id":"p"}})", "request").empty());
  CHECK_FALSE(errors_against(R"({"id":"1","method":"pane.send_text","params":{"pane_id":"p","text":"x","txet":"y"}})", "request")
                  .empty());
  CHECK_FALSE(
      errors_against(R"({"id":"1","method":"pane.read","params":{"pane_id":"p","source":"everything"}})", "request").empty());
  CHECK_FALSE(errors_against(R"({"id":"1","method":"no.such.method","params":{}})", "request").empty());
  CHECK(errors_against(R"({"id":"1","method":"pane.send_text","params":{"pane_id":"p","text":"x"}})", "request").empty());
}

TEST_CASE("every call sends a request in the schema's shape and reads an answer in the schema's shape", "[herdr][contract]") {
  auto via     = scripted{};
  auto client  = herdr::client{via};
  via.answers_ = {
      success(pong),
      success(std::format(R"({{"type":"workspace_created","workspace":{},"tab":{},"root_pane":{}}})", workspace_info, tab_info,
                          pane_info)),
      success(std::format(R"({{"type":"tab_created","tab":{},"root_pane":{}}})", tab_info, pane_info)),
      success(R"({"type":"ok"})"),
      success(R"({"type":"ok"})"),
      success(R"({"type":"ok"})"),
      success(std::format(R"({{"type":"agent_prompted","agent":{}}})", agent_info)),
      success(
          R"({"type":"pane_read","read":{"pane_id":"p7","workspace_id":"w7","tab_id":"t7","source":"recent","format":"text","text":"> ready","revision":14,"truncated":true}})"),
      success(std::format(R"({{"type":"pane_info","pane":{}}})", pane_info)),
      success(
          R"({"type":"pane_process_info","process_info":{"pane_id":"p7","shell_pid":100,"foreground_processes":[{"pid":7,"name":"codex","argv":["codex","-s","workspace-write"],"cwd":"/FIXTURE"}]}})"),
      success(std::format(R"({{"type":"workspace_info","workspace":{}}})", workspace_info)),
      success(R"({"type":"ok"})"),
      success(R"({"type":"ok"})"),
  };

  auto const server = client.check();
  REQUIRE(server.has_value());
  CHECK(server->version_ == "0.8.2");

  auto const ws = client.create_workspace("impulsor-run", fixture);
  REQUIRE(ws.has_value());
  CHECK(ws->workspace_id_ == "w7");
  CHECK(ws->tab_id_ == "t7");
  CHECK(ws->pane_id_ == "p7");

  auto const tb = client.create_tab("w7", "A", fixture);
  REQUIRE(tb.has_value());
  CHECK(tb->pane_id_ == "p7");

  CHECK(client.run("p7", "cd /FIXTURE && codex -s workspace-write -a on-request").has_value());
  CHECK(client.send_text("p7", "/status").has_value());
  auto const enter = std::vector<std::string>{"enter"};
  CHECK(client.send_keys("p7", enter).has_value());
  CHECK(client.prompt("p7", "Continue.").has_value());

  auto const screen = client.read("p7", backend::read_source::recent, 200);
  REQUIRE(screen.has_value());
  CHECK(screen->text_ == "> ready");
  CHECK(screen->revision_ == 14U);
  CHECK(screen->truncated_);

  auto const state = client.agent("p7");
  REQUIRE(state.has_value());
  CHECK(state->agent_ == "codex");
  CHECK(state->status_ == backend::agent_status::done);

  auto const info = client.process_info("p7");
  REQUIRE(info.has_value());
  CHECK(info->shell_pid_ == 100U);
  REQUIRE(info->foreground_.size() == 1U);
  CHECK(info->foreground_.front().name_ == "codex");
  CHECK(info->foreground_.front().argv_ == std::vector<std::string>{"codex", "-s", "workspace-write"});

  auto const label = client.workspace_label("w7");
  REQUIRE(label.has_value());
  CHECK(*label == "impulsor-run");

  CHECK(client.close_tab("t7").has_value());
  CHECK(client.close_workspace("w7").has_value());

  // The exact methods, in order; the run is one send_input with the command and Enter.
  auto methods = std::vector<std::string>{};
  for (auto const& request : via.requests_) {
    methods.push_back(member(parse(request), "method")->get_string());
  }
  CHECK(methods == std::vector<std::string>{"ping", "workspace.create", "tab.create", "pane.send_input", "pane.send_text",
                                            "pane.send_keys", "agent.prompt", "pane.read", "pane.get", "pane.process_info",
                                            "workspace.get", "tab.close", "workspace.close"});
  auto const run = parse(via.requests_[3]);
  CHECK(member(*member(run, "params"), "keys")->get_array().front().get_string() == "enter");
  CHECK_FALSE(member(*member(parse(via.requests_[1]), "params"), "focus")->get_boolean());
}

TEST_CASE("a pane without an agent reads as unknown", "[herdr][contract]") {
  auto via         = scripted{};
  auto client      = herdr::client{via};
  via.answers_     = {success(
      R"({"type":"pane_info","pane":{"pane_id":"p1","terminal_id":"x","workspace_id":"w1","tab_id":"t1","focused":true,"agent_status":"unknown","agent":null,"revision":0}})")};
  auto const state = client.agent("p1");
  REQUIRE(state.has_value());
  CHECK_FALSE(state->agent_.has_value());
  CHECK(state->status_ == backend::agent_status::unknown);
}

TEST_CASE("herdr's error is reported as rejected, with its code and message", "[herdr][contract]") {
  auto via        = scripted{};
  auto client     = herdr::client{via};
  via.answers_    = {failure("pane_not_found", "no pane p9")};
  auto const sent = client.prompt("p9", "hello");
  REQUIRE_FALSE(sent.has_value());
  CHECK(sent.error().kind_ == backend::error_kind::rejected);
  CHECK(sent.error().code_ == "pane_not_found");
  CHECK(sent.error().message_ == "no pane p9");
}

TEST_CASE("an answer outside the protocol is a protocol error, not a guess", "[herdr][contract]") {
  auto via     = scripted{};
  auto client  = herdr::client{via};
  via.answers_ = {
      [](std::string const&) { return std::string{"not json"}; },
      [](std::string const&) { return std::string{R"({"id":"someone-else","result":{"type":"ok"}})"}; },
      success(R"({"type":"ok"})"),
      [](std::string const& id) {
        return std::format(R"({{"id":"{}","result":{{"type":"pane_info","pane":{{"pane_id":"p1","agent_status":"sleeping"}}}}}})",
                           id);
      },
      [](std::string const& id) { return std::format(R"({{"id":"{}"}})", id); },
  };
  CHECK(client.ping().error().kind_ == backend::error_kind::protocol);
  CHECK(client.ping().error().kind_ == backend::error_kind::protocol);
  CHECK(client.ping().error().kind_ == backend::error_kind::protocol); // `ok` where `pong` is due
  CHECK(client.agent("p1").error().kind_ == backend::error_kind::protocol);
  CHECK(client.close_tab("t1").error().kind_ == backend::error_kind::protocol);
}

TEST_CASE("check refuses a herdr that speaks another protocol", "[herdr][contract]") {
  auto via           = scripted{};
  auto client        = herdr::client{via};
  via.answers_       = {[](std::string const& id) {
    return std::format(
        R"({{"id":"{}","result":{{"type":"pong","version":"0.9.4","protocol":21,"capabilities":{{"live_handoff":true}}}}}})", id);
  }};
  auto const checked = client.check();
  REQUIRE_FALSE(checked.has_value());
  CHECK(checked.error().kind_ == backend::error_kind::unsupported_protocol);
  CHECK(checked.error().message_.contains("0.9.4"));
}

TEST_CASE("the ownership guard over herdr never sends a request for a pane it didn't create", "[herdr][owned]") {
  auto via    = scripted{};
  auto client = herdr::client{via};
  auto guard  = backend::owned{client};
  CHECK(guard.prompt("p-not-ours", "Continue.").error().kind_ == backend::error_kind::not_owned);
  CHECK(via.requests_.empty());
}

// ---- The socket transport, against a listener in this process ---------------------------------------------------

namespace {

// Listens on a Unix socket in a short temporary path, and answers each connection with @p reply (or nothing).
class listener {
  std::filesystem::path _path;
  int                   _fd{-1};
  std::jthread          _thread;

public:
  std::string received_;

  explicit listener(std::optional<std::string> reply, std::chrono::milliseconds delay = {})
      : _path(std::filesystem::path{"/tmp"} / std::format("impulsor-{}.sock", ::getpid())) {
    std::filesystem::remove(_path);
    _fd                = ::socket(AF_UNIX, SOCK_STREAM, 0);
    auto address       = sockaddr_un{};
    address.sun_family = AF_UNIX;
    std::ranges::copy(_path.string(), static_cast<char*>(address.sun_path));
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    REQUIRE(::bind(_fd, reinterpret_cast<sockaddr const*>(&address), sizeof(address)) == 0);
    REQUIRE(::listen(_fd, 1) == 0);
    _thread = std::jthread([this, reply = std::move(reply), delay] {
      auto const peer = ::accept(_fd, nullptr, nullptr);
      if (peer < 0) {
        return;
      }
      auto buffer = std::array<char, 4096>{};
      while (!received_.contains('\n')) {
        auto const got = ::recv(peer, buffer.data(), buffer.size(), 0);
        if (got <= 0) {
          break;
        }
        received_.append(buffer.data(), static_cast<std::size_t>(got));
      }
      std::this_thread::sleep_for(delay);
      if (reply) {
        // The client may have given up by now: a write to it must fail, not raise SIGPIPE.
#if defined(SO_NOSIGPIPE)
        auto const on = 1;
        ::setsockopt(peer, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
#if defined(MSG_NOSIGNAL)
        ::send(peer, reply->data(), reply->size(), MSG_NOSIGNAL);
#else
        ::send(peer, reply->data(), reply->size(), 0);
#endif
      }
      ::close(peer);
    });
  }
  ~listener() {
    ::shutdown(_fd, SHUT_RDWR);
    if (_thread.joinable()) {
      _thread.join();
    }
    ::close(_fd);
    std::filesystem::remove(_path);
  }
  listener(listener const&)                    = delete;
  auto operator=(listener const&) -> listener& = delete;

  [[nodiscard]] auto path() const -> std::filesystem::path const& {
    return _path;
  }
};

} // namespace

TEST_CASE("the socket transport writes one request line and reads one response line", "[herdr][socket]") {
  auto answer = std::string{
      R"({"id":"impulsor-1","result":{"type":"pong","version":"0.8.2","protocol":20,"capabilities":{"live_handoff":false}}})"};
  auto const tail   = std::string{"\n{\"ignored\":true}\n"};
  auto       server = std::optional<listener>{};
  server.emplace(answer + tail);
  auto       via     = herdr::socket_transport{server->path(), std::chrono::seconds{5}};
  auto       client  = herdr::client{via};
  auto const checked = client.check();
  server.reset();
  REQUIRE(checked.has_value());
  CHECK(checked->protocol_ == 20U);
}

TEST_CASE("the socket transport reports a missing socket, a silent server and a timeout as unreachable", "[herdr][socket]") {
  auto missing = herdr::socket_transport{"/tmp/impulsor-no-such.sock", std::chrono::milliseconds{200}};
  CHECK(missing.exchange("{}").error().kind_ == backend::error_kind::unreachable);

  {
    auto server = listener{std::nullopt};
    auto via    = herdr::socket_transport{server.path(), std::chrono::seconds{5}};
    CHECK(via.exchange(R"({"id":"x"})").error().kind_ == backend::error_kind::unreachable);
  }
  {
    auto       server = listener{std::string{"{}\n"}, std::chrono::milliseconds{800}};
    auto       via    = herdr::socket_transport{server.path(), std::chrono::milliseconds{200}};
    auto const late   = via.exchange(R"({"id":"x"})");
    REQUIRE_FALSE(late.has_value());
    CHECK(late.error().message_.contains("in time"));
  }
}

TEST_CASE("the default socket is HERDR_SOCKET_PATH, else under the home folder", "[herdr][socket]") {
  auto const* saved = std::getenv("HERDR_SOCKET_PATH"); // NOLINT(concurrency-mt-unsafe)
  auto const  kept  = saved == nullptr ? std::optional<std::string>{} : std::optional<std::string>{saved};
  ::setenv("HERDR_SOCKET_PATH", "/run/herdr/test.sock", 1); // NOLINT(concurrency-mt-unsafe)
  CHECK(herdr::default_socket_path() == std::filesystem::path{"/run/herdr/test.sock"});
  ::unsetenv("HERDR_SOCKET_PATH"); // NOLINT(concurrency-mt-unsafe)
  auto const fallback = herdr::default_socket_path();
  REQUIRE(fallback.has_value());
  CHECK(fallback->filename() == "herdr.sock");
  CHECK(fallback->parent_path().filename() == "herdr");
  if (kept) {
    ::setenv("HERDR_SOCKET_PATH", kept->c_str(), 1); // NOLINT(concurrency-mt-unsafe)
  }
}
