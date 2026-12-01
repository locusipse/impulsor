/**
 * @file
 * @brief Implements the campaign's setup and teardown steps (design 3.13): `impulsor.fixture`, `impulsor.host_config`
 * and `impulsor.release`.
 *
 * Their reach is narrow on purpose. `fixture` and `host_config` act only on the fixture the run locked, so a scenario
 * can't point them at another folder; `host_config` changes one trust entry or one Codex plugin switch, after copying
 * the settings file's original aside once per campaign; `release` closes only workspaces still labelled with the run
 * that created them, never kills a process, and waits for the agents to exit on their own. Each reports what it saw
 * before and after, so the change is evidence in the run's history.
 * @see impulsor.activities
 */
module;

#include <glaze/json.hpp>

module impulsor.activities;

import :support;
import impulsor.backend;
import impulsor.host.machine;
import std;

/// @cond internal
// The JSON shapes have module linkage, not internal: glaze can't reflect a type without linkage.
namespace impulsor::activities {

struct fixture_input {
  std::string                action_;
  std::optional<std::string> snapshot_{};
  std::optional<std::string> listing_{};
  std::optional<std::string> to_{};
};

struct fixture_result {
  std::string                  outcome_;
  std::optional<std::string>   reason_{};
  std::string                  action_;
  std::string                  fixture_;
  std::uint64_t                files_{};
  std::optional<std::uint64_t> listed_{};
  std::vector<std::string>     problems_;
  std::optional<std::string>   archived_to_{};
  std::vector<std::int64_t>    processes_inside_; ///< Agents in the fixture, and their descendants: these block an archive.
  std::vector<std::string>     helpers_inside_;   ///< Other processes in the fixture, as `<pid> <command>`: recorded only.
};

struct host_config_input {
  std::string                host_;
  std::optional<bool>        restore_{};
  std::optional<bool>        trust_{};
  std::optional<std::string> plugin_{};
  std::optional<bool>        enabled_{};
};

struct host_config_state {
  bool                trusted_{};
  std::optional<bool> plugin_enabled_{};
};

struct host_config_result {
  std::string                      outcome_;
  std::optional<std::string>       reason_{};
  std::string                      host_;
  std::string                      file_;
  std::string                      fixture_;
  bool                             changed_{};
  std::string                      backup_;
  std::optional<host_config_state> before_{};
  std::optional<host_config_state> after_{};
  std::optional<bool>              matches_backup_{};
  std::vector<std::string>         restored_;
};

struct release_input {
  std::optional<std::int64_t> timeout_ms_{};
};

struct release_workspace {
  std::string run_id_;
  std::string workspace_id_;
  std::string state_; // closed, already_closed
};

struct release_result {
  std::string                    outcome_;
  std::optional<std::string>     reason_{};
  std::string                    campaign_;
  std::vector<release_workspace> workspaces_;
  std::vector<std::int64_t>      waited_for_;
  std::vector<std::int64_t>      still_running_;
  std::optional<std::uint64_t>   released_chats_{};
};

} // namespace impulsor::activities

template <>
struct glz::meta<impulsor::activities::fixture_input>
    : impulsor::activities::underscore_keys<impulsor::activities::fixture_input> {};
template <>
struct glz::meta<impulsor::activities::fixture_result>
    : impulsor::activities::underscore_keys<impulsor::activities::fixture_result> {};
template <>
struct glz::meta<impulsor::activities::host_config_input>
    : impulsor::activities::underscore_keys<impulsor::activities::host_config_input> {};
template <>
struct glz::meta<impulsor::activities::host_config_state>
    : impulsor::activities::underscore_keys<impulsor::activities::host_config_state> {};
template <>
struct glz::meta<impulsor::activities::host_config_result>
    : impulsor::activities::underscore_keys<impulsor::activities::host_config_result> {};
template <>
struct glz::meta<impulsor::activities::release_input>
    : impulsor::activities::underscore_keys<impulsor::activities::release_input> {};
template <>
struct glz::meta<impulsor::activities::release_workspace>
    : impulsor::activities::underscore_keys<impulsor::activities::release_workspace> {};
template <>
struct glz::meta<impulsor::activities::release_result>
    : impulsor::activities::underscore_keys<impulsor::activities::release_result> {};

namespace impulsor::activities {
namespace {

namespace machine = host::machine;

constexpr auto problems_kept = std::size_t{20};

auto read_text(std::filesystem::path const& file) -> std::optional<std::string> {
  auto in = std::ifstream(file, std::ios::binary);
  if (!in) {
    return std::nullopt;
  }
  return std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// The processes working inside @p folder, split in two. An agent (`codex` or `claude` by argv[0]) working there, or
// a process descended from one, blocks an archive: its chat would lose its folder. Anything else there was started
// on the chats' behalf by a process outside the fixture, such as the shared Codex app-server's tool helpers, which
// outlive the chats; it is recorded and doesn't block. Moving the folder keeps its working directory valid.
struct fixture_occupants {
  std::vector<std::int64_t> blocking_;
  std::vector<std::string>  helpers_;
};

auto inside(services const& with, std::filesystem::path const& folder) -> std::expected<fixture_occupants, std::string> {
  if (!with.processes_) {
    return std::unexpected(std::string{"this process can't read the process table"});
  }
  auto table = with.processes_();
  if (!table) {
    return std::unexpected(table.error());
  }
  auto by_pid = std::map<std::int64_t, machine::process const*>{};
  for (auto const& entry : *table) {
    by_pid.emplace(entry.pid_, &entry);
  }
  auto const in_folder = [&](machine::process const& entry) { return entry.cwd_ && machine::within(*entry.cwd_, folder); };
  auto const agent     = [](machine::process const& entry) {
    if (entry.argv_.empty()) {
      return false;
    }
    auto const name = std::filesystem::path(entry.argv_.front()).filename();
    return name == "codex" || name == "claude";
  };
  auto result = fixture_occupants{};
  for (auto const& entry : *table) {
    if (!in_folder(entry)) {
      continue;
    }
    auto blocks = agent(entry);
    // An ancestor that is an agent working in the fixture: its chat's own work.
    auto seen = std::set<std::int64_t>{entry.pid_};
    for (auto parent = by_pid.find(entry.ppid_); !blocks && parent != by_pid.end() && seen.insert(parent->first).second;
         parent      = by_pid.find(parent->second->ppid_)) {
      blocks = agent(*parent->second) && in_folder(*parent->second);
    }
    if (blocks) {
      result.blocking_.push_back(entry.pid_);
    } else {
      auto command = entry.argv_.empty() ? std::string{"?"} : entry.argv_.front();
      result.helpers_.push_back(std::format("{} {}", entry.pid_, command));
    }
  }
  return result;
}

// ---- impulsor.fixture ------------------------------------------------------------------------------------------

class fixture_operation final : public operation {
  fixture_input _input;
  services*     _services;

  auto finish(fixture_result& result, outcome how, std::string reason = {}) -> step {
    result.outcome_ = std::string(to_string(how));
    if (!reason.empty()) {
      result.reason_ = std::move(reason);
    }
    if (result.problems_.size() > problems_kept) {
      auto const more = result.problems_.size() - problems_kept;
      result.problems_.resize(problems_kept);
      result.problems_.push_back(std::format("and {} more", more));
    }
    return step{.done_ = succeed(write_result(result)), .wait_ = {}};
  }

  auto restore(fixture_result& result) -> step {
    auto const snapshot = std::filesystem::path(*_input.snapshot_);
    auto const fixture  = _services->fixture_;
    auto       error    = std::error_code{};
    if (std::filesystem::exists(fixture, error)) {
      return finish(result, outcome::needs_session,
                    std::format("{} already exists; archive it first, it is never overwritten", fixture.string()));
    }
    if (auto copied = machine::copy_tree(snapshot, fixture); !copied) {
      return finish(result, outcome::driver_error, copied.error());
    }
    auto const compared = machine::compare_trees(snapshot, fixture);
    result.files_       = compared.checked_;
    result.problems_    = compared.problems_;
    if (_input.listing_) {
      auto const listing = read_text(*_input.listing_);
      if (!listing) {
        return finish(result, outcome::driver_error, std::format("cannot read the listing {}", *_input.listing_));
      }
      auto const verified = machine::verify_listing(fixture, *listing);
      result.listed_      = verified.checked_;
      std::ranges::copy(verified.problems_, std::back_inserter(result.problems_));
      if (verified.checked_ == 0U) {
        result.problems_.emplace_back("the listing has no digest lines");
      }
    }
    if (!result.problems_.empty()) {
      return finish(result, outcome::needs_session, "the restored fixture isn't what its snapshot and listing record");
    }
    return finish(result, outcome::ok);
  }

  auto archive(fixture_result& result) -> step {
    auto const fixture = _services->fixture_;
    auto const target  = std::filesystem::path(*_input.to_);
    auto       error   = std::error_code{};
    if (!std::filesystem::is_directory(fixture, error)) {
      return finish(result, outcome::needs_session, std::format("no fixture at {}", fixture.string()));
    }
    if (std::filesystem::exists(target, error)) {
      return finish(result, outcome::needs_session, std::format("{} already exists; it is never overwritten", target.string()));
    }
    // A process still working in the fixture would lose its folder: the chats must be released first.
    auto const busy = inside(*_services, fixture);
    if (!busy) {
      return finish(result, outcome::driver_error, busy.error());
    }
    result.helpers_inside_ = busy->helpers_;
    if (!busy->blocking_.empty()) {
      result.processes_inside_ = busy->blocking_;
      return finish(
          result, outcome::needs_session,
          std::format("{} agent process(es) still work in the fixture; release the campaign first", busy->blocking_.size()));
    }
    std::filesystem::create_directories(target.parent_path(), error);
    error.clear();
    std::filesystem::rename(fixture, target, error);
    if (error) {
      // Another file system: copy, check the copy, and only then remove the fixture.
      if (auto copied = machine::copy_tree(fixture, target); !copied) {
        return finish(result, outcome::driver_error, copied.error());
      }
      auto const compared = machine::compare_trees(fixture, target);
      if (!compared.matches()) {
        result.problems_ = compared.problems_;
        return finish(result, outcome::driver_error, "the archive copy differs from the fixture; the fixture was kept");
      }
      error.clear();
      std::filesystem::remove_all(fixture, error);
      if (error) {
        return finish(result, outcome::driver_error,
                      std::format("archived, but the fixture couldn't be removed: {}", error.message()));
      }
    }
    auto files = std::uint64_t{};
    for (auto it = std::filesystem::recursive_directory_iterator(target, error);
         !error && it != std::filesystem::recursive_directory_iterator{}; it.increment(error)) {
      files += it->is_regular_file(error) ? 1U : 0U;
    }
    result.files_       = files;
    result.archived_to_ = target.string();
    return finish(result, outcome::ok);
  }

public:
  fixture_operation(fixture_input input, services& with) : _input(std::move(input)), _services(&with) {
  }

  auto advance() -> step override {
    auto result     = fixture_result{};
    result.action_  = _input.action_;
    result.fixture_ = _services->fixture_.string();
    if (_services->fixture_.empty()) {
      return finish(result, outcome::driver_error, "this run has no locked fixture");
    }
    return _input.action_ == "restore" ? restore(result) : archive(result);
  }
};

// ---- impulsor.host_config --------------------------------------------------------------------------------------

class host_config_operation final : public operation {
  host_config_input _input;
  services*         _services;

  [[nodiscard]] auto codex() const -> bool {
    return _input.host_ == "codex";
  }

  [[nodiscard]] auto state_of(std::string_view text) const -> host_config_state {
    auto const fixture = _services->fixture_.string();
    if (codex()) {
      return host_config_state{.trusted_ = machine::codex_trusted(text, fixture),
                               .plugin_enabled_ =
                                   _input.plugin_ ? machine::codex_plugin_enabled(text, *_input.plugin_) : std::nullopt};
    }
    return host_config_state{.trusted_ = machine::claude_trusted(text, fixture), .plugin_enabled_ = std::nullopt};
  }

  // Puts the fixture's trust, and each Codex plugin's switch, back as the backup has them. With no backup, the
  // campaign never changed the file.
  [[nodiscard]] auto restore(std::string_view text, std::string_view original, std::vector<std::string>& restored) const
      -> std::expected<std::string, std::string> {
    auto const fixture = _services->fixture_.string();
    auto const trusted = codex() ? machine::codex_trusted(original, fixture) : machine::claude_trusted(original, fixture);
    auto result = codex() ? machine::codex_set_trust(text, fixture, trusted) : machine::claude_set_trust(text, fixture, trusted);
    if (!result) {
      return result;
    }
    if (*result != text) {
      restored.emplace_back(std::format("trust {}", trusted ? "on" : "off"));
    }
    if (codex()) {
      for (auto const& [plugin, enabled] : machine::codex_plugins(original)) {
        if (machine::codex_plugin_enabled(*result, plugin) == !enabled) {
          auto switched = machine::codex_set_plugin(*result, plugin, enabled);
          if (!switched) {
            return switched;
          }
          result = std::move(switched);
          restored.emplace_back(std::format("{} {}", plugin, enabled ? "on" : "off"));
        }
      }
    }
    return result;
  }

  [[nodiscard]] auto edit(std::string_view text) const -> std::expected<std::string, std::string> {
    auto const fixture = _services->fixture_.string();
    auto       result  = std::string(text);
    if (_input.trust_) {
      auto trusted = codex() ? machine::codex_set_trust(result, fixture, *_input.trust_)
                             : machine::claude_set_trust(result, fixture, *_input.trust_);
      if (!trusted) {
        return std::unexpected(trusted.error());
      }
      result = std::move(*trusted);
    }
    if (_input.plugin_) {
      auto switched = machine::codex_set_plugin(result, *_input.plugin_, *_input.enabled_);
      if (!switched) {
        return std::unexpected(switched.error());
      }
      result = std::move(*switched);
    }
    return result;
  }

public:
  host_config_operation(host_config_input input, services& with) : _input(std::move(input)), _services(&with) {
  }

  auto advance() -> step override {
    auto const file   = codex() ? _services->codex_config_ : _services->claude_config_;
    auto const backup = _services->backups_ / _services->campaign_ / (codex() ? "codex-config.toml" : "claude.json");
    auto       result = host_config_result{};
    result.host_      = _input.host_;
    result.file_      = file.string();
    result.fixture_   = _services->fixture_.string();
    result.backup_    = backup.string();
    auto const finish = [&](outcome how, std::string reason = {}) {
      result.outcome_ = std::string(to_string(how));
      if (!reason.empty()) {
        result.reason_ = std::move(reason);
      }
      return step{.done_ = succeed(write_result(result)), .wait_ = {}};
    };
    if (_services->fixture_.empty() || _services->campaign_.empty() || file.empty() || _services->backups_.empty()) {
      return finish(outcome::driver_error, "this run has no locked fixture, campaign, settings file or backup folder");
    }
    auto const before = read_text(file);
    if (!before) {
      return finish(outcome::driver_error, std::format("cannot read {}", file.string()));
    }
    result.before_ = state_of(*before);
    if (_input.restore_.value_or(false)) {
      auto const original = read_text(backup);
      if (!original) {
        return finish(outcome::ok); // no backup: the campaign never changed this file
      }
      auto restored = std::vector<std::string>{};
      auto changed  = machine::edit_file(file, backup, [&](std::string_view text) { return restore(text, *original, restored); });
      if (!changed) {
        return finish(outcome::needs_session, changed.error());
      }
      result.changed_  = *changed;
      result.restored_ = std::move(restored);
      auto const after = read_text(file);
      if (after) {
        result.after_          = state_of(*after);
        result.matches_backup_ = *after == *original;
      }
      return finish(outcome::ok);
    }
    auto changed = machine::edit_file(file, backup, [this](std::string_view text) { return edit(text); });
    if (!changed) {
      // The file isn't shaped as the step expects (no such plugin, a trust entry it won't overwrite).
      return finish(outcome::needs_session, changed.error());
    }
    result.changed_   = *changed;
    auto const after  = read_text(file);
    auto const copied = read_text(backup);
    if (after) {
      result.after_ = state_of(*after);
    }
    if (after && copied) {
      result.matches_backup_ = *after == *copied;
    }
    return finish(outcome::ok);
  }
};

// ---- impulsor.release ------------------------------------------------------------------------------------------

class release_operation final : public operation {
  release_input                         _input;
  request                               _call;
  services*                             _services;
  release_result                        _result;
  bool                                  _closed{};
  std::chrono::system_clock::time_point _began;

  auto finish(outcome how, std::string reason = {}) -> step {
    _result.outcome_ = std::string(to_string(how));
    if (!reason.empty()) {
      _result.reason_ = std::move(reason);
    }
    return step{.done_ = succeed(write_result(_result)), .wait_ = {}};
  }

  // Checks every run has ended, then closes each workspace still labelled with its run.
  auto close() -> std::optional<step> {
    auto& with = *_services;
    auto  runs = with.campaign_runs_(with.campaign_);
    if (!runs) {
      return finish(outcome::driver_error, std::format("cannot read the campaign's runs: {}", runs.error()));
    }
    auto pids = std::set<std::int64_t>{};
    for (auto const& run : *runs) {
      if (run.run_id_ == _call.run_id_) {
        continue;
      }
      if (!run.outcome_) {
        return finish(outcome::needs_session, std::format("run {} hasn't ended; its chats are still in use", run.run_id_));
      }
    }
    auto own = with.registered_chats_(_call.run_id_);
    if (!own) {
      return finish(outcome::driver_error, std::format("cannot read the registered chats: {}", own.error()));
    }
    if (!own->empty()) {
      return finish(outcome::needs_session, "a run that releases its campaign must launch no chats of its own");
    }
    for (auto const& run : *runs) {
      if (run.run_id_ == _call.run_id_) {
        continue;
      }
      auto chats = with.registered_chats_(run.run_id_);
      if (!chats) {
        return finish(outcome::driver_error, std::format("cannot read the registered chats: {}", chats.error()));
      }
      auto workspaces = std::set<std::string>{};
      for (auto const& chat : *chats) {
        workspaces.insert(chat.workspace_id_);
        if (chat.pid_) {
          pids.insert(*chat.pid_);
        }
      }
      for (auto const& workspace : workspaces) {
        // herdr reuses a closed workspace's ID: close it only while it still carries this run's label.
        auto const expected = std::format("impulsor-{}", run.run_id_);
        auto const label    = with.terminal_->workspace_label(workspace);
        if (!label) {
          if (label.error().kind_ == backend::error_kind::rejected) {
            _result.workspaces_.push_back({.run_id_ = run.run_id_, .workspace_id_ = workspace, .state_ = "already_closed"});
            continue;
          }
          return finish(outcome::driver_error, std::format("cannot read workspace {}: {}", workspace, describe(label.error())));
        }
        if (*label != expected) {
          return finish(outcome::needs_session, std::format("workspace {} is now labelled {:?}, not {:?}; it isn't touched",
                                                            workspace, *label, expected));
        }
        if (with.adopt_workspace_) {
          with.adopt_workspace_(workspace);
        }
        if (auto closed = with.terminal_->close_workspace(workspace); !closed) {
          return finish(outcome::driver_error, std::format("cannot close workspace {}: {}", workspace, describe(closed.error())));
        }
        _result.workspaces_.push_back({.run_id_ = run.run_id_, .workspace_id_ = workspace, .state_ = "closed"});
      }
    }
    _result.waited_for_.assign(pids.begin(), pids.end());
    return std::nullopt;
  }

public:
  release_operation(release_input input, request call, services& with) : _input(input), _call(std::move(call)), _services(&with) {
    _result.campaign_ = with.campaign_;
  }

  auto advance() -> step override {
    auto& with = *_services;
    if (!_closed) {
      if (with.campaign_.empty() || !with.campaign_runs_ || !with.registered_chats_ || !with.release_campaign_ ||
          !with.processes_) {
        return finish(outcome::driver_error, "this process keeps no record of the campaign's runs and chats");
      }
      _began = with.now_();
      if (auto stopped = close()) {
        return std::move(*stopped);
      }
      _closed = true;
    }
    // The agents exit when their terminals close; nothing here signals them.
    auto table = with.processes_();
    if (!table) {
      return finish(outcome::driver_error, std::format("cannot read the process table: {}", table.error()));
    }
    _result.still_running_.clear();
    for (auto const pid : _result.waited_for_) {
      if (std::ranges::any_of(*table, [pid](auto const& entry) { return entry.pid_ == pid; })) {
        _result.still_running_.push_back(pid);
      }
    }
    if (!_result.still_running_.empty()) {
      auto const timeout = std::chrono::milliseconds{_input.timeout_ms_.value_or(15'000)};
      if (with.now_() - _began >= timeout) {
        return finish(outcome::needs_session,
                      std::format("{} agent process(es) still running after their workspaces closed; the campaign "
                                  "stays registered",
                                  _result.still_running_.size()));
      }
      return step{.done_ = std::nullopt, .wait_ = with.timing_.poll_};
    }
    auto released = with.release_campaign_(with.campaign_);
    if (!released) {
      return finish(outcome::driver_error, std::format("cannot release the campaign: {}", released.error()));
    }
    _result.released_chats_ = *released;
    return finish(outcome::ok);
  }
};

} // namespace

auto start_fixture(request call, services& with) -> std::unique_ptr<operation> {
  auto input = read_input<fixture_input>(call.input_json_);
  if (!input) {
    return std::make_unique<refused>(std::format("impulsor.fixture input: {}", input.error()));
  }
  if (input->action_ == "restore" ? !input->snapshot_ : input->action_ == "archive" ? !input->to_ : true) {
    return std::make_unique<refused>("impulsor.fixture input: action is restore (with snapshot) or archive (with to)");
  }
  return std::make_unique<fixture_operation>(std::move(*input), with);
}

auto start_host_config(request call, services& with) -> std::unique_ptr<operation> {
  auto input = read_input<host_config_input>(call.input_json_);
  if (!input) {
    return std::make_unique<refused>(std::format("impulsor.host_config input: {}", input.error()));
  }
  if (input->host_ != "codex" && input->host_ != "claude") {
    return std::make_unique<refused>("impulsor.host_config input: host is codex or claude");
  }
  if (input->plugin_.has_value() != input->enabled_.has_value() || (input->plugin_ && input->host_ != "codex")) {
    return std::make_unique<refused>("impulsor.host_config input: plugin and enabled go together, for codex only");
  }
  if (input->restore_.value_or(false) ? input->trust_ || input->plugin_ : !input->trust_ && !input->plugin_) {
    return std::make_unique<refused>("impulsor.host_config input: give restore alone, or trust, or plugin and enabled");
  }
  return std::make_unique<host_config_operation>(std::move(*input), with);
}

auto start_release(request call, services& with) -> std::unique_ptr<operation> {
  auto input = read_input<release_input>(call.input_json_);
  if (!input) {
    return std::make_unique<refused>(std::format("impulsor.release input: {}", input.error()));
  }
  return std::make_unique<release_operation>(*input, std::move(call), with);
}

} // namespace impulsor::activities
/// @endcond
