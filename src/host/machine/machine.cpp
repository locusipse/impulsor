/**
 * @file
 * @brief Implements the process table (sysctl on macOS, /proc on Linux), the agents' config edits and the fixture
 * snapshot operations.
 * @see impulsor.host.machine
 */
module;

#include <cerrno>
#include <glaze/json.hpp>
#include <signal.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <libproc.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#else
#include <sys/stat.h>
#endif

module impulsor.host.machine;

import centurion.engine.crypto;
import std;

/// @cond internal
namespace impulsor::host::machine {
namespace {

#if defined(__APPLE__)
// argv from KERN_PROCARGS2: argc, the executable path, padding, then argc NUL-terminated arguments.
auto arguments_of(pid_t pid) -> std::vector<std::string> {
  auto mib  = std::array<int, 3>{CTL_KERN, KERN_PROCARGS2, pid};
  auto size = std::size_t{};
  if (sysctl(mib.data(), 3, nullptr, &size, nullptr, 0) != 0 || size < sizeof(int)) {
    return {};
  }
  auto buffer = std::vector<char>(size);
  if (sysctl(mib.data(), 3, buffer.data(), &size, nullptr, 0) != 0 || size < sizeof(int)) {
    return {};
  }
  auto argc = 0;
  std::memcpy(&argc, buffer.data(), sizeof(int));
  auto at = sizeof(int);
  while (at < size && buffer[at] != '\0') { // the executable path
    ++at;
  }
  while (at < size && buffer[at] == '\0') { // its padding
    ++at;
  }
  auto result = std::vector<std::string>{};
  while (at < size && std::cmp_less(result.size(), argc)) {
    auto const start = at;
    while (at < size && buffer[at] != '\0') {
      ++at;
    }
    result.emplace_back(buffer.data() + start, at - start);
    ++at;
  }
  return result;
}
#endif

auto read_text(std::filesystem::path const& file) -> std::optional<std::string> {
  auto in = std::ifstream(file, std::ios::binary);
  if (!in) {
    return std::nullopt;
  }
  return std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

#if !defined(__APPLE__)
// argv from /proc/<pid>/cmdline: each argument ends in a NUL, so an empty one is two NULs in a row. Empty for a
// kernel thread or a zombie.
auto arguments_of(std::filesystem::path const& folder) -> std::vector<std::string> {
  auto const cmdline = read_text(folder / "cmdline");
  auto       result  = std::vector<std::string>{};
  if (!cmdline || cmdline->empty()) {
    return result;
  }
  auto const text = std::string_view(*cmdline);
  for (auto const part : std::views::split(text.ends_with('\0') ? text.substr(0, text.size() - 1) : text, '\0')) {
    result.emplace_back(part.begin(), part.end());
  }
  return result;
}

// /proc shows a removed working directory as "<path> (deleted)"; give the path it had, as macOS does. A folder that
// really has that name still exists, so it keeps it.
auto without_deleted(std::filesystem::path const& cwd) -> std::filesystem::path {
  constexpr auto marker = std::string_view{" (deleted)"};
  auto const&    text   = cwd.native();
  auto           error  = std::error_code{};
  if (!text.ends_with(marker) || std::filesystem::exists(cwd, error)) {
    return cwd;
  }
  return {text.substr(0, text.size() - marker.size())};
}
#endif

// One TOML table header line: `[name]` or `[a."b"]`, nothing else on the line but a comment.
auto header_name(std::string_view line) -> std::optional<std::string_view> {
  auto const start = line.find_first_not_of(" \t");
  if (start == std::string_view::npos || line[start] != '[') {
    return std::nullopt;
  }
  auto const end = line.find(']', start);
  if (end == std::string_view::npos) {
    return std::nullopt;
  }
  return line.substr(start + 1, end - start - 1);
}

auto quote_toml(std::string_view text) -> std::string {
  auto result = std::string{"\""};
  for (auto const c : text) {
    if (c == '"' || c == '\\') {
      result += '\\';
    }
    result += c;
  }
  return result + "\"";
}

auto lines_of(std::string_view text) -> std::vector<std::string_view> {
  auto result = std::vector<std::string_view>{};
  for (auto start = std::size_t{}; start < text.size();) {
    auto const end = text.find('\n', start);
    auto const cut = end == std::string_view::npos ? text.size() : end + 1;
    result.push_back(text.substr(start, cut - start));
    start = cut;
  }
  return result;
}

// The line range [first, last) of the table named @p name: its header and the lines up to the next header.
auto table_range(std::vector<std::string_view> const& lines, std::string_view name)
    -> std::optional<std::pair<std::size_t, std::size_t>> {
  for (auto index = std::size_t{}; index < lines.size(); ++index) {
    if (header_name(lines[index]) == name) {
      auto end = index + 1;
      while (end < lines.size() && !header_name(lines[end])) {
        ++end;
      }
      return std::pair{index, end};
    }
  }
  return std::nullopt;
}

auto sha256_file(std::filesystem::path const& file) -> std::optional<std::string> {
  auto const text = read_text(file);
  return text ? std::optional{centurion::engine::crypto::sha256_hex(*text)} : std::nullopt;
}

} // namespace

// ---- Processes -------------------------------------------------------------------------------------------------

auto list_processes() -> std::expected<std::vector<process>, std::string> {
  auto result = std::vector<process>{};
#if defined(__APPLE__)
  auto mib  = std::array<int, 4>{CTL_KERN, KERN_PROC, KERN_PROC_UID, static_cast<int>(getuid())};
  auto size = std::size_t{};
  if (sysctl(mib.data(), 4, nullptr, &size, nullptr, 0) != 0) {
    return std::unexpected(
        std::format("cannot read the process table: {}", std::strerror(errno))); // NOLINT(concurrency-mt-unsafe)
  }
  auto table = std::vector<kinfo_proc>(size / sizeof(kinfo_proc) + 16);
  size       = table.size() * sizeof(kinfo_proc);
  if (sysctl(mib.data(), 4, table.data(), &size, nullptr, 0) != 0) {
    return std::unexpected(
        std::format("cannot read the process table: {}", std::strerror(errno))); // NOLINT(concurrency-mt-unsafe)
  }
  table.resize(size / sizeof(kinfo_proc));
  for (auto const& entry : table) {
    auto const pid   = entry.kp_proc.p_pid;
    auto       found = process{.pid_ = pid, .ppid_ = entry.kp_eproc.e_ppid, .argv_ = arguments_of(pid)};
    auto       paths = proc_vnodepathinfo{};
    if (proc_pidinfo(pid, PROC_PIDVNODEPATHINFO, 0, &paths, sizeof(paths)) == static_cast<int>(sizeof(paths))) {
      found.cwd_ = std::filesystem::path(static_cast<char const*>(paths.pvi_cdir.vip_path));
    }
    result.push_back(std::move(found));
  }
#else
  auto error = std::error_code{};
  for (auto const& entry : std::filesystem::directory_iterator("/proc", error)) {
    auto const name = entry.path().filename().string();
    auto       pid  = std::int64_t{};
    if (std::from_chars(name.data(), name.data() + name.size(), pid).ec != std::errc{}) {
      continue;
    }
    // This user's, as KERN_PROC_UID gives on macOS; one that has ended since is skipped.
    struct stat owner{};
    if (::stat(entry.path().c_str(), &owner) != 0 || owner.st_uid != ::getuid()) {
      continue;
    }
    auto const fields_text = read_text(entry.path() / "stat");
    if (!fields_text) {
      continue;
    }
    auto found = process{};
    found.pid_ = pid;
    // pid (comm) state ppid ...: the command may hold spaces and parentheses, so read after the last ')'.
    if (auto const close = fields_text->rfind(')'); close != std::string::npos) {
      auto fields = std::istringstream(fields_text->substr(close + 1));
      auto state  = std::string{};
      fields >> state >> found.ppid_;
    }
    found.argv_ = arguments_of(entry.path());
    if (auto const cwd = std::filesystem::read_symlink(entry.path() / "cwd", error); !error) {
      found.cwd_ = without_deleted(cwd);
    }
    error.clear();
    result.push_back(std::move(found));
  }
#endif
  return result;
}

auto within(std::filesystem::path const& path, std::filesystem::path const& folder) -> bool {
  auto const inner = path.lexically_normal();
  auto const outer = folder.lexically_normal();
  auto       a     = inner.begin();
  for (auto b = outer.begin(); b != outer.end(); ++b) {
    if (b->empty() && std::next(b) == outer.end()) {
      break; // a trailing separator
    }
    if (a == inner.end() || *a != *b) {
      return false;
    }
    ++a;
  }
  return true;
}

auto alive(std::int64_t pid) -> bool {
  return pid > 0 && (::kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM);
}

auto is_agent(process const& entry) -> bool {
  if (entry.argv_.empty()) {
    return false;
  }
  auto const name = std::filesystem::path(entry.argv_.front()).filename();
  return name == "codex" || name == "claude";
}

auto occupants_of(std::span<process const> table, std::filesystem::path const& folder) -> occupants {
  auto by_pid = std::map<std::int64_t, process const*>{};
  for (auto const& entry : table) {
    by_pid.emplace(entry.pid_, &entry);
  }
  auto const in_folder = [&](process const& entry) { return entry.cwd_ && within(*entry.cwd_, folder); };
  auto       result    = occupants{};
  for (auto const& entry : table) {
    if (!in_folder(entry)) {
      continue;
    }
    auto agents_work = is_agent(entry);
    // An ancestor that is an agent working in the folder: its chat's own work.
    auto seen = std::set<std::int64_t>{entry.pid_};
    for (auto parent = by_pid.find(entry.ppid_); !agents_work && parent != by_pid.end() && seen.insert(parent->first).second;
         parent      = by_pid.find(parent->second->ppid_)) {
      agents_work = is_agent(*parent->second) && in_folder(*parent->second);
    }
    (agents_work ? result.agents_ : result.helpers_).push_back(entry);
  }
  return result;
}

// ---- Codex -----------------------------------------------------------------------------------------------------

auto codex_trusted(std::string_view config, std::string_view project) -> bool {
  auto const lines = lines_of(config);
  auto const range = table_range(lines, std::format("projects.{}", quote_toml(project)));
  if (!range) {
    return false;
  }
  for (auto index = range->first + 1; index < range->second; ++index) {
    auto const line = lines[index];
    if (line.contains("trust_level") && line.contains("\"trusted\"")) {
      return true;
    }
  }
  return false;
}

auto codex_set_trust(std::string_view config, std::string_view project, bool trusted) -> std::expected<std::string, std::string> {
  auto const lines = lines_of(config);
  auto const name  = std::format("projects.{}", quote_toml(project));
  auto const range = table_range(lines, name);
  auto       text  = std::string{};
  if (trusted) {
    if (codex_trusted(config, project)) {
      return std::string(config);
    }
    if (range) {
      return std::unexpected(std::format("[{}] exists without trust_level = \"trusted\"; not changing it", name));
    }
    // Before the first table that isn't a project's, as Codex itself writes them.
    auto inserted = false;
    for (auto const line : lines) {
      auto const header = header_name(line);
      if (!inserted && header && !header->starts_with("projects.")) {
        text += std::format("[{}]\ntrust_level = \"trusted\"\n\n", name);
        inserted = true;
      }
      text += line;
    }
    if (!inserted) {
      text += std::format("{}[{}]\ntrust_level = \"trusted\"\n", text.empty() || text.ends_with('\n') ? "" : "\n", name);
    }
    return text;
  }
  if (!range) {
    return std::string(config);
  }
  // The whole table, and the blank line after it.
  auto end = range->second;
  for (auto index = std::size_t{}; index < lines.size(); ++index) {
    if (index < range->first || index >= end) {
      text += lines[index];
    }
  }
  return text;
}

auto codex_plugin_enabled(std::string_view config, std::string_view plugin) -> std::optional<bool> {
  auto const lines = lines_of(config);
  auto const range = table_range(lines, std::format("plugins.{}", quote_toml(plugin)));
  if (!range) {
    return std::nullopt;
  }
  for (auto index = range->first + 1; index < range->second; ++index) {
    auto const line = lines[index];
    if (line.find_first_not_of(" \t") != std::string_view::npos &&
        line.substr(line.find_first_not_of(" \t")).starts_with("enabled")) {
      return line.contains("true");
    }
  }
  return std::nullopt;
}

auto codex_plugins(std::string_view config) -> std::vector<std::pair<std::string, bool>> {
  auto result = std::vector<std::pair<std::string, bool>>{};
  for (auto const line : lines_of(config)) {
    auto const header = header_name(line);
    // `plugins."<name>"`, with no escapes inside the name
    if (!header || !header->starts_with("plugins.\"") || !header->ends_with('"') || header->size() < 11U) {
      continue;
    }
    auto const name = header->substr(9, header->size() - 10);
    if (auto const enabled = codex_plugin_enabled(config, name)) {
      result.emplace_back(std::string(name), *enabled);
    }
  }
  return result;
}

auto codex_set_plugin(std::string_view config, std::string_view plugin, bool enabled) -> std::expected<std::string, std::string> {
  auto const lines = lines_of(config);
  auto const range = table_range(lines, std::format("plugins.{}", quote_toml(plugin)));
  if (!range) {
    return std::unexpected(std::format("the config has no [plugins.{}] table", quote_toml(plugin)));
  }
  auto text  = std::string{};
  auto found = false;
  for (auto index = std::size_t{}; index < lines.size(); ++index) {
    auto const line  = lines[index];
    auto const first = line.find_first_not_of(" \t");
    if (index > range->first && index < range->second && first != std::string_view::npos &&
        line.substr(first).starts_with("enabled")) {
      text += std::format("{}enabled = {}\n", line.substr(0, first), enabled ? "true" : "false");
      found = true;
    } else {
      text += line;
    }
  }
  if (!found) {
    return std::unexpected(std::format("[plugins.{}] has no enabled line", quote_toml(plugin)));
  }
  return text;
}

// ---- Claude Code -----------------------------------------------------------------------------------------------

auto claude_trusted(std::string_view config, std::string_view project) -> bool {
  auto root = glz::generic{};
  if (glz::read_json(root, config) || !root.is_object()) {
    return false;
  }
  auto const& top      = root.get_object();
  auto const  projects = top.find("projects");
  if (projects == top.end() || !projects->second.is_object()) {
    return false;
  }
  auto const entry = projects->second.get_object().find(project);
  if (entry == projects->second.get_object().end() || !entry->second.is_object()) {
    return false;
  }
  auto const flag = entry->second.get_object().find("hasTrustDialogAccepted");
  return flag != entry->second.get_object().end() && flag->second.is_boolean() && flag->second.get_boolean();
}

auto claude_set_trust(std::string_view config, std::string_view project, bool trusted)
    -> std::expected<std::string, std::string> {
  auto root = glz::generic{};
  if (glz::read_json(root, config) || !root.is_object()) {
    return std::unexpected(std::string{"the Claude config isn't a JSON object"});
  }
  auto& top      = root.get_object();
  auto& projects = top["projects"];
  if (!projects.is_object()) {
    projects = glz::generic::object_t{};
  }
  auto& entries = projects.get_object();
  if (trusted ? claude_trusted(config, project) : !entries.contains(project)) {
    return std::string(config); // already so: the file is left byte for byte
  }
  if (trusted) {
    auto& entry = entries[std::string(project)];
    if (!entry.is_object()) {
      entry = glz::generic::object_t{};
    }
    entry.get_object()["hasTrustDialogAccepted"] = true;
    if (!entry.get_object().contains("allowedTools")) {
      entry.get_object()["allowedTools"] = glz::generic::array_t{};
    }
  } else {
    entries.erase(std::string(project));
  }
  auto text = glz::write<glz::opts{.prettify = true}>(root);
  if (!text) {
    return std::unexpected(std::string{"the Claude config can't be written back"});
  }
  return *text + "\n";
}

auto edit_file(std::filesystem::path const& file, std::filesystem::path const& backup,
               std::function<std::expected<std::string, std::string>(std::string_view)> const& edit)
    -> std::expected<bool, std::string> {
  auto const before = read_text(file);
  if (!before) {
    return std::unexpected(std::format("cannot read {}", file.string()));
  }
  auto after = edit(*before);
  if (!after) {
    return std::unexpected(after.error());
  }
  if (*after == *before) {
    return false;
  }
  auto error = std::error_code{};
  std::filesystem::create_directories(backup.parent_path(), error);
  if (!std::filesystem::exists(backup)) {
    std::filesystem::copy_file(file, backup, error);
    if (error) {
      return std::unexpected(std::format("cannot back up {} to {}: {}", file.string(), backup.string(), error.message()));
    }
  }
  auto const temporary = std::filesystem::path(file.string() + ".impulsor-tmp");
  {
    auto out = std::ofstream(temporary, std::ios::binary | std::ios::trunc);
    out << *after;
    if (!out) {
      return std::unexpected(std::format("cannot write {}", temporary.string()));
    }
  }
  std::filesystem::permissions(temporary, std::filesystem::status(file).permissions(), error);
  std::filesystem::rename(temporary, file, error);
  if (error) {
    return std::unexpected(std::format("cannot replace {}: {}", file.string(), error.message()));
  }
  return true;
}

// ---- Fixtures --------------------------------------------------------------------------------------------------

auto copy_tree(std::filesystem::path const& snapshot, std::filesystem::path const& fixture) -> std::expected<void, std::string> {
  auto error = std::error_code{};
  if (!std::filesystem::is_directory(snapshot, error)) {
    return std::unexpected(std::format("no snapshot at {}", snapshot.string()));
  }
  if (std::filesystem::exists(fixture, error)) {
    return std::unexpected(std::format("{} already exists; it is never overwritten", fixture.string()));
  }
  std::filesystem::copy(snapshot, fixture,
                        std::filesystem::copy_options::recursive | std::filesystem::copy_options::copy_symlinks, error);
  if (error) {
    return std::unexpected(std::format("cannot copy {} to {}: {}", snapshot.string(), fixture.string(), error.message()));
  }
  return {};
}

auto compare_trees(std::filesystem::path const& left, std::filesystem::path const& right) -> fixture_check {
  auto result  = fixture_check{};
  auto collect = [](std::filesystem::path const& root) {
    auto entries = std::map<std::string, std::filesystem::path>{};
    auto error   = std::error_code{};
    for (auto it = std::filesystem::recursive_directory_iterator(root, error);
         !error && it != std::filesystem::recursive_directory_iterator{}; it.increment(error)) {
      if (it->is_symlink(error) || it->is_regular_file(error)) {
        // lexically: relative() resolves links, which would key a link as its target
        entries.emplace(it->path().lexically_relative(root).generic_string(), it->path());
      }
    }
    return entries;
  };
  auto const a = collect(left);
  auto const b = collect(right);
  for (auto const& [relative, path] : a) {
    auto const other = b.find(relative);
    if (other == b.end()) {
      result.problems_.push_back(std::format("only in {}: {}", left.string(), relative));
      continue;
    }
    ++result.checked_;
    auto error = std::error_code{};
    if (std::filesystem::is_symlink(path, error) || std::filesystem::is_symlink(other->second, error)) {
      if (std::filesystem::read_symlink(path, error) != std::filesystem::read_symlink(other->second, error)) {
        result.problems_.push_back(std::format("link differs: {}", relative));
      }
    } else if (read_text(path) != read_text(other->second)) {
      result.problems_.push_back(std::format("content differs: {}", relative));
    }
  }
  for (auto const& [relative, path] : b) {
    if (!a.contains(relative)) {
      result.problems_.push_back(std::format("only in {}: {}", right.string(), relative));
    }
  }
  return result;
}

auto verify_listing(std::filesystem::path const& fixture, std::string_view listing) -> fixture_check {
  auto result = fixture_check{};
  for (auto const piece : std::views::split(listing, '\n')) {
    auto const line = std::string_view(piece.begin(), piece.end());
    // `<64 hex digits>  <path>`
    if (line.size() < 67U || line.substr(64, 2) != "  " ||
        !std::ranges::all_of(line.substr(0, 64), [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; })) {
      continue;
    }
    auto const relative = line.substr(66);
    ++result.checked_;
    auto const digest = sha256_file(fixture / relative);
    if (!digest) {
      result.problems_.push_back(std::format("missing: {}", relative));
    } else if (*digest != line.substr(0, 64)) {
      result.problems_.push_back(std::format("digest differs: {}", relative));
    }
  }
  return result;
}

} // namespace impulsor::host::machine
/// @endcond
