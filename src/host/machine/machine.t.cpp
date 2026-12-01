// The machine around the chats: the process table, the narrow config edits (each one reversible by its opposite),
// and fixture snapshots.
#include <catch2/catch_test_macros.hpp>
#include <unistd.h>

import impulsor.host.machine;
import std;

namespace {

namespace machine = impulsor::host::machine;

class temp_dir {
  std::filesystem::path _path;

public:
  temp_dir()
      : _path(std::filesystem::temp_directory_path() /
              std::format("impulsor-machine-{}", std::chrono::steady_clock::now().time_since_epoch().count())) {
    std::filesystem::create_directories(_path);
  }
  ~temp_dir() {
    auto error = std::error_code{};
    std::filesystem::remove_all(_path, error);
  }
  temp_dir(temp_dir const&)                             = delete;
  auto operator=(temp_dir const&) -> temp_dir&          = delete;
  temp_dir(temp_dir&&)                                  = delete;
  auto               operator=(temp_dir&&) -> temp_dir& = delete;
  [[nodiscard]] auto path() const -> std::filesystem::path const& {
    return _path;
  }
  auto write(std::string_view relative, std::string_view text) const -> void {
    std::filesystem::create_directories((_path / relative).parent_path());
    std::ofstream(_path / relative, std::ios::binary) << text;
  }
  [[nodiscard]] auto read(std::string_view relative) const -> std::string {
    auto in = std::ifstream(_path / relative, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  }
};

constexpr auto codex_config = R"(model = "gpt-6"

[projects."/Users/someone"]
trust_level = "trusted"

[tui]
theme = "dark"

[plugins."planar@planar"]
enabled = true

[features]
x = 1
)";

} // namespace

TEST_CASE("the process table lists this process with its parent and arguments", "[machine][processes]") {
  auto const table = machine::list_processes();
  REQUIRE(table.has_value());
  auto const self =
      std::ranges::find_if(*table, [](auto const& entry) { return entry.pid_ == static_cast<std::int64_t>(::getpid()); });
  REQUIRE(self != table->end());
  REQUIRE_FALSE(self->argv_.empty());
  CHECK(self->argv_.front().contains("host_machine_tests"));
  CHECK(self->ppid_ > 0);
  REQUIRE(self->cwd_.has_value());
  CHECK(std::filesystem::equivalent(*self->cwd_, std::filesystem::current_path()));
  CHECK(machine::alive(self->pid_));
  CHECK_FALSE(machine::alive(0));
}

TEST_CASE("a path is within a folder only on whole components", "[machine]") {
  CHECK(machine::within("/tmp/fixture", "/tmp/fixture"));
  CHECK(machine::within("/tmp/fixture/home/x", "/tmp/fixture/"));
  CHECK(machine::within("/tmp/fixture/a/../b", "/tmp/fixture"));
  CHECK_FALSE(machine::within("/tmp/fixture2", "/tmp/fixture"));
  CHECK_FALSE(machine::within("/tmp", "/tmp/fixture"));
}

TEST_CASE("a Codex trust entry is added before the first other table, and removed whole", "[machine][codex]") {
  auto const project = std::string_view{"/private/tmp/fixture"};
  CHECK_FALSE(machine::codex_trusted(codex_config, project));
  auto const trusted = machine::codex_set_trust(codex_config, project, true);
  REQUIRE(trusted.has_value());
  CHECK(machine::codex_trusted(*trusted, project));
  CHECK(trusted->find(R"([projects."/private/tmp/fixture"])") < trusted->find("[tui]"));
  CHECK(machine::codex_set_trust(*trusted, project, true) == trusted); // already so
  auto const removed = machine::codex_set_trust(*trusted, project, false);
  REQUIRE(removed.has_value());
  CHECK(*removed == codex_config); // byte for byte
  CHECK(machine::codex_set_trust(codex_config, project, false) == std::string(codex_config));
}

TEST_CASE("a Codex plugin is switched off and back on in place", "[machine][codex]") {
  CHECK(machine::codex_plugin_enabled(codex_config, "planar@planar") == true);
  CHECK_FALSE(machine::codex_plugin_enabled(codex_config, "other@x").has_value());
  auto const off = machine::codex_set_plugin(codex_config, "planar@planar", false);
  REQUIRE(off.has_value());
  CHECK(machine::codex_plugin_enabled(*off, "planar@planar") == false);
  CHECK(machine::codex_set_plugin(*off, "planar@planar", true) == std::string(codex_config));
  CHECK_FALSE(machine::codex_set_plugin(codex_config, "other@x", false).has_value());
  CHECK(machine::codex_plugins(codex_config) == std::vector<std::pair<std::string, bool>>{{"planar@planar", true}});
  CHECK(machine::codex_plugins("[tui]\nx = 1\n").empty());
}

TEST_CASE("a Claude trust entry is added and removed, and nothing changes when it is already so", "[machine][claude]") {
  auto const config  = std::string{R"({"numStartups": 3, "projects": {"/Users/someone": {"hasTrustDialogAccepted": true}}})"};
  auto const project = std::string_view{"/private/tmp/fixture"};
  CHECK_FALSE(machine::claude_trusted(config, project));
  CHECK(machine::claude_trusted(config, "/Users/someone"));
  auto const trusted = machine::claude_set_trust(config, project, true);
  REQUIRE(trusted.has_value());
  CHECK(machine::claude_trusted(*trusted, project));
  CHECK(machine::claude_trusted(*trusted, "/Users/someone"));
  CHECK(trusted->contains("numStartups"));
  CHECK(machine::claude_set_trust(*trusted, project, true) == trusted);
  auto const removed = machine::claude_set_trust(*trusted, project, false);
  REQUIRE(removed.has_value());
  CHECK_FALSE(removed->contains(project));
  CHECK(machine::claude_set_trust(config, project, false) == config);
}

TEST_CASE("a file is edited with a backup of the original, and only when it changes", "[machine][edit]") {
  auto const dir = temp_dir{};
  dir.write("config.toml", codex_config);
  auto const file   = dir.path() / "config.toml";
  auto const backup = dir.path() / "backups" / "config.toml";
  auto const edited = machine::edit_file(
      file, backup, [](std::string_view text) { return machine::codex_set_plugin(text, "planar@planar", false); });
  REQUIRE(edited.has_value());
  CHECK(*edited);
  CHECK(dir.read("backups/config.toml") == codex_config);
  CHECK(machine::codex_plugin_enabled(dir.read("config.toml"), "planar@planar") == false);
  auto const again = machine::edit_file(
      file, backup, [](std::string_view text) { return machine::codex_set_plugin(text, "planar@planar", false); });
  CHECK(again == false);
  auto const refused =
      machine::edit_file(file, backup, [](std::string_view text) { return machine::codex_set_plugin(text, "none@x", false); });
  CHECK_FALSE(refused.has_value());
}

TEST_CASE("a fixture is copied from its snapshot, compared, and checked against its listing", "[machine][fixture]") {
  auto const dir = temp_dir{};
  dir.write("snapshot/home/a.md", "alpha\n");
  dir.write("snapshot/repos/w/.git/HEAD", "ref: refs/heads/main\n");
  std::filesystem::create_symlink("a.md", dir.path() / "snapshot/home/link.md");
  auto const fixture = dir.path() / "fixture";
  REQUIRE(machine::copy_tree(dir.path() / "snapshot", fixture).has_value());
  CHECK_FALSE(machine::copy_tree(dir.path() / "snapshot", fixture).has_value()); // never overwritten
  auto const same = machine::compare_trees(dir.path() / "snapshot", fixture);
  CHECK(same.matches());
  CHECK(same.checked_ == 3U);
  CHECK(std::filesystem::is_symlink(fixture / "home/link.md"));

  auto const listing = std::string{"# listing\n\n"
                                   "6f6a3d4f0cd3d6a0a6c7e5f4b3b2a1908f7e6d5c4b3a29180706050403020100  home/a.md\n"};
  auto const wrong   = machine::verify_listing(fixture, listing);
  CHECK(wrong.checked_ == 1U);
  CHECK(wrong.problems_ == std::vector<std::string>{"digest differs: home/a.md"});
  dir.write("fixture/home/extra.md", "x");
  auto const differs = machine::compare_trees(dir.path() / "snapshot", fixture);
  CHECK(differs.problems_.size() == 1U);
  CHECK(differs.problems_.front().contains("home/extra.md"));
}

TEST_CASE("occupants of a folder: agents and their descendants apart from helpers", "[machine]") {
  using machine::process;
  auto const table = std::vector<process>{
      {.pid_ = 10, .ppid_ = 1, .argv_ = {"/usr/bin/codex", "app-server"}, .cwd_ = std::filesystem::path("/")},
      {.pid_ = 11, .ppid_ = 10, .argv_ = {"node_repl"}, .cwd_ = std::filesystem::path("/fx/repos")},
      {.pid_ = 20, .ppid_ = 1, .argv_ = {"claude"}, .cwd_ = std::filesystem::path("/fx")},
      {.pid_ = 21, .ppid_ = 20, .argv_ = {"zsh"}, .cwd_ = std::filesystem::path("/fx/home")},
      {.pid_ = 22, .ppid_ = 21, .argv_ = {"git"}, .cwd_ = std::filesystem::path("/fx/home")},
      {.pid_ = 30, .ppid_ = 1, .argv_ = {"vim"}, .cwd_ = std::filesystem::path("/fx2")},
      {.pid_ = 31, .ppid_ = 1, .argv_ = {}, .cwd_ = std::nullopt}};
  auto const found = machine::occupants_of(table, "/fx");
  auto const pids  = [](std::vector<process> const& list) {
    return list | std::views::transform(&process::pid_) | std::ranges::to<std::vector>();
  };
  CHECK(pids(found.agents_) == std::vector<std::int64_t>{20, 21, 22});
  CHECK(pids(found.helpers_) == std::vector<std::int64_t>{11});
  CHECK(machine::is_agent(table[0]));
  CHECK_FALSE(machine::is_agent(table[1]));
  CHECK_FALSE(machine::is_agent(table[6]));
}
