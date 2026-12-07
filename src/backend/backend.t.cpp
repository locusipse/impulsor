// The backend's names, the ownership guard (handoff section 9: never touch tabs or workspaces the tool didn't
// create) and the scripted fake that activities are tested against.
#include <catch2/catch_test_macros.hpp>

import impulsor.backend;
import std;

namespace {

namespace backend = impulsor::backend;

auto const fixture = std::filesystem::path{"/FIXTURE"};

} // namespace

TEST_CASE("agent statuses and read sources have herdr's names", "[backend]") {
  for (auto const status : {backend::agent_status::idle, backend::agent_status::working, backend::agent_status::blocked,
                            backend::agent_status::done, backend::agent_status::unknown}) {
    CHECK(backend::parse_agent_status(backend::to_string(status)) == status);
  }
  CHECK_FALSE(backend::parse_agent_status("sleeping").has_value());
  CHECK(backend::ready(backend::agent_status::idle));
  CHECK(backend::ready(backend::agent_status::done));
  CHECK_FALSE(backend::ready(backend::agent_status::working));
  CHECK_FALSE(backend::ready(backend::agent_status::blocked));
  CHECK(backend::to_string(backend::read_source::recent_unwrapped) == "recent_unwrapped");
}

TEST_CASE("every error kind has its name, including unsupported", "[backend]") {
  CHECK(backend::to_string(backend::error_kind::unreachable) == "unreachable");
  CHECK(backend::to_string(backend::error_kind::not_owned) == "not_owned");
  CHECK(backend::to_string(backend::error_kind::rejected) == "rejected");
  CHECK(backend::to_string(backend::error_kind::protocol) == "protocol");
  CHECK(backend::to_string(backend::error_kind::unsupported_protocol) == "unsupported_protocol");
  CHECK(backend::to_string(backend::error_kind::unsupported) == "unsupported");
}

TEST_CASE("the guard refuses a pane, tab or workspace this run didn't create, without reaching the backend", "[backend][owned]") {
  auto inner = backend::fake{};
  auto guard = backend::owned{inner};
  // A tab left by someone else (`t071-*` in the handoff): the fake has one open, but the guard never created it.
  auto const foreign = inner.create_tab("w0", "t071-A", fixture);
  REQUIRE(foreign.has_value());
  auto const before = inner.calls().size();

  auto const keys = std::vector<std::string>{"enter"};
  CHECK(guard.prompt(foreign->pane_id_, "Continue.").error().kind_ == backend::error_kind::not_owned);
  CHECK(guard.run(foreign->pane_id_, "codex").error().kind_ == backend::error_kind::not_owned);
  CHECK(guard.send_text(foreign->pane_id_, "x").error().kind_ == backend::error_kind::not_owned);
  CHECK(guard.send_keys(foreign->pane_id_, keys).error().kind_ == backend::error_kind::not_owned);
  CHECK(guard.read(foreign->pane_id_, backend::read_source::visible, std::nullopt).error().kind_ ==
        backend::error_kind::not_owned);
  CHECK(guard.agent(foreign->pane_id_).error().kind_ == backend::error_kind::not_owned);
  CHECK(guard.process_info(foreign->pane_id_).error().kind_ == backend::error_kind::not_owned);
  CHECK(guard.close_tab(foreign->tab_id_).error().kind_ == backend::error_kind::not_owned);
  CHECK(guard.close_workspace("w0").error().kind_ == backend::error_kind::not_owned);
  CHECK(guard.create_tab("w0", "mine", fixture).error().kind_ == backend::error_kind::not_owned);
  CHECK(inner.calls().size() == before);
  CHECK(guard.ping().has_value());
}

TEST_CASE("the guard passes calls on what it created, and forgets what it closed", "[backend][owned]") {
  auto       inner = backend::fake{};
  auto       guard = backend::owned{inner};
  auto const ws    = guard.create_workspace("impulsor-run-1", fixture);
  REQUIRE(ws.has_value());
  auto const second = guard.create_tab(ws->workspace_id_, "B", fixture);
  REQUIRE(second.has_value());
  CHECK(guard.owns_pane(ws->pane_id_));
  CHECK(guard.owns_pane(second->pane_id_));
  CHECK(guard.prompt(second->pane_id_, "Continue.").has_value());
  CHECK(inner.calls().back() == std::format("prompt {} Continue.", second->pane_id_));

  REQUIRE(guard.close_tab(second->tab_id_).has_value());
  CHECK_FALSE(guard.owns_pane(second->pane_id_));
  CHECK(guard.prompt(second->pane_id_, "again").error().kind_ == backend::error_kind::not_owned);

  REQUIRE(guard.close_workspace(ws->workspace_id_).has_value());
  CHECK_FALSE(guard.owns_pane(ws->pane_id_));
  CHECK(guard.create_tab(ws->workspace_id_, "C", fixture).error().kind_ == backend::error_kind::not_owned);
}

TEST_CASE("the guard reads any workspace's label, and closes one only after adopting it", "[backend][owned]") {
  auto       inner   = backend::fake{};
  auto const earlier = inner.create_workspace("impulsor-run-1", fixture); // created by an earlier run
  REQUIRE(earlier.has_value());
  auto guard = backend::owned{inner};
  CHECK(guard.workspace_label(earlier->workspace_id_) == std::string{"impulsor-run-1"});
  CHECK(guard.close_workspace(earlier->workspace_id_).error().kind_ == backend::error_kind::not_owned);
  guard.adopt(earlier->workspace_id_);
  REQUIRE(guard.close_workspace(earlier->workspace_id_).has_value());
  CHECK(guard.workspace_label(earlier->workspace_id_).error().code_ == "workspace_not_found");
  inner.set_workspace_label("w9", "someone-else");
  CHECK(guard.workspace_label("w9") == std::string{"someone-else"});
}

TEST_CASE("the guard touches an adopted pane of an earlier run's workspace, and no other pane there", "[backend][owned]") {
  auto       inner   = backend::fake{};
  auto const earlier = inner.create_workspace("impulsor-run-1", fixture); // created by an earlier run
  REQUIRE(earlier.has_value());
  auto const other = inner.create_tab(earlier->workspace_id_, "B", fixture);
  REQUIRE(other.has_value());
  auto guard = backend::owned{inner};
  CHECK(guard.read(earlier->pane_id_, backend::read_source::visible, std::nullopt).error().kind_ ==
        backend::error_kind::not_owned);
  guard.adopt_pane(earlier->workspace_id_, earlier->pane_id_);
  CHECK(guard.owns_pane(earlier->pane_id_));
  CHECK(guard.read(earlier->pane_id_, backend::read_source::visible, std::nullopt).has_value());
  CHECK(guard.send_text(earlier->pane_id_, "hello").has_value());
  CHECK_FALSE(guard.owns_pane(other->pane_id_));
  CHECK(guard.send_text(other->pane_id_, "hello").error().kind_ == backend::error_kind::not_owned);
  // Adopting a pane doesn't hand over its workspace: closing it still needs adopt().
  CHECK(guard.close_workspace(earlier->workspace_id_).error().kind_ == backend::error_kind::not_owned);
}

TEST_CASE("a failed create records nothing", "[backend][owned]") {
  auto inner = backend::fake{};
  auto guard = backend::owned{inner};
  inner.fail_next("create_workspace", backend::error{.kind_ = backend::error_kind::unreachable, .code_ = {}, .message_ = "down"});
  CHECK(guard.create_workspace("x", fixture).error().kind_ == backend::error_kind::unreachable);
  CHECK_FALSE(guard.owns_pane("p1"));
}

TEST_CASE("the fake answers scripted screens and statuses in order, then repeats the last", "[backend][fake]") {
  auto       fake = backend::fake{};
  auto const ws   = fake.create_workspace("run", fixture);
  REQUIRE(ws.has_value());
  auto const pane = ws->pane_id_;
  fake.script_screens(pane, {"starting", "ready"});
  fake.script_agent(pane, "codex", {backend::agent_status::working, backend::agent_status::done});

  CHECK(fake.read(pane, backend::read_source::recent, 200)->text_ == "starting");
  CHECK(fake.read(pane, backend::read_source::visible, std::nullopt)->text_ == "ready");
  CHECK(fake.read(pane, backend::read_source::visible, std::nullopt)->text_ == "ready");
  CHECK(fake.agent(pane)->status_ == backend::agent_status::working);
  CHECK(fake.agent(pane)->status_ == backend::agent_status::done);
  CHECK(fake.agent(pane)->agent_ == "codex");
  CHECK(fake.agent(pane)->status_ == backend::agent_status::done);
  CHECK(fake.calls()[1] == std::format("read {} recent 200", pane));
}

TEST_CASE("the fake reports an unscripted pane as having no agent, and a closed pane as gone", "[backend][fake]") {
  auto       fake = backend::fake{};
  auto const ws   = fake.create_workspace("run", fixture);
  REQUIRE(ws.has_value());
  auto const state = fake.agent(ws->pane_id_);
  REQUIRE(state.has_value());
  CHECK_FALSE(state->agent_.has_value());
  CHECK(state->status_ == backend::agent_status::unknown);
  CHECK(fake.process_info(ws->pane_id_)->foreground_.empty());

  REQUIRE(fake.close_workspace(ws->workspace_id_).has_value());
  auto const gone = fake.prompt(ws->pane_id_, "hello");
  REQUIRE_FALSE(gone.has_value());
  CHECK(gone.error().kind_ == backend::error_kind::rejected);
}

TEST_CASE("the fake fails a scripted call once, without effect", "[backend][fake]") {
  auto       fake = backend::fake{};
  auto const ws   = fake.create_workspace("run", fixture);
  REQUIRE(ws.has_value());
  fake.script_processes(
      backend::processes{.pane_id_    = ws->pane_id_,
                         .shell_pid_  = 100,
                         .foreground_ = {backend::process{
                             .pid_ = 7, .name_ = "codex", .argv_ = {"codex", "-s", "workspace-write"}, .cwd_ = "/FIXTURE"}}});
  fake.fail_next("prompt", backend::error{.kind_ = backend::error_kind::unreachable, .code_ = {}, .message_ = "socket gone"});
  CHECK(fake.prompt(ws->pane_id_, "first").error().kind_ == backend::error_kind::unreachable);
  CHECK(fake.prompt(ws->pane_id_, "second").has_value());
  auto const info = fake.process_info(ws->pane_id_);
  REQUIRE(info.has_value());
  REQUIRE(info->foreground_.size() == 1U);
  CHECK(info->foreground_.front().argv_.at(1) == "-s");
}

TEST_CASE("the fake reacts to a successful run or prompt in a pane, as its agent would", "[backend][fake]") {
  auto       fake = backend::fake{};
  auto const ws   = fake.create_workspace("run", fixture);
  REQUIRE(ws.has_value());
  auto prompts = 0;
  fake.on_call("run", ws->pane_id_, [&fake, pane = ws->pane_id_] { fake.script_screens(pane, {"ready"}); });
  fake.on_call("prompt", ws->pane_id_, [&prompts] { ++prompts; });
  REQUIRE(fake.run(ws->pane_id_, "codex").has_value());
  CHECK(fake.read(ws->pane_id_, backend::read_source::visible, std::nullopt)->text_ == "ready");
  fake.fail_next("prompt", backend::error{.kind_ = backend::error_kind::unreachable, .code_ = {}, .message_ = "socket gone"});
  CHECK_FALSE(fake.prompt(ws->pane_id_, "first").has_value());
  CHECK(prompts == 0);
  CHECK(fake.prompt(ws->pane_id_, "second").has_value());
  CHECK(fake.prompt("p99", "elsewhere").error().kind_ == backend::error_kind::rejected);
  CHECK(prompts == 1);
}

TEST_CASE("the fake answers a screen scripted for one source ahead of those scripted for every source", "[backend][fake]") {
  auto       fake = backend::fake{};
  auto const ws   = fake.create_workspace("run", fixture);
  REQUIRE(ws.has_value());
  fake.script_screens(ws->pane_id_, {"any"});
  fake.script_screens(ws->pane_id_, backend::read_source::recent, {"status"});
  CHECK(fake.read(ws->pane_id_, backend::read_source::visible, std::nullopt)->text_ == "any");
  CHECK(fake.read(ws->pane_id_, backend::read_source::recent, 200)->text_ == "status");
  CHECK(fake.read(ws->pane_id_, backend::read_source::recent, 200)->text_ == "status");
  CHECK(fake.read(ws->pane_id_, backend::read_source::visible, std::nullopt)->text_ == "any");
}
