// The Codex reader against the redacted rollouts of T-071's runs (testdata/README.md), ported from the prototype's
// test_codex_reader.py. Each case names the finding or requirement it guards.
#include <catch2/catch_test_macros.hpp>

import impulsor.host.codex;
import std;

namespace {

namespace codex = impulsor::host::codex;

auto const sessions       = std::filesystem::path{IMPULSOR_CODEX_TESTDATA} / "sessions";
auto const installed_root = std::string{"plugins/cache/planar/"};

// Thread IDs of the redacted fixtures.
constexpr auto run1_b   = std::string_view{"01a22851-e500-7602-b6f6-6daf8829db47"};
constexpr auto rerun3_b = std::string_view{"01a2295e-f25d-7ea3-9bfe-a649bcff0196"};

auto rollout_path(std::string_view thread_id) -> std::filesystem::path {
  for (auto const& entry : std::filesystem::recursive_directory_iterator(sessions)) {
    auto const name = entry.path().filename().string();
    if (name.starts_with("rollout-") && name.ends_with(std::format("-{}.jsonl", thread_id))) {
      return entry.path();
    }
  }
  FAIL("no fixture for " << thread_id);
  return {};
}

auto read_text(std::filesystem::path const& path) -> std::string {
  auto file = std::ifstream(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

// The fixture's lines, each with its newline.
auto fixture_lines(std::string_view thread_id) -> std::vector<std::string> {
  auto const text  = read_text(rollout_path(thread_id));
  auto       lines = std::vector<std::string>{};
  for (auto start = std::size_t{}; start < text.size();) {
    auto const end = text.find('\n', start);
    auto const cut = end == std::string::npos ? text.size() : end + 1;
    lines.push_back(text.substr(start, cut - start));
    start = cut;
  }
  return lines;
}

auto joined(std::span<std::string const> lines) -> std::string {
  auto text = std::string{};
  for (auto const& line : lines) {
    text += line;
  }
  return text;
}

auto loaded(std::string_view thread_id) -> codex::rollout {
  auto result = codex::load(rollout_path(thread_id));
  REQUIRE(result.has_value());
  return std::move(*result);
}

auto const markers = std::vector<std::string>{installed_root};

} // namespace

// ---- The opening context (findings 14, 19, 20; R20) -------------------------------------------------------------

TEST_CASE("the opening context is ready exactly from the first user message, on every cut", "[codex][opening]") {
  auto const lines = fixture_lines(run1_b);
  // Run 1 chat B: session_meta, task_started, developer lines 3 to 7, the user message at line 8.
  auto const user_line = std::size_t{8};
  REQUIRE(codex::rollout::parse(lines[7]).records_.front().role_ == "user");
  for (auto count = std::size_t{1}; count <= lines.size(); ++count) {
    INFO("lines " << count);
    auto const parsed  = codex::rollout::parse(joined(std::span(lines).first(count)));
    auto const opening = codex::read_opening_context(parsed.records_, markers);
    CHECK(opening.ready_ == (count >= user_line));
    CHECK(opening.lists(installed_root) == (count >= user_line)); // absent so far is not a result
  }
}

TEST_CASE("a half-written last line is a partial tail and never makes the context ready", "[codex][opening]") {
  auto const lines = fixture_lines(run1_b);
  for (auto count = std::size_t{1}; count <= 12; ++count) {
    auto const& line    = lines[count - 1];
    auto const  content = line.size() - 1; // without its newline
    for (auto const fraction : {0.25, 0.5, 0.95}) {
      INFO("line " << count << " cut at " << fraction);
      auto const keep   = std::max<std::size_t>(1, static_cast<std::size_t>(static_cast<double>(content) * fraction));
      auto const text   = joined(std::span(lines).first(count - 1)) + line.substr(0, keep);
      auto const parsed = codex::rollout::parse(text);
      CHECK(parsed.partial_tail_);
      CHECK(parsed.bad_lines_ == 0U);
      CHECK(codex::read_opening_context(parsed.records_, markers).ready_ == (count - 1 >= 8));
    }
  }
}

TEST_CASE("session_meta's skill heading is not the opening context (gate 14 F1)", "[codex][opening]") {
  auto const lines = fixture_lines(run1_b);
  REQUIRE(lines[0].contains(codex::skills_mark));
  auto const parsed = codex::rollout::parse(lines[0] + lines[7]);
  CHECK_FALSE(codex::read_opening_context(parsed.records_, markers).ready_);
}

TEST_CASE("an opening without the skill list is not ready", "[codex][opening]") {
  auto       lines = fixture_lines(run1_b);
  auto const cut   = std::vector<std::string>{lines[0], lines[1], lines[2], lines[5], lines[6], lines[7]}; // drop 4 and 5
  CHECK_FALSE(codex::read_opening_context(codex::rollout::parse(joined(cut)).records_, markers).ready_);
}

TEST_CASE("the opening context with the installed root renamed is ready and doesn't list it", "[codex][opening]") {
  auto lines = fixture_lines(run1_b);
  lines.resize(20);
  for (auto& line : lines) {
    for (auto at = line.find(installed_root); at != std::string::npos; at = line.find(installed_root, at)) {
      line.replace(at, installed_root.size(), "plugins/cache/renamed/");
    }
  }
  auto const opening = codex::read_opening_context(codex::rollout::parse(joined(lines)).records_, markers);
  CHECK(opening.ready_);
  CHECK_FALSE(opening.lists(installed_root));
}

TEST_CASE("run 1 lists the installed plugin and rerun 3 doesn't (positive and real negative controls)", "[codex][opening]") {
  auto const listed = codex::read_opening_context(loaded(run1_b).records_, markers);
  auto const clean  = codex::read_opening_context(loaded(rerun3_b).records_, markers);
  CHECK((listed.ready_ && listed.lists(installed_root)));
  CHECK((clean.ready_ && !clean.lists(installed_root)));
}

// ---- Turns and tool calls (finding 32; R19) ---------------------------------------------------------------------

TEST_CASE("run 1 chat B has six typed turns", "[codex][turns]") {
  auto const turns = codex::read_turns(loaded(run1_b).records_);
  REQUIRE(turns.size() == 6U);
  for (auto const& turn : turns) {
    CHECK(turn.end_type_ == "task_complete");
    CHECK_FALSE(turn.turn_id_.empty());
    REQUIRE(turn.started_time_.has_value());
    REQUIRE(turn.ended_time_.has_value());
    CHECK(*turn.started_time_ < *turn.ended_time_);
    CHECK(turn.last_message_.value_or("").starts_with("[redacted reply"));
  }
}

TEST_CASE("tool calls carry their arguments (finding 32)", "[codex][turns]") {
  auto const turns   = codex::read_turns(loaded(run1_b).records_);
  auto       waits   = std::set<std::string>{};
  auto       spawned = std::optional<codex::tool_call>{};
  auto       execs   = std::vector<codex::tool_call>{};
  for (auto const& turn : turns) {
    for (auto const& call : turn.calls_named("wait_agent")) {
      waits.insert(codex::argument(call, "timeout_ms").value_or("?"));
    }
    if (auto spawns = turn.calls_named("spawn_agent"); !spawns.empty() && !spawned) {
      spawned = spawns.front();
    }
    std::ranges::copy(turn.calls_named("exec"), std::back_inserter(execs));
  }
  CHECK(waits == std::set<std::string>{"60000", "15000", "10000"});
  REQUIRE(spawned.has_value());
  CHECK(spawned->kind_ == "function_call");
  CHECK(codex::argument_names(*spawned) ==
        std::vector<std::string>{"fork_turns", "message", "model", "reasoning_effort", "task_name"});
  REQUIRE_FALSE(execs.empty());
  for (auto const& call : execs) {
    CHECK(call.kind_ == "custom_tool_call");
    CHECK(codex::argument(call, "input").has_value());
  }
}

TEST_CASE("an end with no running turn is ignored (R19's zero-length pair)", "[codex][turns]") {
  auto const parsed = codex::rollout::parse(
      R"({"type":"session_meta","payload":{"id":"x"}}
{"timestamp":"2026-11-28T10:00:00.000Z","type":"event_msg","payload":{"type":"task_complete","turn_id":"z"}}
{"timestamp":"2026-11-28T10:00:00.000Z","type":"event_msg","payload":{"type":"turn_aborted","turn_id":"z"}}
{"timestamp":"2026-11-28T10:00:01.000Z","type":"event_msg","payload":{"type":"task_started","turn_id":"t1"}}
)");
  auto const turns = codex::read_turns(parsed.records_);
  REQUIRE(turns.size() == 1U);
  CHECK(turns.front().running());
}

TEST_CASE("records within a rollout are in ordinal order, since times tie (R6)", "[codex][turns][time]") {
  // Lines written out of ordinal order, with the turn's start and end in the same millisecond.
  auto const parsed = codex::rollout::parse(
      R"({"timestamp":"2026-11-28T10:00:00.000Z","ordinal":0,"type":"session_meta","payload":{"id":"x"}}
{"timestamp":"2026-11-28T10:00:01.000Z","ordinal":2,"type":"event_msg","payload":{"type":"task_complete","turn_id":"t1"}}
{"timestamp":"2026-11-28T10:00:01.000Z","ordinal":1,"type":"event_msg","payload":{"type":"task_started","turn_id":"t1"}}
)");
  REQUIRE(parsed.records_.size() == 3U);
  CHECK(parsed.records_[0].type_ == "session_meta");
  CHECK(parsed.records_[1].payload_type_ == "task_started");
  CHECK(parsed.records_[1].line_ == 3U);
  CHECK(parsed.records_[2].payload_type_ == "task_complete");
  CHECK(parsed.records_[2].line_ == 2U);
  auto const turns = codex::read_turns(parsed.records_);
  REQUIRE(turns.size() == 1U);
  CHECK_FALSE(turns.front().running());
  CHECK(turns.front().end_type_ == "task_complete");
}

TEST_CASE("read_turns can see the thread as of a time", "[codex][turns]") {
  auto const records = loaded(run1_b).records_;
  auto const turns   = codex::read_turns(records);
  REQUIRE(turns.front().ended_time_.has_value());
  auto const cut = codex::read_turns(records, turns.front().ended_time_);
  REQUIRE(cut.size() == 1U);
  CHECK_FALSE(cut.front().running());
}

TEST_CASE("the parent's SubAgentActivity names its depth-1 children", "[codex][subagents]") {
  auto started = std::set<std::string>{};
  for (auto const& event : codex::read_subagent_activity(loaded(run1_b).records_)) {
    if (event.kind_ == "started") {
      started.insert(event.agent_thread_id_);
    }
  }
  CHECK(started == std::set<std::string>{"01a2285a-558c-7cb2-99dd-85aefc9625c6", "01a2285d-43c8-7cb0-bfac-eba0074f78b0",
                                         "01a22856-7a56-7103-8f55-2743e9fafc60", "01a22854-d364-7f41-a356-1b4b03159376"});
}

// ---- Surfaces (findings 25, 29) --------------------------------------------------------------------------------

TEST_CASE("every fixture was written by the Codex version the reader was checked against", "[codex][surface]") {
  auto count = 0;
  for (auto const& entry : std::filesystem::recursive_directory_iterator(sessions)) {
    if (entry.path().extension() != ".jsonl") {
      continue;
    }
    auto const parsed = codex::load(entry.path());
    REQUIRE(parsed.has_value());
    auto const surface = codex::read_surface(parsed->records_);
    REQUIRE(surface.has_value());
    CHECK(surface->cli_version_ == std::string{codex::version_checked});
    ++count;
  }
  CHECK(count == 23);
}

TEST_CASE("TUI and codex exec rollouts read the same (finding 29)", "[codex][surface]") {
  auto const tui = codex::read_surface(loaded(run1_b).records_);
  REQUIRE(tui.has_value());
  CHECK(tui->source_ == "vscode");
  CHECK(tui->originator_ == "codex-tui");
  CHECK(tui->cwd_ == "/FIXTURE");
  // K7-1 had the plugin enabled; K7-2 and K7-3 didn't.
  for (auto const& [thread_id, listed] :
       std::vector<std::pair<std::string_view, bool>>{{"01a218c2-57ca-7242-ab03-0d41c3772271", true},
                                                      {"01a22937-aa12-7a00-97f7-20fdc1e60641", false},
                                                      {"01a2297a-4a34-7932-8b31-530ba94833f5", false}}) {
    INFO(thread_id);
    auto const records = loaded(thread_id).records_;
    auto const surface = codex::read_surface(records);
    REQUIRE(surface.has_value());
    CHECK(surface->source_ == "exec");
    CHECK(surface->cwd_.value_or("").starts_with("/FIXTURE"));
    auto const opening = codex::read_opening_context(records, markers);
    CHECK(opening.ready_);
    CHECK(opening.lists(installed_root) == listed);
  }
}

TEST_CASE("a subagent's surface names its parent and depth", "[codex][surface]") {
  auto const surface = codex::read_surface(loaded("01a22860-6dc8-7992-b56e-c451df19b581").records_);
  REQUIRE(surface.has_value());
  CHECK(surface->source_ == "subagent");
  CHECK(surface->depth_ == 2);
  CHECK(surface->parent_thread_id_ == "01a2285d-43c8-7cb0-bfac-eba0074f78b0");
}

// ---- Times (R6) ------------------------------------------------------------------------------------------------

TEST_CASE("times parse as times: ISO with Z or an offset, epoch seconds and milliseconds, durations", "[codex][time]") {
  auto const a = codex::parse_time("2026-11-29T17:19:56.306Z");
  REQUIRE(a.has_value());
  CHECK(codex::parse_time("2026-11-29T12:19:56.306-05:00") == a);
  CHECK(codex::parse_time("2026-11-29T17:19:56.306000+00:00") == a);
  CHECK(codex::from_epoch(1795972796306) == *a);
  CHECK(std::chrono::floor<std::chrono::seconds>(codex::from_epoch(1795972796)) == std::chrono::floor<std::chrono::seconds>(*a));
  CHECK(codex::parse_time("2026-11-29T17:19:56.3Z") < codex::parse_time("2026-11-29T17:19:56.30001Z"));
  CHECK_FALSE(codex::parse_time("2026-11-29T17:19:56").has_value()); // no offset
  CHECK_FALSE(codex::parse_time("2026-02-30T00:00:00Z").has_value());
  CHECK(codex::from_duration(2, 500'000'000) == std::chrono::milliseconds{2500});
}

// ---- Fixture privacy ---------------------------------------------------------------------------------------------

TEST_CASE("the committed fixtures carry no account, token, personal path or user name", "[codex][privacy]") {
  auto const forbidden = std::vector<std::string_view>{
      "@", "auth", "token", "creator_user_id", "creator_account_id", R"(base_instructions": {"text": "You)"};
  auto const home     = std::string{std::getenv("HOME") != nullptr ? std::getenv("HOME") : "/nonexistent-home"};
  auto const user     = std::string{std::getenv("USER") != nullptr ? std::getenv("USER") : ""};
  auto const personal = std::regex(R"(/(?:Users|home)/(?!HOME))");
  auto const quoted   = std::regex(R"re("(?:text|last_agent_message|input|output)": "([^"]*)")re");
  auto       files    = 0;
  for (auto const& entry : std::filesystem::recursive_directory_iterator(sessions)) {
    if (entry.path().extension() != ".jsonl") {
      continue;
    }
    ++files;
    INFO(entry.path().filename().string());
    auto const text  = read_text(entry.path());
    auto       lower = text;
    std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (auto const needle : forbidden) {
      // Words are matched in any case; the others exactly, as the prototype's test did.
      auto const word = std::ranges::all_of(needle, [](unsigned char c) { return std::isalpha(c) != 0; });
      CHECK_FALSE((word ? lower : text).contains(needle));
    }
    CHECK_FALSE(text.contains(home));
    CHECK_FALSE(std::regex_search(text, personal));
    if (user.size() >= 3) {
      CHECK_FALSE(std::regex_search(text, std::regex("\\b" + user + "\\b", std::regex::icase)));
    }
    for (auto match = std::sregex_iterator(text.begin(), text.end(), quoted); match != std::sregex_iterator(); ++match) {
      CHECK((*match)[1].str().starts_with("[redacted "));
    }
  }
  CHECK(files >= 20);
}
