/// @file
/// @brief The machine around the chats (architecture 3.13, R13, R21): the process table, the agents' trust and plugin
/// settings, and fixture snapshots.
///
/// Every change here is narrow and reversible by the matching call: one trust entry, one plugin switch, one fixture.
/// The config edits keep the rest of each file as it was, except that `~/.claude.json` is written back whole, since
/// Claude Code itself rewrites it; a backup is taken first.
export module impulsor.host.machine;

import std;

namespace impulsor::host::machine {

// ---- Processes -------------------------------------------------------------------------------------------------

/// One process in the table.
export struct process {
  std::int64_t             pid_{};  ///< Its ID.
  std::int64_t             ppid_{}; ///< Its parent's.
  std::vector<std::string> argv_;   ///< Its arguments, empty ones included; none when the table doesn't show them (a zombie).
  /// Its working directory, when the table shows it. After a rename it is the new path; after the folder is removed,
  /// the path it had (Linux's " (deleted)" marker is dropped), so a process left in a removed fixture is still within it.
  std::optional<std::filesystem::path> cwd_{};
};

/// Whether @p path is @p folder or inside it, compared lexically after normalizing both.
/// @param path A path.
/// @param folder A folder.
/// @return Whether it is within.
export auto within(std::filesystem::path const& path, std::filesystem::path const& folder) -> bool;

/// Reads the process table: this user's processes, with their arguments, from sysctl and libproc on macOS and
/// /proc on Linux. A process that ends while the table is read may be left out.
/// @return The processes, or why the table can't be read.
export auto list_processes() -> std::expected<std::vector<process>, std::string>;

/// Whether a process is still running.
/// @param pid The process.
/// @return Whether it exists.
export auto alive(std::int64_t pid) -> bool;

/// Whether a process is an agent: `codex` or `claude` by the file name of its argv[0].
/// @param entry The process.
/// @return Whether it is one.
export auto is_agent(process const& entry) -> bool;

/// The processes working inside a folder, split in two.
export struct occupants {
  /// Agents working there, and processes descended from such an agent: a chat's own work.
  std::vector<process> agents_{};
  /// Everything else working there, such as the tool helpers the shared Codex app-server starts in a chat's folder,
  /// which outlive the chat.
  std::vector<process> helpers_{};
};

/// Finds the processes whose working directory is inside @p folder (architecture 3.13).
/// @param table The process table.
/// @param folder The folder, such as a fixture.
/// @return Them, split into agents' work and helpers.
export auto occupants_of(std::span<process const> table, std::filesystem::path const& folder) -> occupants;

// ---- Codex: ~/.codex/config.toml -------------------------------------------------------------------------------

/// Whether the config trusts @p project.
/// @param config The file's text.
/// @param project The folder.
/// @return Whether it has `[projects."<folder>"]` with `trust_level = "trusted"`.
export auto codex_trusted(std::string_view config, std::string_view project) -> bool;

/// Adds or removes the trust entry for @p project, before the first table that isn't a project's.
/// @param config The file's text.
/// @param project The folder.
/// @param trusted Whether it should be trusted.
/// @return The new text (unchanged when it already was so), or why it can't be edited.
export auto codex_set_trust(std::string_view config, std::string_view project, bool trusted)
    -> std::expected<std::string, std::string>;

/// Whether a plugin is enabled.
/// @param config The file's text.
/// @param plugin The plugin, such as `planar@planar`.
/// @return Its `enabled` value, or nothing when the config doesn't name it.
export auto codex_plugin_enabled(std::string_view config, std::string_view plugin) -> std::optional<bool>;

/// Lists the plugins a config names, with their `enabled` values.
/// @param config The file's text.
/// @return Each `[plugins."<name>"]` table that has an `enabled` line, in file order.
export auto codex_plugins(std::string_view config) -> std::vector<std::pair<std::string, bool>>;

/// Sets a plugin's `enabled` value, which must already be in the config.
/// @param config The file's text.
/// @param plugin The plugin.
/// @param enabled The value.
/// @return The new text, or why it can't be edited.
export auto codex_set_plugin(std::string_view config, std::string_view plugin, bool enabled)
    -> std::expected<std::string, std::string>;

// ---- Claude Code: ~/.claude.json -------------------------------------------------------------------------------

/// Whether Claude Code trusts @p project.
/// @param config The file's text.
/// @param project The folder.
/// @return Whether `projects[<folder>].hasTrustDialogAccepted` is true.
export auto claude_trusted(std::string_view config, std::string_view project) -> bool;

/// Trusts @p project, or removes its entry.
/// @param config The file's text.
/// @param project The folder.
/// @param trusted Whether it should be trusted.
/// @return The new text, or why it can't be edited.
export auto claude_set_trust(std::string_view config, std::string_view project, bool trusted)
    -> std::expected<std::string, std::string>;

/// Edits a file in place: reads it, applies @p edit, and, when the text changed, copies the original to
/// @p backup and replaces the file atomically.
/// @param file The file.
/// @param backup Where the original goes; an existing backup is never overwritten.
/// @param edit The change.
/// @return Whether the file changed, or why it couldn't be edited.
export auto edit_file(std::filesystem::path const& file, std::filesystem::path const& backup,
                      std::function<std::expected<std::string, std::string>(std::string_view)> const& edit)
    -> std::expected<bool, std::string>;

// ---- Fixtures --------------------------------------------------------------------------------------------------

/// What a check of a fixture found.
export struct fixture_check {
  std::size_t              checked_{}; ///< Files compared.
  std::vector<std::string> problems_;  ///< What differs, one line each; empty when it matches.

  /// Whether it matches.
  /// @return True with no problems.
  [[nodiscard]] auto matches() const -> bool {
    return problems_.empty();
  }
};

/// Copies a snapshot to a new fixture, byte for byte, links and `.git` folders included.
/// @param snapshot The pristine snapshot.
/// @param fixture Where the fixture goes; it must not exist.
/// @return Nothing, or why it couldn't be copied.
export auto copy_tree(std::filesystem::path const& snapshot, std::filesystem::path const& fixture)
    -> std::expected<void, std::string>;

/// Compares two trees file by file: the same relative paths, links and bytes.
/// @param left One tree.
/// @param right The other.
/// @return What differs.
export auto compare_trees(std::filesystem::path const& left, std::filesystem::path const& right) -> fixture_check;

/// Checks a fixture against a digest listing: `<sha256>  <relative path>` lines; `#` lines and others are ignored.
/// @param fixture The fixture.
/// @param listing The listing's text.
/// @return What differs: a missing file or another digest.
export auto verify_listing(std::filesystem::path const& fixture, std::string_view listing) -> fixture_check;

} // namespace impulsor::host::machine
