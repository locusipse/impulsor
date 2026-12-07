// The Claude Code reader on synthetic inputs: hook payloads in the shapes of the hooks reference, and transcript
// records in the layout of a local transcript (record types and keys only; no text was copied). Nothing here was
// recorded from a run yet (architecture 3.4: not verified).
#include <catch2/catch_test_macros.hpp>
#include <glaze/json.hpp>

import impulsor.host.claude;
import std;

namespace {

namespace claude = impulsor::host::claude;

auto at(std::string_view text) -> claude::timestamp {
  auto const parsed = claude::parse_time(text);
  REQUIRE(parsed.has_value());
  return *parsed;
}

// A file under the temporary directory, removed afterwards.
class temp_file {
  std::filesystem::path _path;

public:
  temp_file()
      : _path(std::filesystem::temp_directory_path() /
              std::format("impulsor-claude-{}.jsonl", std::chrono::steady_clock::now().time_since_epoch().count())) {
  }
  ~temp_file() {
    auto error = std::error_code{};
    std::filesystem::remove(_path, error);
  }
  temp_file(temp_file const&)                    = delete;
  auto operator=(temp_file const&) -> temp_file& = delete;
  temp_file(temp_file&&)                         = delete;
  auto operator=(temp_file&&) -> temp_file&      = delete;

  [[nodiscard]] auto path() const -> std::filesystem::path const& {
    return _path;
  }
  auto append(std::string_view text) const -> void {
    std::ofstream(_path, std::ios::binary | std::ios::app) << text;
  }
  auto replace(std::string_view text) const -> void {
    std::ofstream(_path, std::ios::binary | std::ios::trunc) << text;
  }
};

auto hook(std::string_view time, std::string_view body) -> std::string {
  auto line = claude::spool_line(body, at(time));
  REQUIRE(line.has_value());
  return *line + "\n";
}

constexpr auto session = std::string_view{"5f0c0000-0000-4000-8000-000000000001"};

auto event(std::string_view name, std::string_view extra = "") -> std::string {
  return std::format(R"({{"session_id":"{}","transcript_path":"/FIXTURE/t.jsonl","cwd":"/FIXTURE","permission_mode":"default",)"
                     R"("hook_event_name":"{}"{}}})",
                     session, name, extra);
}

} // namespace

TEST_CASE("times parse to the millisecond, with or without a fraction", "[claude][time]") {
  CHECK(claude::parse_time("2026-12-01T10:00:00Z") == claude::parse_time("2026-12-01T10:00:00.000Z"));
  CHECK(*claude::parse_time("2026-12-01T10:00:00.5Z") - *claude::parse_time("2026-12-01T10:00:00Z") ==
        std::chrono::milliseconds{500});
  CHECK(*claude::parse_time("2026-12-01T10:00:00.123456Z") - *claude::parse_time("2026-12-01T10:00:00Z") ==
        std::chrono::milliseconds{123});
  CHECK_FALSE(claude::parse_time("2026-12-01 10:00:00Z").has_value());
  CHECK_FALSE(claude::parse_time("2026-02-30T10:00:00Z").has_value());
}

TEST_CASE("a tail reads complete lines as the file grows, and reports a missing or replaced file (R4)", "[claude][tail]") {
  auto const file = temp_file{};
  auto       tail = claude::line_tail(file.path());
  CHECK(tail.poll() == claude::poll_status::missing);
  file.append("one\ntw");
  CHECK(tail.poll() == claude::poll_status::advanced);
  CHECK(std::ranges::equal(tail.lines(), std::vector<std::string>{"one"}));
  CHECK(tail.poll() == claude::poll_status::unchanged);
  file.append("o\n");
  CHECK(tail.poll() == claude::poll_status::advanced);
  CHECK(std::ranges::equal(tail.lines(), std::vector<std::string>{"one", "two"}));
  file.replace("x\n");
  CHECK(tail.poll() == claude::poll_status::truncated);
  CHECK(tail.poll() == claude::poll_status::truncated);
}

TEST_CASE("a spool line keeps a hook's fields, and only the digest of a prompt", "[claude][hooks]") {
  auto const line = hook("2026-12-01T10:00:01.250Z", event("UserPromptSubmit", R"(,"prompt":"Run T-001.","prompt_id":"p1")"));
  CHECK(line.contains("Run T-001.")); // the spool holds the hook's input as given; the reader keeps only a digest
  auto const parsed = claude::parse_hook_line(line, 3);
  REQUIRE(parsed.has_value());
  CHECK(parsed->line_ == 3U);
  CHECK(parsed->event_ == "UserPromptSubmit");
  CHECK(parsed->session_id_ == session);
  CHECK(parsed->received_at_ == at("2026-12-01T10:00:01.250Z"));
  CHECK(parsed->prompt_sha256_.value_or("").size() == 64U);
  CHECK(parsed->prompt_id_ == "p1");
  CHECK(parsed->cwd_ == "/FIXTURE");

  auto const stop = claude::parse_hook_line(
      hook("2026-12-01T10:00:09Z",
           event("SubagentStop", R"(,"stop_hook_active":false,"agent_id":"a1","agent_type":"Explore",)"
                                 R"("agent_transcript_path":"/FIXTURE/a1.jsonl","last_assistant_message":"Done.")")),
      4);
  REQUIRE(stop.has_value());
  CHECK(stop->stop_hook_active_ == false);
  CHECK(stop->agent_id_ == "a1");
  CHECK(stop->agent_type_ == "Explore");
  CHECK(stop->agent_transcript_path_ == "/FIXTURE/a1.jsonl");
  CHECK(stop->last_message_ == "Done.");

  CHECK_FALSE(claude::spool_line("[1,2]", at("2026-12-01T10:00:00Z")).has_value());
  CHECK_FALSE(claude::spool_line(R"({"session_id":"s"})", at("2026-12-01T10:00:00Z")).has_value());
  CHECK_FALSE(claude::parse_hook_line("not json", 1).has_value());
  CHECK_FALSE(claude::parse_hook_line(R"({"received_at":"2026-12-01T10:00:00Z"})", 1).has_value());
}

TEST_CASE("the test settings file registers the hook command for every event the driver reads", "[claude][settings]") {
  auto const text     = claude::settings_json(R"(/opt/impulsor claude-hook --spool "/runs/r 1/spool.jsonl")");
  auto       settings = glz::generic{};
  REQUIRE_FALSE(glz::read_json(settings, text));
  auto const& hooks = settings.get_object().at("hooks").get_object();
  CHECK(hooks.size() == claude::hooked_events.size());
  for (auto const name : claude::hooked_events) {
    INFO(name);
    REQUIRE(hooks.contains(name));
    auto const& handler =
        hooks.at(std::string(name)).get_array().front().get_object().at("hooks").get_array().front().get_object();
    CHECK(handler.at("type").get_string() == "command");
    CHECK(handler.at("command").get_string() == R"(/opt/impulsor claude-hook --spool "/runs/r 1/spool.jsonl")");
  }
}

TEST_CASE("the hooks confirm a send, end its turn, and raise a pending approval as a host signal (R3, R10)", "[claude][hooks]") {
  auto const file = temp_file{};
  file.append(hook("2026-12-01T10:00:00Z", event("SessionStart", R"(,"source":"startup")")));
  file.append(hook("2026-12-01T10:00:05Z", event("UserPromptSubmit", R"(,"prompt":"Earlier.")")));
  file.append(hook("2026-12-01T10:00:06Z", event("Stop", R"(,"stop_hook_active":false,"last_assistant_message":"Old.")")));
  file.append(hook("2026-12-01T10:00:20Z", R"({"session_id":"other","hook_event_name":"UserPromptSubmit","prompt":"x"})"));
  file.append(hook("2026-12-01T10:00:21Z", event("UserPromptSubmit", R"(,"prompt":"Now.")")));
  file.append(hook("2026-12-01T10:00:25Z", event("PermissionRequest", R"(,"tool_name":"Bash","tool_input":{"command":"ls"})")));
  file.append("garbage\n");
  auto log = claude::spool(file.path());
  CHECK(log.poll() == claude::poll_status::advanced);
  CHECK(log.events().size() == 6U);
  CHECK(log.bad_lines() == 1U);

  auto pending = claude::observe_hooks(log.events(), session, at("2026-12-01T10:00:20Z"));
  REQUIRE(pending.prompt_submitted_.has_value());
  CHECK(pending.prompt_submitted_->received_at_ == at("2026-12-01T10:00:21Z")); // not the other session's
  CHECK_FALSE(pending.stopped_.has_value());
  REQUIRE(pending.approval_pending_.has_value());
  CHECK(pending.approval_pending_->tool_name_ == "Bash");

  // The approval was dealt with by a person; the turn went on and ended.
  file.append(hook("2026-12-01T10:01:00Z", event("SubagentStop", R"(,"agent_id":"a1","agent_type":"general-purpose")")));
  file.append(hook("2026-12-01T10:01:30Z", event("Stop", R"(,"stop_hook_active":false,"last_assistant_message":"Finished.")")));
  CHECK(log.poll() == claude::poll_status::advanced);
  auto const ended = claude::observe_hooks(log.events(), session, at("2026-12-01T10:00:20Z"));
  CHECK_FALSE(ended.approval_pending_.has_value());
  REQUIRE(ended.stopped_.has_value());
  CHECK(ended.stopped_->last_message_ == "Finished.");
  CHECK(ended.subagents_stopped_.size() == 1U);

  // A permission_prompt notification is a pending approval too.
  file.append(
      hook("2026-12-01T10:02:00Z",
           event("Notification", R"(,"message":"Claude needs your permission","notification_type":"permission_prompt")")));
  CHECK(log.poll() == claude::poll_status::advanced);
  CHECK(claude::observe_hooks(log.events(), session, at("2026-12-01T10:01:45Z")).approval_pending_.has_value());
  CHECK_FALSE(claude::observe_hooks(log.events(), session, at("2026-12-01T10:03:00Z")).approval_pending_.has_value());
}

TEST_CASE("transcript turns run from a typed prompt to an end_turn reply; tool results and subagents don't split them",
          "[claude][transcript]") {
  auto const lines = std::vector<std::string>{
      R"({"type":"session-owner","accountUuid":"acct","organizationUuid":"org","sessionId":"s"})",
      R"({"type":"user","uuid":"u1","parentUuid":null,"sessionId":"s","timestamp":"2026-12-01T10:00:00.000Z","isSidechain":false,"message":{"role":"user","content":"Run T-001."}})",
      R"({"type":"assistant","uuid":"a1","parentUuid":"u1","sessionId":"s","timestamp":"2026-12-01T10:00:02.000Z","isSidechain":false,"message":{"role":"assistant","stop_reason":"tool_use","content":[{"type":"thinking","thinking":"…"},{"type":"tool_use","name":"Bash","input":{}}]}})",
      R"({"type":"user","uuid":"r1","parentUuid":"a1","sessionId":"s","timestamp":"2026-12-01T10:00:03.000Z","isSidechain":false,"message":{"role":"user","content":[{"type":"tool_result","content":"ok"}]}})",
      R"({"type":"assistant","uuid":"s1","parentUuid":"r1","sessionId":"s","timestamp":"2026-12-01T10:00:04.000Z","isSidechain":true,"message":{"role":"assistant","stop_reason":"end_turn","content":[{"type":"text","text":"subagent"}]}})",
      R"({"type":"assistant","uuid":"a2","parentUuid":"r1","sessionId":"s","timestamp":"2026-12-01T10:00:09.000Z","isSidechain":false,"message":{"role":"assistant","stop_reason":"end_turn","content":[{"type":"text","text":"Round started."}]}})",
      R"({"type":"user","uuid":"u2","parentUuid":"a2","sessionId":"s","timestamp":"2026-12-01T10:05:00.000Z","isSidechain":false,"message":{"role":"user","content":[{"type":"text","text":"Continue."}]}})",
      R"({"type":"assistant","uuid":"a3","parentUuid":"u2","sessionId":"s","timestamp":"2026-12-01T10:05:02.000Z","isSidechain":false,"message":{"role":"assistant","stop_reason":"tool_use","content":[{"type":"tool_use","name":"Task","input":{}}]}})",
      "not json",
  };
  auto records = std::vector<claude::transcript_record>{};
  for (auto const [index, line] : std::views::enumerate(lines)) {
    if (auto parsed = claude::parse_transcript_line(line, static_cast<std::size_t>(index) + 1)) {
      records.push_back(std::move(*parsed));
    }
  }
  REQUIRE(records.size() == 7U); // session-owner and the bad line are skipped
  CHECK(records.front().prompt_);
  CHECK(records[2].tool_result_);
  CHECK_FALSE(records[2].prompt_);

  auto const turns = claude::read_turns(records);
  REQUIRE(turns.size() == 2U);
  CHECK(turns[0].prompt_uuid_ == "u1");
  CHECK(turns[0].ended_ == at("2026-12-01T10:00:09Z"));
  CHECK(turns[0].reply_ == "Round started.");
  CHECK(turns[0].tool_uses_ == std::vector<std::string>{"Bash"});
  CHECK(turns[0].sidechain_records_ == 1U);
  CHECK(turns[1].prompt_uuid_ == "u2");
  CHECK(turns[1].running());
  CHECK(turns[1].tool_uses_ == std::vector<std::string>{"Task"});
}

TEST_CASE("the opening context is the chain's records before its first answer, with Claude Code's identity (R12, R20, R21)",
          "[claude][opening]") {
  auto const markers = std::vector<std::string>{"planar:run", "absent:skill"};
  auto       lines   = std::vector<std::string>{
      R"({"type":"user","isSidechain":false,"version":"2.1.333","entrypoint":"cli","uuid":"u1","message":{"role":"user","content":"Hi."}})",
      R"({"type":"attachment","isSidechain":false,"version":"2.1.333","attachment":{"type":"skill_listing","content":"- planar:run: run a round"}})",
  };
  auto const partial = claude::read_opening_context(lines, markers);
  CHECK_FALSE(partial.ready_);
  CHECK_FALSE(partial.lists("planar:run")); // not a result until the first answer
  CHECK(partial.version_ == "2.1.333");
  CHECK(partial.entrypoint_ == "cli");

  lines.emplace_back(R"({"type":"assistant","isSidechain":false,"uuid":"a1","message":{"role":"assistant","content":[]}})");
  lines.emplace_back(R"({"type":"user","isSidechain":false,"message":{"role":"user","content":"absent:skill later"}})");
  auto const done = claude::read_opening_context(lines, markers);
  CHECK(done.ready_);
  CHECK(done.skill_list_);
  CHECK(done.records_before_ == 2U);
  CHECK(done.lists("planar:run"));
  CHECK_FALSE(done.lists("absent:skill")); // only what came before the first answer counts
}

TEST_CASE("a subagent's own transcript is read on its own chain", "[claude][opening]") {
  auto const markers = std::vector<std::string>{"planar:run"};
  auto const lines   = std::vector<std::string>{
      R"({"type":"user","isSidechain":true,"version":"2.1.333","entrypoint":"cli","message":{"role":"user","content":"Task."}})",
      R"({"type":"user","isSidechain":false,"message":{"role":"user","content":"planar:run in the parent's chain"}})",
      R"({"type":"assistant","isSidechain":true,"message":{"role":"assistant","content":[]}})",
  };
  auto const context = claude::read_opening_context(lines, markers);
  CHECK(context.ready_);
  CHECK_FALSE(context.lists("planar:run"));
  CHECK(context.records_before_ == 1U);
}

// Claude Code 2.1.334's screens, abridged: the input box between two rules, and its "Teach auto mode" dialog, which
// replaced the box after the first turn of a live probe (2026-12-01).
constexpr auto idle_screen   = std::string_view{"\u276f Reply with the word ready.\n\n\u23fa ready\n\n"
                                                "\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\n"
                                                "\u276f \n"
                                                "\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\n"
                                                "  ? for shortcuts\n"};
constexpr auto dialog_screen = std::string_view{"\u276f Reply with the word ready.\n\n\u23fa ready\n\n"
                                                "\u2594\u2594\u2594\u2594\u2594\u2594\u2594\u2594\u2594\u2594\u2594\u2594\n"
                                                "  Teach auto mode about your environment?\n\n"
                                                "    How you use Claude here     Mixed\n"
                                                "  \u276f Also scan shell history     on\n"
                                                "    Continue\n\n"
                                                "  \u2191/\u2193 to navigate \u00b7 Space to toggle \u00b7 Esc to cancel\n"};

TEST_CASE("the input box shows only under a rule; a dialog replacing it doesn't count", "[claude][screen]") {
  CHECK(claude::input_box_showing(idle_screen));
  CHECK_FALSE(claude::input_box_showing(dialog_screen));
  // A past prompt in the scrollback isn't the box.
  CHECK_FALSE(claude::input_box_showing("\u276f Reply with the word ready.\n\n\u23fa ready\n"));
  CHECK_FALSE(claude::input_box_showing(""));
}

namespace {

auto parsed_hook(std::string_view time, std::string_view name, std::string_view extra) -> claude::hook_event {
  auto const line = hook(time, event(name, extra));
  auto       got  = claude::parse_hook_line(line.substr(0, line.size() - 1), 1);
  REQUIRE(got.has_value());
  return *got;
}

auto record(std::string_view line) -> claude::transcript_record {
  auto got = claude::parse_transcript_line(line, 1);
  REQUIRE(got.has_value());
  return *got;
}

} // namespace

TEST_CASE("a notification Claude Code submits names its task; a typed prompt names none", "[claude][background]") {
  auto const note = parsed_hook("2026-12-01T10:00:00Z", "UserPromptSubmit",
                                R"(,"prompt":"<task-notification>\n<task-id>ag-1</task-id>\n<status>completed</status>")");
  CHECK(note.task_id_ == "ag-1");
  CHECK(note.prompt_sha256_.has_value());
  CHECK_FALSE(parsed_hook("2026-12-01T10:00:00Z", "UserPromptSubmit", R"(,"prompt":"Tell me about <task-id>x</task-id>")")
                  .task_id_.has_value());
  CHECK(parsed_hook("2026-12-01T10:00:00Z", "SubagentStop", R"(,"agent_id":"in-1","agent_type":"")").internal_subagent());
  CHECK(parsed_hook("2026-12-01T10:00:00Z", "SubagentStart", R"(,"agent_id":"in-1")").internal_subagent());
  CHECK_FALSE(parsed_hook("2026-12-01T10:00:00Z", "SubagentStop", R"(,"agent_id":"a","agent_type":"general-purpose")")
                  .internal_subagent());
  CHECK(std::ranges::contains(claude::hooked_events, std::string_view{"SubagentStart"}));
  CHECK(parsed_hook("2026-12-01T10:00:00Z", "Stop", R"(,"effort":{"level":"medium"})").effort_ == "medium");
  CHECK_FALSE(parsed_hook("2026-12-01T10:00:00Z", "Stop", "").effort_.has_value());
}

TEST_CASE("an Agent started in the background is read from its tool result", "[claude][background]") {
  auto const launched = record(R"({"type":"user","isSidechain":false,"message":{"role":"user","content":[)"
                               R"({"type":"tool_result","tool_use_id":"t1","content":"launched"}]},)"
                               R"("toolUseResult":{"isAsync":true,"status":"async_launched","agentId":"ag-1"}})");
  CHECK(launched.async_agents_ == std::vector<std::string>{"ag-1"});
  auto const waited =
      record(R"({"type":"user","isSidechain":false,"message":{"role":"user","content":[)"
             R"({"type":"tool_result","tool_use_id":"t1","content":"sub-ok"}]},"toolUseResult":{"agentId":"ag-2"}})");
  CHECK(waited.async_agents_.empty());
}

// Campaign conductor-s2-20261203-2: the main session resumed a finished agent with SendMessage; the agent answered
// through a <task-notification> after the turn's Stop, and the turn ended at that Stop without its answer.
TEST_CASE("an agent resumed with SendMessage is read from its tool result and its turn waits for it", "[claude][background]") {
  auto const resumed = record(R"({"type":"user","isSidechain":false,"timestamp":"2026-12-03T10:46:54.424Z",)"
                              R"("message":{"role":"user","content":[{"type":"tool_result","tool_use_id":"t2","content":"ok"}]},)"
                              R"("toolUseResult":{"success":true,"message":"Resuming agent ag-1","resumedAgentId":"ag-1",)"
                              R"("revivedAgentId":"ag-1"}})");
  CHECK(resumed.async_agents_ == std::vector<std::string>{"ag-1"});
  auto const failed = record(R"({"type":"user","isSidechain":false,"message":{"role":"user","content":[)"
                             R"({"type":"tool_result","tool_use_id":"t2","content":"no"}]},)"
                             R"("toolUseResult":{"success":false,"resumedAgentId":"ag-2"}})");
  CHECK(failed.async_agents_.empty());

  auto const transcript = std::vector<claude::transcript_record>{resumed};
  auto       events     = std::vector<claude::hook_event>{
      parsed_hook("2026-12-03T10:46:52Z", "UserPromptSubmit", R"(,"prompt":"send the agent: status?")"),
      parsed_hook("2026-12-03T10:46:55Z", "Stop", R"(,"last_assistant_message":"sent","background_tasks":[])")};
  auto const submitted = at("2026-12-03T10:46:52Z");
  auto const waiting   = claude::follow_turn(events, session, submitted, transcript);
  CHECK_FALSE(waiting.stopped_.has_value());
  CHECK(waiting.pending_ == std::vector<std::string>{"ag-1"});

  events.push_back(parsed_hook("2026-12-03T10:47:05Z", "UserPromptSubmit",
                               R"(,"prompt":"<task-notification><task-id>ag-1</task-id></task-notification>")"));
  events.push_back(
      parsed_hook("2026-12-03T10:47:07Z", "Stop", R"(,"last_assistant_message":"its answer","background_tasks":[])"));
  auto const done = claude::follow_turn(events, session, submitted, transcript);
  REQUIRE(done.stopped_.has_value());
  CHECK(done.stopped_->last_message_ == "its answer");
  CHECK(done.continued_by_ == std::vector<std::string>{"ag-1"});
}

TEST_CASE("a skill's load names the folder it was read from", "[claude][isolation]") {
  auto const loaded = record(R"({"type":"user","isMeta":true,"isSidechain":false,"sourceToolUseID":"t1","message":)"
                             R"({"role":"user","content":[{"type":"text","text":"Base directory for this skill: )"
                             R"(/w/plugins/planar/skills/run\n\n# Run"}]}})");
  CHECK(loaded.skill_base_ == "/w/plugins/planar/skills/run");
  // The same words typed by a person aren't a load.
  auto const typed = record(R"({"type":"user","isSidechain":false,"message":{"role":"user","content":)"
                            R"("Base directory for this skill: /elsewhere"}})");
  CHECK_FALSE(typed.skill_base_.has_value());
}

TEST_CASE("a message typed mid-turn is read from its queued_command attachment and opens no turn", "[claude][queue]") {
  // The shape Claude Code 2.1 writes when a person types while it works (structure only).
  auto const line   = std::string{R"({"type":"attachment","isSidechain":false,"uuid":"q1","sessionId":"s",)"
                                  R"("timestamp":"2026-12-02T21:12:00.000Z","attachment":{"type":"queued_command",)"
                                  R"("prompt":"Amend it.","commandMode":"prompt","origin":{"kind":"human"}}})"};
  auto const queued = claude::parse_transcript_line(line, 7);
  REQUIRE(queued.has_value());
  CHECK(queued->queued_prompt_ == "Amend it.");
  CHECK(queued->type_ == "attachment");
  CHECK_FALSE(queued->prompt_);
  CHECK(queued->line_ == 7);
  CHECK(claude::read_turns(std::vector{*queued}).empty());
  // A notification queued the same way, and other attachments, aren't read.
  CHECK_FALSE(claude::parse_transcript_line(R"({"type":"attachment","attachment":{"type":"queued_command",)"
                                            R"("prompt":"<task-notification>","commandMode":"task-notification"}})",
                                            1)
                  .has_value());
  CHECK_FALSE(
      claude::parse_transcript_line(R"({"type":"attachment","attachment":{"type":"deferred_tools_record"}})", 1).has_value());
}

TEST_CASE("a turn's first Stop is where it yielded, even after a notification came mid-turn", "[claude][background]") {
  // Campaign t071-claude-20261202-5, C1: the worker finished before the session's turn stopped, and Claude Code
  // submitted its notification with no Stop in between.
  auto const events = std::vector<claude::hook_event>{
      parsed_hook("2026-12-02T10:40:32Z", "UserPromptSubmit", R"(,"prompt":"Run T-001.")"),
      parsed_hook("2026-12-02T10:42:12Z", "UserPromptSubmit",
                  R"(,"prompt":"<task-notification><task-id>ag-1</task-id></task-notification>")"),
      parsed_hook("2026-12-02T10:43:25Z", "Stop", R"(,"last_assistant_message":"first","background_tasks":[])"),
      parsed_hook("2026-12-02T10:43:45Z", "Stop", R"(,"last_assistant_message":"second","background_tasks":[])")};
  auto const progress = claude::follow_turn(events, session, at("2026-12-02T10:40:32Z"), {});
  REQUIRE(progress.first_stop_.has_value());
  CHECK(progress.first_stop_->last_message_ == "first");
}

TEST_CASE("a turn with a background agent ends only after the notification turn stops", "[claude][background]") {
  auto const transcript = std::vector<claude::transcript_record>{record(
      R"({"type":"user","isSidechain":false,"timestamp":"2026-12-01T10:00:21.000Z","message":{"role":"user",)"
      R"("content":[{"type":"tool_result","tool_use_id":"t1","content":"x"}]},"toolUseResult":{"isAsync":true,"agentId":"ag-1"}})")};
  auto       events     = std::vector<claude::hook_event>{
      parsed_hook("2026-12-01T10:00:20Z", "UserPromptSubmit", R"(,"prompt":"Start one.")"),
      parsed_hook("2026-12-01T10:00:25Z", "Stop", R"(,"last_assistant_message":"still running","background_tasks":[])")};
  auto const submitted = at("2026-12-01T10:00:20Z");

  auto waiting = claude::follow_turn(events, session, submitted, transcript);
  CHECK_FALSE(waiting.stopped_.has_value());
  CHECK(waiting.last_stop_->last_message_ == "still running");
  CHECK(waiting.pending_ == std::vector<std::string>{"ag-1"});
  // Without the transcript, the first Stop ends it.
  CHECK(claude::follow_turn(events, session, submitted, {}).stopped_.has_value());

  events.push_back(parsed_hook("2026-12-01T10:00:27Z", "UserPromptSubmit",
                               R"(,"prompt":"<task-notification><task-id>ag-1</task-id></task-notification>")"));
  auto answering = claude::follow_turn(events, session, submitted, transcript);
  CHECK_FALSE(answering.stopped_.has_value());
  CHECK(answering.pending_.empty());
  CHECK(answering.continued_by_ == std::vector<std::string>{"ag-1"});

  events.push_back(parsed_hook("2026-12-01T10:00:28Z", "Stop", R"(,"last_assistant_message":"sub-ok","background_tasks":[])"));
  auto const done = claude::follow_turn(events, session, submitted, transcript);
  REQUIRE(done.stopped_.has_value());
  CHECK(done.stopped_->last_message_ == "sub-ok");
  // Where the turn yielded stays its own first Stop.
  REQUIRE(done.first_stop_.has_value());
  CHECK(done.first_stop_->last_message_ == "still running");

  // A prompt someone typed ends the following: what it starts is another turn.
  auto typed = std::vector<claude::hook_event>{events.begin(), events.begin() + 2};
  typed.push_back(parsed_hook("2026-12-01T10:00:26Z", "UserPromptSubmit", R"(,"prompt":"Next.")"));
  typed.push_back(parsed_hook("2026-12-01T10:00:29Z", "Stop", R"(,"last_assistant_message":"other","background_tasks":[])"));
  auto const cut = claude::follow_turn(typed, session, submitted, transcript);
  CHECK_FALSE(cut.stopped_.has_value());
  CHECK(cut.last_stop_->last_message_ == "still running");
}
