// The session interface through `terminal_host`: each method forwards exactly one backend call (a spawn, a tab and a
// run), a backend's failure passes through unchanged, and what a terminal can't do answers `unsupported`.
#include <catch2/catch_test_macros.hpp>

import impulsor.backend;
import impulsor.session;
import std;

namespace {

namespace backend = impulsor::backend;
namespace session = impulsor::session;

auto const fixture = std::filesystem::path{"/FIXTURE"};

// A terminal host over the scripted fake, with one open group.
struct bench {
  backend::fake          fake_;
  session::terminal_host host_{fake_};
  session::group         group_;

  bench() {
    auto opened = host_.open_group("impulsor-run-1", fixture);
    REQUIRE(opened.has_value());
    group_ = *opened;
  }

  // The calls since @p mark.
  [[nodiscard]] auto since(std::size_t mark) const -> std::vector<std::string> {
    auto const& calls = fake_.calls();
    return {calls.begin() + static_cast<std::ptrdiff_t>(mark), calls.end()};
  }

  [[nodiscard]] auto mark() const -> std::size_t {
    return fake_.calls().size();
  }
};

auto request(std::string group_id) -> session::spawn_request {
  return session::spawn_request{.group_id_ = std::move(group_id),
                                .label_    = "A",
                                .cwd_      = fixture,
                                .command_  = "codex -s workspace-write",
                                .env_      = {},
                                .size_     = std::nullopt};
}

} // namespace

TEST_CASE("each operation forwards exactly one backend call", "[session][terminal_host]") {
  auto       t   = bench{};
  auto const sid = t.group_.session_id_;
  CHECK(t.group_.group_id_ == "w1");
  CHECK(t.since(0) == std::vector<std::string>{"create_workspace impulsor-run-1 /FIXTURE"});

  auto at = t.mark();
  CHECK(t.host_.info()->version_ == "fake");
  CHECK(t.since(at) == std::vector<std::string>{"ping"});

  at = t.mark();
  CHECK(t.host_.group_label("w1") == std::string{"impulsor-run-1"});
  CHECK(t.since(at) == std::vector<std::string>{"workspace_label w1"});

  at = t.mark();
  CHECK(t.host_.send_text(sid, "hello").has_value());
  CHECK(t.since(at) == std::vector<std::string>{std::format("send_text {} hello", sid)});

  at              = t.mark();
  auto const keys = std::vector<std::string>{"enter"};
  CHECK(t.host_.send_keys(sid, keys).has_value());
  CHECK(t.since(at) == std::vector<std::string>{std::format("send_keys {} enter", sid)});

  at = t.mark();
  CHECK(t.host_.prompt(sid, "Continue.").has_value());
  CHECK(t.since(at) == std::vector<std::string>{std::format("prompt {} Continue.", sid)});

  t.fake_.script_screens(sid, {"ready"});
  at = t.mark();
  CHECK(t.host_.read(sid, session::read_source::recent, 200)->text_ == "ready");
  CHECK(t.since(at) == std::vector<std::string>{std::format("read {} recent 200", sid)});

  t.fake_.script_agent(sid, "codex", {session::agent_status::working});
  at               = t.mark();
  auto const state = t.host_.status(sid);
  REQUIRE(state.has_value());
  CHECK(state->agent_ == "codex");
  CHECK(state->status_ == session::agent_status::working);
  CHECK(t.since(at) == std::vector<std::string>{std::format("agent {}", sid)});

  at = t.mark();
  CHECK(t.host_.list_processes(sid).has_value());
  CHECK(t.since(at) == std::vector<std::string>{std::format("process_info {}", sid)});

  at = t.mark();
  CHECK(t.host_.close_group("w1").has_value());
  CHECK(t.since(at) == std::vector<std::string>{"close_workspace w1"});
}

TEST_CASE("spawn opens a tab and runs the exact command line in it", "[session][terminal_host]") {
  auto       t       = bench{};
  auto const at      = t.mark();
  auto const started = t.host_.spawn(request(t.group_.group_id_));
  REQUIRE(started.has_value());
  CHECK(started->group_id_ == "w1");
  CHECK(started->tab_id_ == "t2");
  CHECK(started->session_id_ == "p2");
  CHECK(t.since(at) == std::vector<std::string>{"create_tab w1 A /FIXTURE", "run p2 codex -s workspace-write"});
}

TEST_CASE("a terminal adapter rejects direct launch before opening a tab", "[session][terminal_host]") {
  auto       t       = bench{};
  auto       attempt = request(t.group_.group_id_);
  auto const at      = t.mark();
  attempt.command_.clear();
  attempt.argv_      = {"/usr/bin/true"};
  auto const started = t.host_.spawn(attempt);
  REQUIRE_FALSE(started.has_value());
  CHECK(started.error().error_.kind_ == session::error_kind::unsupported);
  CHECK_FALSE(started.error().opened_.has_value());
  CHECK(t.since(at).empty());
}

TEST_CASE("a spawn that fails after the tab opened carries the IDs it opened", "[session][terminal_host]") {
  auto t = bench{};
  t.fake_.fail_next("run", backend::error{.kind_ = backend::error_kind::rejected, .code_ = "pane_gone", .message_ = "no shell"});
  auto const started = t.host_.spawn(request(t.group_.group_id_));
  REQUIRE_FALSE(started.has_value());
  CHECK(started.error().error_.kind_ == backend::error_kind::rejected);
  CHECK(started.error().error_.code_ == "pane_gone");
  REQUIRE(started.error().opened_.has_value());
  CHECK(started.error().opened_->group_id_ == "w1");
  CHECK(started.error().opened_->tab_id_ == "t2");
  CHECK(started.error().opened_->session_id_ == "p2");
}

TEST_CASE("a spawn that fails before the tab opened carries no IDs", "[session][terminal_host]") {
  auto t = bench{};
  t.fake_.fail_next("create_tab", backend::error{.kind_ = backend::error_kind::unreachable, .code_ = {}, .message_ = "down"});
  auto const at      = t.mark();
  auto const started = t.host_.spawn(request(t.group_.group_id_));
  REQUIRE_FALSE(started.has_value());
  CHECK(started.error().error_.kind_ == backend::error_kind::unreachable);
  CHECK_FALSE(started.error().opened_.has_value());
  CHECK(t.since(at) == std::vector<std::string>{"create_tab w1 A /FIXTURE"});
}

TEST_CASE("a spawn the terminal can't honour is unsupported and calls nothing", "[session][terminal_host]") {
  auto t        = bench{};
  auto at       = t.mark();
  auto with_env = request(t.group_.group_id_);
  with_env.env_.emplace_back("KEY", "value");
  auto const refused = t.host_.spawn(with_env);
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error().error_.kind_ == backend::error_kind::unsupported);
  CHECK_FALSE(refused.error().opened_.has_value());

  auto sized  = request(t.group_.group_id_);
  sized.size_ = session::size{.cols_ = 100, .rows_ = 30};
  CHECK(t.host_.spawn(sized).error().error_.kind_ == backend::error_kind::unsupported);

  auto with_recording            = request(t.group_.group_id_);
  with_recording.recording_path_ = fixture / "session.cast";
  auto const refused_recording   = t.host_.spawn(with_recording);
  REQUIRE_FALSE(refused_recording.has_value());
  CHECK(refused_recording.error().error_.kind_ == backend::error_kind::unsupported);
  CHECK_FALSE(refused_recording.error().opened_.has_value());
  auto const status = t.host_.recording_status(t.group_.session_id_);
  REQUIRE_FALSE(status.has_value());
  CHECK(status.error().kind_ == backend::error_kind::unsupported);
  CHECK(t.since(at).empty());
}

TEST_CASE("resize, kill and the exit status are unsupported, and call nothing", "[session][terminal_host]") {
  auto       t   = bench{};
  auto const sid = t.group_.session_id_;
  auto const at  = t.mark();
  CHECK(t.host_.resize(sid, session::size{.cols_ = 100, .rows_ = 30}).error().kind_ == backend::error_kind::unsupported);
  CHECK(t.host_.kill(sid, session::stop_signal::interrupt).error().kind_ == backend::error_kind::unsupported);
  CHECK(t.host_.exit_status_of(sid).error().kind_ == backend::error_kind::unsupported);
  CHECK(t.since(at).empty());
}

TEST_CASE("the terminal adapter cannot capture stdout and touches no pane", "[session][terminal_host][stdout]") {
  auto       t          = bench{};
  auto const at         = t.mark();
  auto       attempt    = request(t.group_.group_id_);
  attempt.stdout_limit_ = 64;
  auto const started    = t.host_.spawn(attempt);
  REQUIRE_FALSE(started.has_value());
  CHECK(started.error().error_.kind_ == session::error_kind::unsupported);
  CHECK_FALSE(started.error().opened_.has_value());

  auto const capture = t.host_.take_stdout(t.group_.session_id_);
  REQUIRE_FALSE(capture.has_value());
  CHECK(capture.error().kind_ == session::error_kind::unsupported);
  CHECK(t.since(at).empty());
}

TEST_CASE("a snapshot is the visible screen, and events and subscriptions are inert", "[session][terminal_host]") {
  auto       t   = bench{};
  auto const sid = t.group_.session_id_;
  t.fake_.script_screens(sid, {"line one\nline two"});
  auto       at       = t.mark();
  auto const snapshot = t.host_.take_snapshot(sid);
  REQUIRE(snapshot.has_value());
  CHECK(snapshot->session_id_ == sid);
  CHECK(snapshot->text_ == "line one\nline two");
  CHECK_FALSE(snapshot->cursor_.has_value());
  CHECK_FALSE(snapshot->size_.has_value());
  CHECK(t.since(at) == std::vector<std::string>{std::format("read {} visible", sid)});

  at = t.mark();
  CHECK(t.host_.events(sid, 0)->empty());
  auto       called = 0;
  auto const id     = t.host_.subscribe(sid, [&](session::event const&) { ++called; });
  REQUIRE(id.has_value());
  CHECK(t.host_.unsubscribe(*id).has_value());
  CHECK(t.host_.unsubscribe(*id).error().kind_ == backend::error_kind::rejected);
  CHECK(called == 0);
  CHECK(t.since(at).empty());
}

TEST_CASE("close closes the session's tab, and only one this host opened", "[session][terminal_host]") {
  auto       t       = bench{};
  auto const started = t.host_.spawn(request(t.group_.group_id_));
  REQUIRE(started.has_value());
  auto const at = t.mark();
  CHECK(t.host_.close("p99").error().kind_ == backend::error_kind::not_owned);
  CHECK(t.since(at).empty());
  CHECK(t.host_.close(started->session_id_).has_value());
  CHECK(t.since(at) == std::vector<std::string>{std::format("close_tab {}", started->tab_id_)});
  CHECK(t.host_.close(started->session_id_).error().kind_ == backend::error_kind::not_owned);
}

TEST_CASE("not_owned from the ownership guard passes through unchanged", "[session][terminal_host]") {
  auto       fake    = backend::fake{};
  auto const foreign = fake.create_tab("w0", "t071-A", fixture); // someone else's tab
  REQUIRE(foreign.has_value());
  auto       guard  = backend::owned{fake};
  auto       host   = session::terminal_host{guard};
  auto const before = fake.calls().size();

  auto const keys = std::vector<std::string>{"enter"};
  CHECK(host.send_text(foreign->pane_id_, "x").error().kind_ == backend::error_kind::not_owned);
  CHECK(host.send_keys(foreign->pane_id_, keys).error().kind_ == backend::error_kind::not_owned);
  CHECK(host.prompt(foreign->pane_id_, "x").error().kind_ == backend::error_kind::not_owned);
  CHECK(host.read(foreign->pane_id_, session::read_source::visible, std::nullopt).error().kind_ ==
        backend::error_kind::not_owned);
  CHECK(host.take_snapshot(foreign->pane_id_).error().kind_ == backend::error_kind::not_owned);
  CHECK(host.status(foreign->pane_id_).error().kind_ == backend::error_kind::not_owned);
  CHECK(host.list_processes(foreign->pane_id_).error().kind_ == backend::error_kind::not_owned);
  CHECK(host.close_group("w0").error().kind_ == backend::error_kind::not_owned);
  auto const spawned = host.spawn(request("w0"));
  REQUIRE_FALSE(spawned.has_value());
  CHECK(spawned.error().error_.kind_ == backend::error_kind::not_owned);
  CHECK_FALSE(spawned.error().opened_.has_value());
  CHECK(fake.calls().size() == before);
  CHECK(host.info().has_value());
}
