// Incremental reading (R4): the offset-based rollout tail and the sessions index, with descendants at any depth
// (findings 15, 16 and 31). Ported in part from the prototype's test_codex_reader.py `Descendants` cases.
#include <catch2/catch_test_macros.hpp>

import impulsor.host.codex;
import std;

namespace {

namespace codex = impulsor::host::codex;

auto const sessions       = std::filesystem::path{IMPULSOR_CODEX_TESTDATA} / "sessions";
auto const installed_root = std::string{"plugins/cache/planar/"};
auto const markers        = std::vector<std::string>{installed_root};

constexpr auto run1_b   = std::string_view{"01a22851-e500-7602-b6f6-6daf8829db47"};
constexpr auto rerun3_b = std::string_view{"01a2295e-f25d-7ea3-9bfe-a649bcff0196"};
constexpr auto rerun3_c = std::string_view{"01a2296f-d05c-7423-9eff-75e7e6bf7eb9"};

auto const run1_b_descendants =
    std::map<std::string, std::size_t>{{"01a2285a-558c-7cb2-99dd-85aefc9625c6", 1}, {"01a2285d-43c8-7cb0-bfac-eba0074f78b0", 1},
                                       {"01a22860-6dc8-7992-b56e-c451df19b581", 2}, {"01a2285e-d86d-7392-9d74-060fe0c8e47c", 2},
                                       {"01a22856-7a56-7103-8f55-2743e9fafc60", 1}, {"01a22854-d364-7f41-a356-1b4b03159376", 1}};
auto const rerun3_b_descendants =
    std::map<std::string, std::size_t>{{"01a22962-24db-7013-ad1f-9e48959be706", 1}, {"01a22964-918a-7793-96d5-a460b60d4c96", 1},
                                       {"01a22967-b6cb-77e3-954f-968521b6b8d6", 1}, {"01a2296a-7533-7363-a778-1a738e5d370f", 1},
                                       {"01a2296d-fc6c-77d1-bae7-87a446e8e3e6", 2}, {"01a2296c-0f7b-7493-b3a7-959f8246edf5", 2}};

// A scratch directory removed when the test ends.
class scratch {
  std::filesystem::path _path;

public:
  scratch()
      : _path(std::filesystem::temp_directory_path() /
              std::format("impulsor-codex-{}", std::chrono::steady_clock::now().time_since_epoch().count())) {
    std::filesystem::create_directories(_path);
  }
  ~scratch() {
    auto ignored = std::error_code{};
    std::filesystem::remove_all(_path, ignored);
  }
  scratch(scratch const&)                    = delete;
  auto operator=(scratch const&) -> scratch& = delete;

  [[nodiscard]] auto path() const -> std::filesystem::path const& {
    return _path;
  }
};

auto index_all(std::filesystem::path const& root = sessions) -> codex::session_index {
  return codex::session_index(root, std::nullopt);
}

auto depths(std::span<codex::descendant const> found) -> std::map<std::string, std::size_t> {
  auto result = std::map<std::string, std::size_t>{};
  for (auto const& entry : found) {
    result.emplace(entry.thread_id_, entry.depth_);
  }
  return result;
}

auto read_text(std::filesystem::path const& path) -> std::string {
  auto file = std::ifstream(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

auto append(std::filesystem::path const& path, std::string_view text) -> void {
  auto file = std::ofstream(path, std::ios::binary | std::ios::app);
  file << text;
}

} // namespace

// ---- Descendants at any depth (findings 15, 16, 31; R2, R21) -----------------------------------------------------

TEST_CASE("run 1 chat B's whole tree is found, and every thread in it lists the installed plugin", "[codex][index]") {
  auto       index = index_all();
  auto const found = index.descendants(run1_b, markers);
  CHECK(depths(found) == run1_b_descendants);
  for (auto const& entry : found) {
    INFO(entry.thread_id_);
    REQUIRE(entry.opening_.has_value());
    CHECK(entry.opening_->ready_);
    CHECK(entry.opening_->lists(installed_root));
    CHECK(entry.running_ == false);
  }
}

TEST_CASE("rerun 3 chat B's whole tree is found, and none of it lists the plugin", "[codex][index]") {
  auto       index = index_all();
  auto const found = index.descendants(rerun3_b, markers);
  CHECK(depths(found) == rerun3_b_descendants);
  for (auto const& entry : found) {
    INFO(entry.thread_id_);
    REQUIRE(entry.opening_.has_value());
    CHECK(entry.opening_->ready_);
    CHECK_FALSE(entry.opening_->lists(installed_root));
  }
}

TEST_CASE("depth-2 descendants name their depth-1 parent", "[codex][index]") {
  auto       index  = index_all();
  auto const found  = index.descendants(rerun3_c);
  auto       first  = std::vector<codex::descendant>{};
  auto       second = std::vector<codex::descendant>{};
  for (auto const& entry : found) {
    (entry.depth_ == 1U ? first : second).push_back(entry);
  }
  REQUIRE(first.size() == 1U);
  CHECK(first.front().parent_ == rerun3_c);
  CHECK(second.size() == 2U);
  for (auto const& entry : second) {
    CHECK(entry.parent_ == first.front().thread_id_);
  }
}

TEST_CASE("a child the parent names but whose rollout is missing is listed as unknown", "[codex][index]") {
  auto const space = scratch{};
  auto const root  = space.path() / "sessions";
  std::filesystem::copy(sessions, root, std::filesystem::copy_options::recursive);
  for (auto const& entry : std::filesystem::recursive_directory_iterator(root)) {
    if (entry.path().filename().string().contains("01a22854-")) {
      std::filesystem::remove(entry.path());
      break;
    }
  }
  auto       index = index_all(root);
  auto const found = index.descendants(run1_b, markers);
  auto const gone  = std::ranges::find_if(found, [](auto const& entry) { return entry.thread_id_.starts_with("01a22854"); });
  REQUIRE(gone != found.end());
  CHECK_FALSE(gone->path_.has_value());
  CHECK_FALSE(gone->opening_.has_value());
  CHECK_FALSE(gone->running_.has_value());
}

// ---- The index reads line 1 only of new or changed files (R4) ----------------------------------------------------

TEST_CASE("a steady-state scan reads no file, and a new or grown file is read once", "[codex][index]") {
  auto const space = scratch{};
  auto const root  = space.path() / "sessions";
  std::filesystem::copy(sessions, root, std::filesystem::copy_options::recursive);
  auto index = index_all(root);
  CHECK(index.scan().size() == 23U);
  CHECK(index.first_lines_read() == 23U);
  CHECK(index.scan().size() == 23U);
  CHECK(index.first_lines_read() == 23U);

  auto const source = *index.find(run1_b);
  auto const copy   = source.parent_path() / "rollout-2026-11-29T12-19-45-01a2ffff-e500-7602-b6f6-6daf8829db47.jsonl";
  std::filesystem::copy_file(source, copy);
  index.scan();
  CHECK(index.first_lines_read() == 24U);

  append(copy, "{}\n");
  index.scan();
  CHECK(index.first_lines_read() == 25U);
}

TEST_CASE("a scan skips files older than its window", "[codex][index]") {
  auto index = codex::session_index(sessions, std::chrono::hours{48},
                                    [] { return std::chrono::system_clock::now() + std::chrono::days{3650}; });
  CHECK(index.scan().empty());
  CHECK(index.first_lines_read() == 0U);
}

TEST_CASE("find locates a rollout by its file name without a scan", "[codex][index]") {
  auto       index = index_all();
  auto const found = index.find(run1_b);
  REQUIRE(found.has_value());
  CHECK(found->filename().string().ends_with(std::format("-{}.jsonl", run1_b)));
  CHECK(index.first_lines_read() == 0U);
  CHECK_FALSE(index.find("00000000-0000-0000-0000-000000000000").has_value());
}

// ---- The tail reads only appended bytes (R4, R20) ----------------------------------------------------------------

TEST_CASE("a tail reads what was appended and waits for the rest of a half-written line", "[codex][tail]") {
  auto const space = scratch{};
  auto const path  = space.path() / "rollout.jsonl";
  auto const one   = std::string{R"({"type":"session_meta","payload":{"id":"t"}})"} + "\n";
  auto const two =
      std::string{
          R"({"timestamp":"2026-11-28T10:00:01.000Z","type":"event_msg","payload":{"type":"task_started","turn_id":"a"}})"} +
      "\n";
  append(path, one + two.substr(0, 20));

  auto tail  = codex::rollout_tail(path);
  auto first = tail.poll();
  CHECK(first.status_ == codex::poll_status::advanced);
  CHECK(first.added_ == 1U);
  CHECK(tail.partial_tail());
  CHECK(tail.offset() == one.size() + 20U);

  CHECK(tail.poll().status_ == codex::poll_status::unchanged);

  append(path, two.substr(20) + "not json\n");
  auto second = tail.poll();
  CHECK(second.added_ == 1U);
  CHECK_FALSE(tail.partial_tail());
  CHECK(tail.bad_lines() == 1U);
  REQUIRE(tail.records().size() == 2U);
  CHECK(tail.records()[1].line_ == 2U);
  CHECK(tail.records()[1].payload_type_ == "task_started");
  CHECK(tail.offset() == std::filesystem::file_size(path));
}

TEST_CASE("a tail keeps records in ordinal order across polls, since times tie (R6)", "[codex][tail][time]") {
  auto const space = scratch{};
  auto const path  = space.path() / "rollout.jsonl";
  append(
      path,
      std::string{R"({"timestamp":"2026-11-28T10:00:00.000Z","ordinal":0,"type":"session_meta","payload":{"id":"t"}})"} + "\n" +
          R"({"timestamp":"2026-11-28T10:00:01.000Z","ordinal":2,"type":"event_msg","payload":{"type":"task_complete","turn_id":"a"}})" +
          "\n");
  auto tail = codex::rollout_tail(path);
  REQUIRE(tail.poll().added_ == 2U);

  append(
      path,
      std::string{
          R"({"timestamp":"2026-11-28T10:00:01.000Z","ordinal":1,"type":"event_msg","payload":{"type":"task_started","turn_id":"a"}})"} +
          "\n");
  CHECK(tail.poll().added_ == 1U);
  REQUIRE(tail.records().size() == 3U);
  CHECK(tail.records()[1].payload_type_ == "task_started");
  CHECK(tail.records()[1].line_ == 3U);
  CHECK(tail.records()[2].payload_type_ == "task_complete");
  auto const turns = codex::read_turns(tail.records());
  REQUIRE(turns.size() == 1U);
  CHECK_FALSE(turns.front().running());
}

TEST_CASE("a tailed file that disappears is unknown, and one replaced by a shorter file is reported", "[codex][tail]") {
  auto const space = scratch{};
  auto const path  = space.path() / "rollout.jsonl";
  append(path, std::string{R"({"type":"session_meta","payload":{"id":"t"}})"} + "\n");
  auto tail = codex::rollout_tail(path);
  REQUIRE(tail.poll().added_ == 1U);

  std::filesystem::remove(path);
  CHECK(tail.poll().status_ == codex::poll_status::missing);
  CHECK(tail.records().size() == 1U);

  append(path, "{}\n");
  CHECK(tail.poll().status_ == codex::poll_status::truncated);
  CHECK(tail.poll().status_ == codex::poll_status::truncated);
  CHECK(tail.records().size() == 1U);
}

TEST_CASE("tailing a whole rollout gives the same records as parsing it", "[codex][tail]") {
  auto       index  = index_all();
  auto const path   = *index.find(run1_b);
  auto       tail   = codex::rollout_tail(path);
  auto const result = tail.poll();
  auto const parsed = codex::rollout::parse(read_text(path));
  CHECK(result.added_ == parsed.records_.size());
  REQUIRE(tail.records().size() == parsed.records_.size());
  for (auto index_in_file = std::size_t{}; index_in_file < parsed.records_.size(); ++index_in_file) {
    CHECK(tail.records()[index_in_file].line_ == parsed.records_[index_in_file].line_);
    CHECK(tail.records()[index_in_file].text_ == parsed.records_[index_in_file].text_);
  }
}
