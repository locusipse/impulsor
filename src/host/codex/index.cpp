/**
 * @file
 * @brief Implements incremental reading of Codex rollouts: the offset-based tail and the sessions index (R4).
 * @see impulsor.host.codex
 */
module impulsor.host.codex;

import :zstd;
import std;

/// @cond internal
namespace impulsor::host::codex {

struct session_index::cached {
  std::filesystem::file_time_type modified_;
  std::uintmax_t                  size_{};
  std::optional<surface>          surface_;
};

namespace {

constexpr auto rollout_prefix    = std::string_view{"rollout-"};
constexpr auto plain_suffix      = std::string_view{".jsonl"};
constexpr auto compressed_suffix = std::string_view{".jsonl.zst"};

// The thread ID a rollout's file name ends with: `rollout-<local time>-<thread id>.jsonl`, or `.jsonl.zst` once
// Codex has compressed it. Thread IDs are UUIDs, 36 characters.
auto thread_of_name(std::string_view name) -> std::optional<std::string_view> {
  if (!name.starts_with(rollout_prefix)) {
    return std::nullopt;
  }
  auto const suffix = name.ends_with(plain_suffix)        ? plain_suffix.size()
                      : name.ends_with(compressed_suffix) ? compressed_suffix.size()
                                                          : std::size_t{};
  if (suffix == 0U) {
    return std::nullopt;
  }
  auto const stem = name.substr(0, name.size() - suffix);
  if (stem.size() < rollout_prefix.size() + 37U) {
    return std::nullopt;
  }
  return stem.substr(stem.size() - 36U);
}

auto first_line(std::filesystem::path const& path) -> std::optional<std::string> {
  if (zstd::is_compressed(path)) {
    return zstd::first_line(path);
  }
  auto file = std::ifstream(path, std::ios::binary);
  if (!file) {
    return std::nullopt;
  }
  auto line = std::string{};
  if (!std::getline(file, line) || file.eof()) {
    return std::nullopt; // no newline yet: line 1 is still being written
  }
  return line;
}

auto parse_number(std::string_view text) -> std::optional<int> {
  auto        value  = 0;
  auto const* begin  = text.data();
  auto const  result = std::from_chars(begin, begin + text.size(), value);
  if (result.ec != std::errc{} || result.ptr != begin + text.size()) {
    return std::nullopt;
  }
  return value;
}

} // namespace

// ---- rollout_tail ------------------------------------------------------------------------------------------------

rollout_tail::rollout_tail(std::filesystem::path path) : _path(std::move(path)) {
}

auto rollout_tail::poll() -> poll_result {
  if (_truncated) {
    return {.status_ = poll_status::truncated, .added_ = 0};
  }
  auto error = std::error_code{};
  auto size  = std::filesystem::file_size(_path, error);
  if (error) {
    return {.status_ = poll_status::missing, .added_ = 0};
  }
  if (size < _offset) {
    _truncated = true;
    return {.status_ = poll_status::truncated, .added_ = 0};
  }
  if (size == _offset) {
    return {.status_ = poll_status::unchanged, .added_ = 0};
  }
  if (zstd::is_compressed(_path)) {
    // A compressed rollout is complete and never appended to: it is read whole, once. A later change in size means
    // it was replaced.
    if (_offset != 0U) {
      _truncated = true;
      return {.status_ = poll_status::truncated, .added_ = 0};
    }
    auto text = zstd::decompress(_path);
    if (!text) {
      return {.status_ = poll_status::missing, .added_ = 0};
    }
    _offset = size;
    _pending += *text;
  } else {
    auto file = std::ifstream(_path, std::ios::binary);
    if (!file) {
      return {.status_ = poll_status::missing, .added_ = 0};
    }
    file.seekg(static_cast<std::streamoff>(_offset));
    auto chunk = std::string(static_cast<std::size_t>(size - _offset), '\0');
    file.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
    chunk.resize(static_cast<std::size_t>(file.gcount()));
    _offset += chunk.size();
    _pending += chunk;
  }

  auto const before = _records.size();
  auto       start  = std::size_t{};
  for (auto end = _pending.find('\n'); end != std::string::npos; end = _pending.find('\n', start)) {
    // Each complete line parses on its own; an unparsable one is counted, not kept.
    auto const parsed = rollout::parse(std::string_view(_pending).substr(start, end - start + 1));
    for (auto entry : parsed.records_) {
      entry.line_ = _next_line;
      _records.push_back(std::move(entry));
    }
    _bad_lines += parsed.bad_lines_;
    ++_next_line;
    start = end + 1;
  }
  _pending.erase(0, start);
  // Each line was parsed alone, so the poll's records are put in ordinal order here, after those read before.
  order_records(_records, before);
  return {.status_ = poll_status::advanced, .added_ = _records.size() - before};
}

// ---- session_index -----------------------------------------------------------------------------------------------

session_index::session_index(std::filesystem::path root, std::optional<std::chrono::seconds> max_age,
                             std::function<std::chrono::system_clock::time_point()> clock, bool include_compressed)
    : _root(std::move(root)), _max_age(max_age), _clock(std::move(clock)), _include_compressed(include_compressed) {
}

// The `YYYY/MM/DD` folders that can hold a file modified within `max_age`. Day folders are named in local time, so
// a day either side is kept.
auto session_index::day_folders() const -> std::vector<std::filesystem::path> {
  auto       result = std::vector<std::filesystem::path>{};
  auto const earliest =
      _max_age ? std::optional{std::chrono::floor<std::chrono::days>(_clock() - *_max_age) - std::chrono::days{1}} : std::nullopt;
  auto error = std::error_code{};
  for (auto const& year : std::filesystem::directory_iterator(_root, error)) {
    for (auto const& month : std::filesystem::directory_iterator(year.path(), error)) {
      for (auto const& day : std::filesystem::directory_iterator(month.path(), error)) {
        if (!day.is_directory(error)) {
          continue;
        }
        if (earliest) {
          auto const y = parse_number(year.path().filename().string());
          auto const m = parse_number(month.path().filename().string());
          auto const d = parse_number(day.path().filename().string());
          if (y && m && d) {
            auto const date = std::chrono::year{*y} / std::chrono::month{static_cast<unsigned>(*m)} /
                              std::chrono::day{static_cast<unsigned>(*d)};
            if (date.ok() && std::chrono::sys_days{date} < *earliest) {
              continue;
            }
          }
        }
        result.push_back(day.path());
      }
    }
  }
  std::ranges::sort(result);
  return result;
}

auto session_index::scan() -> std::vector<thread_file> {
  auto       result = std::vector<thread_file>{};
  auto const now    = _clock();
  auto       error  = std::error_code{};
  for (auto const& folder : day_folders()) {
    for (auto const& entry : std::filesystem::directory_iterator(folder, error)) {
      auto const name   = entry.path().filename().string();
      auto const thread = thread_of_name(name);
      if (!thread || (!_include_compressed && zstd::is_compressed(entry.path()))) {
        continue;
      }
      // A file that vanishes between listing and reading is unknown, not a crash (gate 14 F3).
      auto const modified = entry.last_write_time(error);
      if (error) {
        continue;
      }
      auto const size = entry.file_size(error);
      if (error) {
        continue;
      }
      // libc++ has no clock_cast; the file clock's age, measured against its own now, is what the window needs.
      if (_max_age &&
          std::filesystem::file_time_type::clock::now() - modified > *_max_age + (std::chrono::system_clock::now() - now)) {
        continue;
      }
      auto& slot = _cache[entry.path()];
      if (!slot || slot->modified_ != modified || slot->size_ != size || !slot->surface_) {
        auto fresh = std::make_shared<cached>(cached{.modified_ = modified, .size_ = size, .surface_ = std::nullopt});
        if (auto const line = first_line(entry.path())) {
          ++_first_lines_read;
          fresh->surface_ = read_surface(rollout::parse(*line + "\n").records_);
        }
        slot = std::move(fresh);
      }
      _paths.insert_or_assign(std::string(*thread), entry.path());
      if (slot->surface_ && slot->surface_->thread_id_) {
        result.push_back(
            thread_file{.thread_id_ = *slot->surface_->thread_id_, .path_ = entry.path(), .surface_ = slot->surface_});
      }
    }
  }
  std::ranges::sort(result, {}, &thread_file::thread_id_);
  return result;
}

auto session_index::find(std::string_view thread_id) -> std::optional<std::filesystem::path> {
  if (auto const known = _paths.find(thread_id); known != _paths.end()) {
    auto error = std::error_code{};
    if (std::filesystem::exists(known->second, error)) {
      return known->second;
    }
    _paths.erase(known);
  }
  // By name, newest day folder first: a thread's file is in the folder of the day it started. The plain file wins
  // over a compressed one anywhere.
  auto error   = std::error_code{};
  auto folders = std::vector<std::filesystem::path>{};
  for (auto const& year : std::filesystem::directory_iterator(_root, error)) {
    for (auto const& month : std::filesystem::directory_iterator(year.path(), error)) {
      for (auto const& day : std::filesystem::directory_iterator(month.path(), error)) {
        folders.push_back(day.path());
      }
    }
  }
  std::ranges::sort(folders, std::greater{});
  for (auto const extension : {plain_suffix, compressed_suffix}) {
    auto const suffix = std::format("-{}{}", thread_id, extension);
    for (auto const& folder : folders) {
      for (auto const& entry : std::filesystem::directory_iterator(folder, error)) {
        auto const name = entry.path().filename().string();
        if (name.starts_with(rollout_prefix) && name.ends_with(suffix)) {
          _paths.insert_or_assign(std::string(thread_id), entry.path());
          return entry.path();
        }
      }
    }
  }
  return std::nullopt;
}

auto session_index::children(std::string_view thread_id, std::span<record const> parent_records) -> std::vector<thread_file> {
  auto found = std::map<std::string, thread_file, std::less<>>{};
  // The parent's own SubAgentActivity items first (R4): they name children whose rollouts may not exist yet.
  for (auto const& event : read_subagent_activity(parent_records)) {
    if (!event.agent_thread_id_.empty() && !found.contains(event.agent_thread_id_)) {
      found.emplace(
          event.agent_thread_id_,
          thread_file{.thread_id_ = event.agent_thread_id_, .path_ = find(event.agent_thread_id_), .surface_ = std::nullopt});
    }
  }
  for (auto& file : scan()) {
    if (file.surface_ && file.surface_->parent_thread_id_ == thread_id) {
      found.insert_or_assign(file.thread_id_, std::move(file));
    }
  }
  auto result = std::vector<thread_file>{};
  for (auto& [id, file] : found) {
    result.push_back(std::move(file));
  }
  return result;
}

auto session_index::descendants(std::string_view thread_id, std::span<std::string const> markers, std::optional<timestamp> until)
    -> std::vector<descendant> {
  auto result = std::vector<descendant>{};
  auto seen   = std::set<std::string, std::less<>>{std::string(thread_id)};
  // Depth first, as the prototype walked the tree.
  auto walk = [&](auto& self, std::string const& parent, std::size_t depth) -> void {
    auto parent_records = std::vector<record>{};
    if (auto const path = find(parent)) {
      if (auto loaded = load(*path)) {
        parent_records = std::move(loaded->records_);
      }
    }
    for (auto const& child : children(parent, parent_records)) {
      if (!seen.insert(child.thread_id_).second) {
        continue;
      }
      auto entry       = descendant{};
      entry.thread_id_ = child.thread_id_;
      entry.depth_     = depth;
      entry.parent_    = parent;
      entry.path_      = child.path_;
      if (child.path_) {
        if (auto loaded = load(*child.path_)) {
          auto const turns = read_turns(loaded->records_, until);
          if (auto const surface = read_surface(loaded->records_)) {
            entry.agent_path_ = surface->agent_path_;
          }
          entry.running_ = !turns.empty() && turns.back().running();
          if (!turns.empty()) {
            entry.last_started_ = turns.back().started_;
          }
          entry.opening_ = read_opening_context(loaded->records_, markers);
        }
      }
      result.push_back(std::move(entry));
      self(self, child.thread_id_, depth + 1U);
    }
  };
  walk(walk, std::string(thread_id), 1U);
  return result;
}

} // namespace impulsor::host::codex
/// @endcond
