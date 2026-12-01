// Compressed `.jsonl.zst` rollouts (R4, validation report §7.5). The fixture is the prototype's `.zst` copy of K7-2,
// byte for byte; it decompresses to the plain K7-2 fixture in testdata/sessions.
#include <catch2/catch_test_macros.hpp>

import impulsor.host.codex;
import std;

namespace {

namespace codex = impulsor::host::codex;

auto const testdata = std::filesystem::path{IMPULSOR_CODEX_TESTDATA};

constexpr auto k7_2 = std::string_view{"01a22937-aa12-7a00-97f7-20fdc1e60641"};

auto const compressed = testdata / "zst/2026/11/29/rollout-2026-11-29T16-30-43-01a22937-aa12-7a00-97f7-20fdc1e60641.jsonl.zst";
auto const plain      = testdata / "sessions/2026/11/29/rollout-2026-11-29T16-30-43-01a22937-aa12-7a00-97f7-20fdc1e60641.jsonl";

// A scratch directory removed when the test ends.
class scratch {
  std::filesystem::path _path;

public:
  scratch()
      : _path(std::filesystem::temp_directory_path() /
              std::format("impulsor-zstd-{}", std::chrono::steady_clock::now().time_since_epoch().count())) {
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

auto read_bytes(std::filesystem::path const& path) -> std::string {
  auto file = std::ifstream(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

auto write_bytes(std::filesystem::path const& path, std::string_view bytes) -> void {
  std::filesystem::create_directories(path.parent_path());
  auto file = std::ofstream(path, std::ios::binary);
  file << bytes;
}

auto same_records(std::span<codex::record const> left, std::span<codex::record const> right) -> void {
  REQUIRE(left.size() == right.size());
  for (auto at = std::size_t{}; at < left.size(); ++at) {
    CHECK(left[at].line_ == right[at].line_);
    CHECK(left[at].text_ == right[at].text_);
  }
}

} // namespace

TEST_CASE("a compressed rollout loads to the same records as its plain copy", "[codex][zstd]") {
  auto const zst = codex::load(compressed);
  auto const raw = codex::load(plain);
  REQUIRE(zst.has_value());
  REQUIRE(raw.has_value());
  CHECK(zst->bad_lines_ == 0U);
  same_records(zst->records_, raw->records_);
  auto const surface = codex::read_surface(zst->records_);
  REQUIRE(surface.has_value());
  CHECK(surface->thread_id_ == k7_2);
}

TEST_CASE("a compressed rollout that is cut short or isn't zstd is refused, not read as text", "[codex][zstd]") {
  auto const space = scratch{};
  auto const bytes = read_bytes(compressed);

  auto const cut = space.path() / "rollout-cut.jsonl.zst";
  write_bytes(cut, std::string_view(bytes).substr(0, bytes.size() / 2));
  auto const short_result = codex::load(cut);
  REQUIRE_FALSE(short_result.has_value());
  CHECK(short_result.error().contains("middle of a zstd frame"));

  auto const garbage = space.path() / "rollout-garbage.jsonl.zst";
  write_bytes(garbage, read_bytes(plain));
  auto const garbage_result = codex::load(garbage);
  REQUIRE_FALSE(garbage_result.has_value());
  CHECK(garbage_result.error().contains("cannot decompress"));

  CHECK_FALSE(codex::load(space.path() / "rollout-missing.jsonl.zst").has_value());
}

TEST_CASE("find falls back to a compressed rollout, and prefers the plain one when both exist", "[codex][zstd]") {
  auto only_compressed = codex::session_index(testdata / "zst", std::nullopt);
  CHECK(only_compressed.find(k7_2) == compressed);

  auto const space = scratch{};
  auto const root  = space.path() / "sessions";
  std::filesystem::copy(testdata / "zst", root, std::filesystem::copy_options::recursive);
  std::filesystem::copy(testdata / "sessions", root,
                        std::filesystem::copy_options::recursive | std::filesystem::copy_options::skip_existing);
  auto both  = codex::session_index(root, std::nullopt);
  auto found = both.find(k7_2);
  REQUIRE(found.has_value());
  CHECK(found->extension() == ".jsonl");
}

TEST_CASE("scans skip compressed rollouts unless asked, and read only their line 1 when asked", "[codex][zstd]") {
  auto skipping = codex::session_index(testdata / "zst", std::nullopt);
  CHECK(skipping.scan().empty());
  CHECK(skipping.first_lines_read() == 0U);

  auto including   = codex::session_index(testdata / "zst", std::nullopt, [] { return std::chrono::system_clock::now(); }, true);
  auto const found = including.scan();
  REQUIRE(found.size() == 1U);
  CHECK(found.front().thread_id_ == k7_2);
  CHECK(including.first_lines_read() == 1U);
  including.scan();
  CHECK(including.first_lines_read() == 1U);
}

TEST_CASE("a tail reads a compressed rollout whole on its first poll, and reports a replacement", "[codex][zstd]") {
  auto const space = scratch{};
  auto const path  = space.path() / compressed.filename();
  std::filesystem::copy_file(compressed, path);
  auto tail  = codex::rollout_tail(path);
  auto first = tail.poll();
  CHECK(first.status_ == codex::poll_status::advanced);
  same_records(tail.records(), codex::load(plain)->records_);
  CHECK_FALSE(tail.partial_tail());
  CHECK(tail.poll().status_ == codex::poll_status::unchanged);

  write_bytes(path, read_bytes(compressed) + read_bytes(compressed)); // two frames: a valid, longer file
  CHECK(tail.poll().status_ == codex::poll_status::truncated);
}

TEST_CASE("concatenated frames decompress as one rollout", "[codex][zstd]") {
  auto const space = scratch{};
  auto const path  = space.path() / "rollout-twice.jsonl.zst";
  write_bytes(path, read_bytes(compressed) + read_bytes(compressed));
  auto const loaded = codex::load(path);
  REQUIRE(loaded.has_value());
  CHECK(loaded->records_.size() == 2U * codex::load(plain)->records_.size());
}
