/**
 * @file
 * @brief Implements the `impulsor` command tree.
 * @see impulsor.cmd.impulsor.application
 */
module;

#include <cerrno>
#include <fcntl.h>
#include <glaze/json.hpp>
#include <unistd.h>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

#if !defined(IMPULSOR_VERSION)
#error "the build must define IMPULSOR_VERSION"
#endif

module impulsor.cmd.impulsor.application;

import std;
import centurion.engine.async;
import centurion.engine.cli;
import centurion.engine.crypto;
import centurion.engine.extension;
import centurion.engine.runtime;
import centurion.engine.store;
import centurion.engine.version;
import impulsor.activities;
import impulsor.backend;
import impulsor.backend.herdr;
import impulsor.evidence;
import impulsor.host.claude;
import impulsor.host.codex;
import impulsor.host.machine;
import impulsor.scenario;
import impulsor.session;
#if defined(IMPULSOR_VT)
import impulsor.session.local;
#endif
import impulsor.store;
import impulsor.viewer;

/// @cond internal
namespace impulsor::cmd::impulsor {
namespace {

namespace cli    = centurion::engine::cli;
namespace rt     = centurion::engine::runtime;
namespace engine = centurion::engine::store;

constexpr auto database_option = std::string_view{"database"};
constexpr auto backend_option  = std::string_view{"backend"};

enum class terminal_backend { herdr, local };

auto selected_backend(cli::arguments const& args) -> std::expected<terminal_backend, std::string> {
  auto const value = args.value(backend_option).value_or("herdr");
  if (value == "herdr") {
    return terminal_backend::herdr;
  }
  if (value == "local") {
    return terminal_backend::local;
  }
  return std::unexpected(std::format("unknown terminal backend {:?}; choose herdr or local", value));
}

auto default_database_path(environment const& env) -> std::filesystem::path {
  return env.database_.empty() ? std::filesystem::path{"impulsor.db"} : env.database_;
}

auto database_path(environment const& env, cli::arguments const& args) -> std::filesystem::path {
  if (auto const given = args.value(database_option)) {
    return std::filesystem::path(*given);
  }
  return default_database_path(env);
}

auto local_host(environment const& env) -> std::expected<std::unique_ptr<session::host>, std::string> {
  if (auto host = env.open_local_ ? env.open_local_() : nullptr) {
    return host;
  }
  return std::unexpected("this build does not have a local terminal backend");
}

// A local host cannot dispatch pending work from another process or reattach to its sessions.
// Use an absolute path so SQLite treats values such as `:memory:` and `file:...` as filenames.
auto reserve_local_database(std::filesystem::path const& requested) -> std::expected<std::filesystem::path, std::string> {
  if (requested.empty()) {
    return std::unexpected("the local backend requires --database with a new database path");
  }
  auto error = std::error_code{};
  auto path  = std::filesystem::absolute(requested, error);
  if (error) {
    return std::unexpected(std::format("cannot resolve {}: {}", requested.string(), error.message()));
  }
  for (auto const suffix : {"-journal", "-wal", "-shm"}) {
    auto sidecar = path;
    sidecar += suffix;
    auto const status = std::filesystem::symlink_status(sidecar, error);
    if (std::filesystem::exists(status) || (error && error != std::errc::no_such_file_or_directory)) {
      return std::unexpected(std::format("the local backend needs a new database path; check {}", sidecar.string()));
    }
  }
  auto const fd = ::open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
  if (fd < 0) {
    auto const failure = std::error_code(errno, std::generic_category());
    return std::unexpected(
        std::format("the local backend needs a new database path; cannot create {}: {}", path.string(), failure.message()));
  }
  if (::close(fd) != 0) {
    auto const failure = std::error_code(errno, std::generic_category());
    return std::unexpected(std::format("cannot close {}: {}", path.string(), failure.message()));
  }
  return path;
}

auto quote_argument(std::string_view text) -> std::string;

auto read_file(std::filesystem::path const& path) -> std::expected<std::string, std::string> {
  auto file = std::ifstream(path, std::ios::binary);
  if (!file) {
    return std::unexpected(std::format("cannot read {}", path.string()));
  }
  return std::string{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

auto now() -> engine::timestamp {
  return std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now());
}

struct local_fixture_lock {
  std::ostream&                errors_;
  std::optional<store::tables> registry_{};
  std::string                  owner_{};

  ~local_fixture_lock() {
    if (registry_) {
      if (auto released = registry_->release_campaign(owner_, now()); !released) {
        errors_ << std::format("impulsor: cannot unlock the local fixture: {}\n", released.error().message());
      }
    }
  }
};

auto member(glz::generic const& value, std::string_view name) -> glz::generic const* {
  if (!value.is_object()) {
    return nullptr;
  }
  auto const& members = value.get_object();
  auto const  found   = members.find(name);
  return found == members.end() ? nullptr : &found->second;
}

auto text_of(glz::generic const* value) -> std::optional<std::string> {
  return value != nullptr && value->is_string() ? std::optional{value->get_string()} : std::nullopt;
}

// `NAME=VALUE,NAME=VALUE`.
auto parse_assignments(std::string_view text) -> std::expected<std::map<std::string, std::string, std::less<>>, std::string> {
  auto result = std::map<std::string, std::string, std::less<>>{};
  for (auto const part : std::views::split(text, ',')) {
    auto const item = std::string_view(part.begin(), part.end());
    if (item.empty()) {
      continue;
    }
    auto const equals = item.find('=');
    if (equals == std::string_view::npos || equals == 0) {
      return std::unexpected(std::format("--set expects NAME=VALUE, not {:?}", item));
    }
    result.insert_or_assign(std::string(item.substr(0, equals)), std::string(item.substr(equals + 1)));
  }
  return result;
}

// The scenario's name from its path: its folder and stem, such as `t071/a`.
auto scenario_name(std::filesystem::path const& path) -> std::string {
  auto const folder = path.parent_path().filename().string();
  return folder.empty() ? path.stem().string() : std::format("{}/{}", folder, path.stem().string());
}

// What a run needs from its configuration.
struct configuration {
  std::string json_;
  std::string campaign_;
  std::string fixture_;
  bool        resume_{};
};

auto load_configuration(std::filesystem::path const& path, std::string_view assignments, environment const& env)
    -> std::expected<configuration, std::string> {
  auto text = read_file(path);
  if (!text) {
    return std::unexpected(text.error());
  }
  auto values = parse_assignments(assignments);
  if (!values) {
    return std::unexpected(values.error());
  }
  auto filled = fill_placeholders(*text, *values, env.variable_);
  if (!filled) {
    return std::unexpected(std::format("{} needs {}: give --set {}=... or set it in the environment", path.string(),
                                       filled.error(), filled.error()));
  }
  auto parsed = glz::generic{};
  if (auto const failed = glz::read_json(parsed, *filled); failed || !parsed.is_object()) {
    return std::unexpected(std::format("{} isn't a JSON object", path.string()));
  }
  auto const  campaign = text_of(member(parsed, "campaign"));
  auto const* fixture  = member(parsed, "fixture");
  auto const  dir      = fixture != nullptr ? text_of(member(*fixture, "dir")) : std::nullopt;
  if (!campaign || campaign->empty() || !dir || dir->empty()) {
    return std::unexpected(std::format("{} must name a campaign and fixture.dir", path.string()));
  }
  auto const* resume = member(parsed, "resume");
  return configuration{.json_     = glz::write_json(parsed).value_or("{}"),
                       .campaign_ = *campaign,
                       .fixture_  = *dir,
                       .resume_   = resume != nullptr && !resume->is_null()};
}

auto fail(cli::streams& io, store::outcome how, std::string_view message) -> int {
  io.err_ << std::format("impulsor: {}: {}\n", store::to_string(how), message);
  return store::exit_code(how);
}

// ---- impulsor run ------------------------------------------------------------------------------------------------

// One scenario run, as `run` and each step of `campaign` ask for it.
struct run_request {
  std::filesystem::path                scenario_;
  std::optional<std::string>           name_;
  std::optional<std::filesystem::path> config_;
  std::string                          set_;
  std::uint64_t                        attempts_{};
  std::chrono::minutes                 deadline_{};
  std::filesystem::path                database_;
  terminal_backend                     backend_{terminal_backend::herdr};
};

auto run_request_from(environment const& env, cli::arguments const& args, std::filesystem::path scenario,
                      terminal_backend selected = terminal_backend::herdr) -> run_request {
  return run_request{.scenario_ = std::move(scenario),
                     .name_     = args.value("name"),
                     .config_ =
                         args.value("config").transform([](std::string const& path) { return std::filesystem::path(path); }),
                     .set_      = args.value("set").value_or(""),
                     .attempts_ = std::stoull(args.value("attempts").value_or("1000")),
                     .deadline_ = std::chrono::minutes{std::stoll(args.value("deadline-minutes").value_or("360"))},
                     .database_ = database_path(env, args),
                     .backend_  = selected};
}

auto run_scenario(environment const& env, run_request const& request, cli::streams& io) -> int {
  auto const& scenario_path = request.scenario_;
  auto const  source        = read_file(scenario_path);
  if (!source) {
    return fail(io, store::outcome::driver_error, source.error());
  }
  auto const name        = request.name_.value_or(scenario_name(scenario_path));
  auto const config_path = request.config_.value_or(scenario_path.parent_path() / "config.json");
  auto const config      = load_configuration(config_path, request.set_, env);
  if (!config) {
    return fail(io, store::outcome::driver_error, config.error());
  }
  auto const attempts = request.attempts_;
  auto const deadline = request.deadline_;
  auto       database = request.database_;
  auto const local    = request.backend_ == terminal_backend::local;
  // Destruction stops local sessions before it releases the shared fixture lock, including on early returns.
  auto local_lock     = local_fixture_lock{.errors_ = io.err_};
  auto local_sessions = std::unique_ptr<session::host>{};
  if (local) {
    if (config->resume_) {
      return fail(io, store::outcome::driver_error, "the local backend cannot resume or reuse an earlier session");
    }
    auto opened = local_host(env);
    if (!opened) {
      return fail(io, store::outcome::driver_error, opened.error());
    }
    local_sessions             = std::move(*opened);
    auto const shared_database = default_database_path(env);
    auto       registry        = store::tables::open(shared_database);
    if (!registry) {
      return fail(io, store::outcome::driver_error,
                  std::format("cannot open the fixture registry {}: {}", shared_database.string(), registry.error().message()));
    }
    auto       owner = "impulsor-local-" + centurion::engine::crypto::random_hex_token();
    auto const held  = registry->lock_fixture(config->fixture_, owner, now());
    if (!held) {
      return fail(io, store::outcome::driver_error, std::format("cannot lock the fixture: {}", held.error().message()));
    }
    if (*held) {
      return fail(io, store::outcome::needs_session,
                  std::format("fixture {} is locked by {} in {}", config->fixture_, **held, shared_database.string()));
    }
    local_lock.registry_.emplace(std::move(*registry));
    local_lock.owner_ = std::move(owner);
    auto reserved     = reserve_local_database(database);
    if (!reserved) {
      return fail(io, store::outcome::driver_error, reserved.error());
    }
    database = std::move(*reserved);
  }

  auto tables = store::tables::open(database);
  if (!tables) {
    return fail(io, store::outcome::driver_error, std::format("cannot open {}: {}", database.string(), tables.error().message()));
  }
  auto terminal = std::shared_ptr<backend::terminal>{};
  auto guard    = std::optional<backend::owned>{};
  auto adapter  = std::optional<session::terminal_host>{};
  if (!local) {
    // R13: a herdr fixture belongs to one campaign until that campaign is released.
    auto const held = tables->lock_fixture(config->fixture_, config->campaign_, now());
    if (!held) {
      return fail(io, store::outcome::driver_error, std::format("cannot lock the fixture: {}", held.error().message()));
    }
    if (*held) {
      return fail(io, store::outcome::needs_session,
                  std::format("fixture {} is locked by campaign {}; release it with `impulsor release {}`", config->fixture_,
                              **held, **held));
    }
    auto opened = env.open_terminal_();
    if (!opened) {
      return fail(io, store::outcome::driver_error, opened.error());
    }
    terminal = std::move(*opened);
    guard.emplace(*terminal);
    adapter.emplace(*guard);
  }
  auto sessions  = host::codex::session_index(env.sessions_, env.sessions_max_age_);
  auto with      = activities::services{};
  with.terminal_ = local ? local_sessions.get() : &*adapter;
  if (local) {
    with.backend_name_ = "local";
  }
  with.sessions_ = &sessions;
  with.timing_   = env.timing_;
  // The chats' files and the settings backups sit beside the database, as absolute paths: a chat starts in its
  // fixture, so a path relative to this working directory would name a file it can't find.
  auto const data_folder = std::filesystem::absolute(database).parent_path();
  // Claude Code chats: each gets a hook settings file and spool here, and its hooks run this binary (architecture 3.4).
  with.claude_dir_ = data_folder / "claude";
  if (auto const self = env.executable_ ? env.executable_() : std::nullopt) {
    with.claude_hook_command_ = std::format("{} claude-hook", quote_argument(self->string()));
  }
  with.bind_chat_ = [&tables](activities::launched_chat const& chat) -> std::expected<void, std::string> {
    auto bound = tables->bind_chat(
        store::chat_binding{.run_id_       = chat.run_id_,
                            .chat_         = chat.chat_,
                            .workspace_id_ = chat.workspace_id_,
                            .pane_id_      = chat.pane_id_,
                            .pid_          = chat.pid_,
                            .thread_id_    = chat.thread_id_,
                            .launched_at_  = std::chrono::time_point_cast<std::chrono::milliseconds>(chat.launched_at_),
                            .released_at_  = std::nullopt});
    if (!bound) {
      return std::unexpected(std::string(bound.error().message()));
    }
    return {};
  };
  // The campaign's setup and teardown steps act on this campaign and its locked fixture alone (architecture 3.13).
  with.campaign_      = config->campaign_;
  with.fixture_       = config->fixture_;
  with.codex_config_  = env.codex_config_;
  with.claude_config_ = env.claude_config_;
  with.backups_       = data_folder / "backups";
  with.processes_     = env.processes_;
  if (guard) {
    with.adopt_workspace_ = [&guard](std::string_view workspace) { guard->adopt(workspace); };
    with.adopt_pane_      = [&guard](std::string_view workspace, std::string_view pane) { guard->adopt_pane(workspace, pane); };
  }
  with.campaign_runs_ = [&tables](std::string_view campaign) -> std::expected<std::vector<activities::earlier_run>, std::string> {
    auto runs = tables->campaign_runs(campaign);
    if (!runs) {
      return std::unexpected(std::string(runs.error().message()));
    }
    auto result = std::vector<activities::earlier_run>{};
    for (auto const& run : *runs) {
      result.push_back(activities::earlier_run{
          .run_id_  = run.run_id_,
          .outcome_ = run.outcome_ ? std::optional{std::string(store::to_string(*run.outcome_))} : std::nullopt});
    }
    return result;
  };
  with.registered_chats_ =
      [&tables](std::string_view run_id) -> std::expected<std::vector<activities::launched_chat>, std::string> {
    auto chats = tables->chats(run_id);
    if (!chats) {
      return std::unexpected(std::string(chats.error().message()));
    }
    auto result = std::vector<activities::launched_chat>{};
    for (auto const& chat : *chats) {
      if (!chat.released_at_) {
        result.push_back(activities::launched_chat{.run_id_       = chat.run_id_,
                                                   .chat_         = chat.chat_,
                                                   .workspace_id_ = chat.workspace_id_,
                                                   .pane_id_      = chat.pane_id_,
                                                   .pid_          = chat.pid_,
                                                   .thread_id_    = chat.thread_id_,
                                                   .launched_at_  = chat.launched_at_});
      }
    }
    return result;
  };
  with.all_registered_chats_ = [&tables]() -> std::expected<std::vector<activities::launched_chat>, std::string> {
    auto chats = tables->registered_chats();
    if (!chats) {
      return std::unexpected(std::string(chats.error().message()));
    }
    auto result = std::vector<activities::launched_chat>{};
    for (auto const& chat : *chats) {
      result.push_back(activities::launched_chat{.run_id_       = chat.run_id_,
                                                 .chat_         = chat.chat_,
                                                 .workspace_id_ = chat.workspace_id_,
                                                 .pane_id_      = chat.pane_id_,
                                                 .pid_          = chat.pid_,
                                                 .thread_id_    = chat.thread_id_,
                                                 .launched_at_  = chat.launched_at_});
    }
    return result;
  };
  with.release_campaign_ = [&tables](std::string_view campaign) -> std::expected<std::size_t, std::string> {
    auto released = tables->release_campaign(campaign, now());
    if (!released) {
      return std::unexpected(std::string(released.error().message()));
    }
    return *released;
  };
  with.latest_run_ = [&tables](std::string_view campaign, std::string_view scenario,
                               std::string_view excluding) -> std::expected<std::optional<activities::earlier_run>, std::string> {
    auto latest = tables->latest_run(campaign, scenario, excluding);
    if (!latest) {
      return std::unexpected(std::string(latest.error().message()));
    }
    if (!*latest) {
      return std::optional<activities::earlier_run>{};
    }
    auto const& found = **latest;
    return std::optional{activities::earlier_run{
        .run_id_  = found.run_id_,
        .outcome_ = found.outcome_ ? std::optional{std::string(store::to_string(*found.outcome_))} : std::nullopt}};
  };

  auto executor = centurion::engine::async::thread_executor{};
  auto registry = std::make_shared<centurion::engine::extension::registry>();
  if (auto registered = activities::register_activities(*registry, with, executor); !registered) {
    return fail(io, store::outcome::crash, registered.error().message());
  }
  auto outcome = std::pair{store::outcome::crash, std::string{}};
  auto run_id  = std::string{};
  auto grants  = activities::grants();
  if (local) {
    std::erase_if(grants, [](auto const& grant) { return grant.capability_ == activities::machine_capability; });
  }
  {
    auto host = rt::runtime::open(rt::runtime_options{
        .database_ = {.path_ = database}, .extensions_ = registry, .budget_ = scenario_budget(attempts, deadline)});
    if (!host) {
      return fail(io, store::outcome::driver_error, std::format("cannot open the engine: {}", host.error().message()));
    }
    with.evidence_    = &host->activities();
    with.identifiers_ = [&host] { return host->new_identifier(); };
    auto const run    = rt::start_script_run(*host, rt::script_start{.source_         = scenario::compose(name, *source),
                                                                     .name_           = name,
                                                                     .engine_version_ = std::string(scenario::engine_version),
                                                                     .input_json_     = config->json_,
                                                                     .principal_      = "local",
                                                                     .auto_resume_    = !local,
                                                                     .budget_         = {},
                                                                     .grants_         = std::move(grants)});
    if (!run) {
      return fail(io, store::outcome::driver_error, std::format("cannot start {}: {}", name, run.error().message()));
    }
    run_id = run->id_;
    if (auto recorded = tables->record_start(store::run_record{.run_id_     = run_id,
                                                               .campaign_   = config->campaign_,
                                                               .scenario_   = name,
                                                               .started_at_ = now(),
                                                               .fixture_    = config->fixture_});
        !recorded) {
      return fail(io, store::outcome::driver_error, recorded.error().message());
    }
    io.out_ << std::format("run {} {} (campaign {})\n", run_id, name, config->campaign_);
    if (auto started = host->start(); !started) {
      return fail(io, store::outcome::crash, started.error().message());
    }
    auto const settled = host->run_until_settled(run_id, deadline + std::chrono::minutes{5});
    auto const stopped = host->stop();
    auto const latest  = host->workflows().run(run_id);
    if (!settled || !latest || !*latest || !rt::settled((**latest).status_)) {
      outcome = {store::outcome::driver_error,
                 settled ? "the run didn't finish in time" : std::string(settled.error().message())};
    } else {
      outcome = run_outcome(**latest);
    }
    if (!stopped && outcome.first == store::outcome::completed) {
      outcome = {store::outcome::crash, std::format("the engine stopped with an error: {}", stopped.error().message())};
    }
  }
  if (local_sessions) {
    local_sessions.reset();
    if (auto released = tables->release_campaign(config->campaign_, now()); !released) {
      io.err_ << std::format("impulsor: local chats weren't unregistered: {}\n", released.error().message());
    }
  }
  if (auto recorded = tables->record_end(run_id, outcome.first, now()); !recorded) {
    io.err_ << std::format("impulsor: the outcome wasn't recorded: {}\n", recorded.error().message());
  }
  io.out_ << std::format("{} {}{}{}\n", run_id, store::to_string(outcome.first), outcome.second.empty() ? "" : ": ",
                         outcome.second);
  return store::exit_code(outcome.first);
}

auto run_command(environment const& env, cli::arguments const& args, cli::streams& io) -> int {
  auto const selected = selected_backend(args);
  if (!selected) {
    return fail(io, store::outcome::driver_error, selected.error());
  }
  if (*selected == terminal_backend::local && !args.value(database_option)) {
    return fail(io, store::outcome::driver_error, "the local backend requires --database with a new database path");
  }
  return run_scenario(env, run_request_from(env, args, *args.value("scenario"), *selected), io);
}

// ---- impulsor campaign -------------------------------------------------------------------------------------------

// A campaign folder's `campaign.json`: the scenarios to run in order, and the teardown (architecture 3.13).
struct campaign_plan {
  std::vector<std::string> runs_;
  std::string              teardown_;
};

auto load_campaign(std::filesystem::path const& folder) -> std::expected<campaign_plan, std::string> {
  auto const file = folder / "campaign.json";
  auto const text = read_file(file);
  if (!text) {
    return std::unexpected(text.error());
  }
  auto parsed = glz::generic{};
  if (auto const failed = glz::read_json(parsed, *text); failed || !parsed.is_object()) {
    return std::unexpected(std::format("{} isn't a JSON object", file.string()));
  }
  auto        plan = campaign_plan{};
  auto const* runs = member(parsed, "runs");
  if (runs == nullptr || !runs->is_array() || runs->get_array().empty()) {
    return std::unexpected(std::format("{} must list its runs, such as \"runs\": [\"setup\", \"probe\"]", file.string()));
  }
  for (auto const& entry : runs->get_array()) {
    if (!entry.is_string() || entry.get_string().empty()) {
      return std::unexpected(std::format("{}: each run is a scenario's name in the folder, without .lua", file.string()));
    }
    plan.runs_.push_back(entry.get_string());
  }
  plan.teardown_ = text_of(member(parsed, "teardown")).value_or("");
  return plan;
}

auto campaign_command(environment const& env, cli::arguments const& args, cli::streams& io) -> int {
  auto const selected = selected_backend(args);
  if (!selected) {
    return fail(io, store::outcome::driver_error, selected.error());
  }
  if (*selected == terminal_backend::local) {
    return fail(io, store::outcome::driver_error, "the local backend cannot run a campaign");
  }
  auto const folder = std::filesystem::path(*args.value("folder"));
  auto const plan   = load_campaign(folder);
  if (!plan) {
    return fail(io, store::outcome::driver_error, plan.error());
  }
  auto steps = plan->runs_;
  if (args.flag("teardown")) {
    if (plan->teardown_.empty()) {
      return fail(io, store::outcome::driver_error, std::format("{}/campaign.json names no teardown", folder.string()));
    }
    steps = {plan->teardown_};
  } else if (auto const from = args.value("from")) {
    auto const start = std::ranges::find(steps, *from);
    if (start == steps.end()) {
      return fail(io, store::outcome::driver_error, std::format("{} isn't one of the campaign's runs", *from));
    }
    steps.erase(steps.begin(), start);
  }
  for (auto const& step : steps) {
    io.out_ << std::format("== {}\n", step);
    auto const code = run_scenario(env, run_request_from(env, args, folder / std::format("{}.lua", step)), io);
    if (code != 0) {
      io.out_ << std::format("campaign stopped at {}; later runs weren't started. Its chats stay open (R8): {}\n", step,
                             plan->teardown_.empty() ? "release them with impulsor release"
                                                     : "run the teardown with --teardown when you're done with them");
      return code;
    }
  }
  if (args.flag("teardown")) {
    io.out_ << "campaign torn down\n";
  } else {
    io.out_ << std::format("campaign completed: {} run(s){}\n", steps.size(),
                           plan->teardown_.empty() ? "" : "; run it again with --teardown to close its chats and undo its setup");
  }
  return 0;
}

// ---- impulsor doctor ---------------------------------------------------------------------------------------------

// Looks for processes still working in the fixtures this database's runs used (architecture 3.13). A registered chat's agent
// is expected there. Anything else is reported as a warning, not a failure: an agent a campaign didn't release, or
// a helper the shared Codex app-server started in a chat's folder and kept after the chat exited. impulsor never
// signals them; the owner decides. Returns how many checks failed.
auto doctor_fixtures(environment const& env, store::tables const& tables, std::vector<store::chat_binding> const& chats,
                     std::optional<std::string_view> named, cli::streams& io) -> int {
  auto fixtures = tables.fixtures();
  if (!fixtures) {
    io.out_ << std::format("FAIL fixtures: {}\n", fixtures.error().message());
    return 1;
  }
  // Folders named with --fixture: older runs didn't record theirs.
  for (auto const part : std::views::split(named.value_or(""), ',')) {
    auto folder = std::string(part.begin(), part.end());
    if (!folder.empty() && !std::ranges::contains(*fixtures, folder)) {
      fixtures->push_back(std::move(folder));
    }
  }
  if (fixtures->empty()) {
    return 0;
  }
  auto table = env.processes_ ? env.processes_()
                              : std::expected<std::vector<host::machine::process>, std::string>(
                                    std::unexpected(std::string{"this binary can't read the process table"}));
  if (!table) {
    io.out_ << std::format("FAIL process table: {}\n", table.error());
    return 1;
  }
  auto registered = std::set<std::int64_t>{};
  for (auto const& chat : chats) {
    if (chat.pid_) {
      registered.insert(*chat.pid_);
    }
  }
  auto const command = [](host::machine::process const& entry) {
    return entry.argv_.empty() ? std::string{"?"} : entry.argv_.front();
  };
  for (auto const& fixture : *fixtures) {
    auto const found = host::machine::occupants_of(*table, fixture);
    auto       lines = std::vector<std::string>{};
    for (auto const& entry : found.agents_) {
      if (!registered.contains(entry.pid_)) {
        lines.push_back(std::format("{} {} (agent's work, no registered chat)", entry.pid_, command(entry)));
      }
    }
    for (auto const& entry : found.helpers_) {
      lines.push_back(std::format("{} {} (helper, parent {})", entry.pid_, command(entry), entry.ppid_));
    }
    if (lines.empty()) {
      io.out_ << std::format("ok   fixture {}: no leftover processes\n", fixture);
      continue;
    }
    io.out_ << std::format("warn fixture {}: {} leftover process(es); impulsor doesn't stop them\n", fixture, lines.size());
    for (auto const& line : lines) {
      io.out_ << std::format("       {}\n", line);
    }
  }
  return 0;
}

auto doctor_command(environment const& env, cli::arguments const& args, cli::streams& io) -> int {
  auto const selected = selected_backend(args);
  if (!selected) {
    return fail(io, store::outcome::driver_error, selected.error());
  }
  auto local = std::unique_ptr<session::host>{};
  if (*selected == terminal_backend::local) {
    auto opened = local_host(env);
    if (!opened) {
      return fail(io, store::outcome::driver_error, opened.error());
    }
    local = std::move(*opened);
  }
  auto failures = 0;
  auto report   = [&](bool ok, std::string_view what, std::string_view detail) {
    io.out_ << std::format("{} {}{}{}\n", ok ? "ok  " : "FAIL", what, detail.empty() ? "" : ": ", detail);
    failures += ok ? 0 : 1;
  };
  auto const database = database_path(env, args);
  {
    auto host = rt::runtime::open(rt::runtime_options{.database_ = {.path_ = database}});
    report(host.has_value(), "engine database", host ? database.string() : std::string(host.error().message()));
    if (host) {
      auto const checked = rt::check_script(*host, R"(workflow.complete(json.encode({ok = regex.find("abc", "b") == 2})))",
                                            scenario::engine_version, "{}");
      report(checked && checked->result_json_ == R"({"ok":true})", "engine serves the scenario surface",
             scenario::engine_version);
    }
  }
  auto tables = store::tables::open(database);
  report(tables.has_value(), "impulsor tables",
         tables ? std::string(store::migrations_table) : std::string(tables.error().message()));
  if (tables) {
    auto const chats = tables->registered_chats();
    report(chats.has_value(), "registered chats", chats ? std::to_string(chats->size()) : std::string(chats.error().message()));
    if (chats) {
      failures += doctor_fixtures(env, *tables, *chats, args.value("fixture"), io);
    }
  }
  auto const report_terminal = [&](session::host& host) {
    auto const server = host.info();
    report(server.has_value(), "terminal backend",
           server ? std::format("{} protocol {}", server->version_, server->protocol_)
                  : backend::to_string(server.error().kind_));
  };
  if (local) {
    report_terminal(*local);
  } else {
    auto terminal = env.open_terminal_();
    if (!terminal) {
      report(false, "terminal backend", terminal.error());
    } else {
      auto adapter = session::terminal_host{**terminal};
      report_terminal(adapter);
    }
  }
  auto error = std::error_code{};
  report(std::filesystem::is_directory(env.sessions_, error), "codex sessions", env.sessions_.string());
  return failures == 0 ? 0 : store::exit_code(store::outcome::driver_error);
}

// ---- impulsor release --------------------------------------------------------------------------------------------

auto release_command(environment const& env, cli::arguments const& args, cli::streams& io) -> int {
  auto const database = database_path(env, args);
  auto       tables   = store::tables::open(database);
  if (!tables) {
    return fail(io, store::outcome::driver_error, tables.error().message());
  }
  auto const campaign = *args.value("campaign");
  auto const released = tables->release_campaign(campaign, now());
  if (!released) {
    return fail(io, store::outcome::driver_error, released.error().message());
  }
  io.out_ << std::format("released campaign {}: {} chat(s); its fixtures are unlocked; panes are left open\n", campaign,
                         *released);
  return 0;
}

// ---- impulsor note and impulsor export ---------------------------------------------------------------------------

auto note_command(environment const& env, cli::arguments const& args, cli::streams& io) -> int {
  auto tables = store::tables::open(database_path(env, args));
  if (!tables) {
    return fail(io, store::outcome::driver_error, tables.error().message());
  }
  auto const run_id = *args.value("run");
  auto const known  = tables->run(run_id);
  if (!known || !*known) {
    return fail(io, store::outcome::driver_error, std::format("no impulsor run {}", run_id));
  }
  auto ref = std::optional<std::int64_t>{};
  if (auto const given = args.value("ref")) {
    auto value = std::int64_t{};
    if (std::from_chars(given->data(), given->data() + given->size(), value).ec != std::errc{} || value < 1) {
      return fail(io, store::outcome::driver_error, std::format("--ref expects an event's seq, not {:?}", *given));
    }
    ref = value;
  }
  auto const author = args.value("author").value_or("operator");
  if (author != "operator" && author != "human") {
    return fail(io, store::outcome::driver_error, "--author is operator or human");
  }
  auto const added = tables->add_note(store::note{
      .id_ = 0, .run_id_ = run_id, .ref_seq_ = ref, .author_ = author, .text_ = *args.value("text"), .created_at_ = now()});
  if (!added) {
    return fail(io, store::outcome::driver_error, added.error().message());
  }
  io.out_ << std::format("note {} on run {}\n", *added, run_id);
  return 0;
}

auto export_command(environment const& env, cli::arguments const& args, cli::streams& io) -> int {
  auto const database = database_path(env, args);
  auto       tables   = store::tables::open(database);
  if (!tables) {
    return fail(io, store::outcome::driver_error, tables.error().message());
  }
  auto host = rt::runtime::open(rt::runtime_options{.database_ = {.path_ = database}});
  if (!host) {
    return fail(io, store::outcome::driver_error, host.error().message());
  }
  auto const lines = evidence::export_run(host->workflows(), host->activities(), *tables, *args.value("run"));
  if (!lines) {
    return fail(io, store::outcome::driver_error, lines.error());
  }
  auto file = std::ofstream{};
  if (auto const out = args.value("out")) {
    file.open(*out, std::ios::binary | std::ios::trunc);
    if (!file) {
      return fail(io, store::outcome::driver_error, std::format("cannot write {}", *out));
    }
  }
  auto& target = file.is_open() ? static_cast<std::ostream&>(file) : io.out_;
  for (auto const& entry : *lines) {
    target << entry << '\n';
  }
  return 0;
}

// ---- impulsor view (architecture 3.10) ----------------------------------------------------------------------------

auto view_command(environment const& env, cli::arguments const& args, cli::streams& io) -> int {
  auto const database = database_path(env, args);
  // Each read opens the file afresh, so the viewer sees what running scenarios write meanwhile.
  auto read_runs = [database]() -> std::expected<std::vector<viewer::run_row>, std::string> {
    auto tables = store::tables::open(database);
    auto host   = rt::runtime::open(rt::runtime_options{.database_ = {.path_ = database}});
    if (!tables || !host) {
      return std::unexpected(std::format("cannot open {}", database.string()));
    }
    return viewer::load_runs(*tables, host->workflows(), 200);
  };
  auto read_run = [database](std::string_view run_id) -> std::expected<viewer::run_detail, std::string> {
    auto tables = store::tables::open(database);
    auto host   = rt::runtime::open(rt::runtime_options{.database_ = {.path_ = database}});
    if (!tables || !host) {
      return std::unexpected(std::format("cannot open {}", database.string()));
    }
    return viewer::load_run(host->workflows(), host->activities(), *tables, run_id);
  };
  auto const run = args.value("run");
  if (!args.flag("once")) {
    return viewer::interactive(viewer::sources{.runs_ = read_runs, .run_ = read_run}, run);
  }
  auto const width  = std::stoi(args.value("width").value_or("120"));
  auto const height = std::stoi(args.value("height").value_or("40"));
  auto const now_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
  if (run) {
    auto const detail = read_run(*run);
    if (!detail) {
      return fail(io, store::outcome::driver_error, detail.error());
    }
    io.out_ << viewer::render_run(*detail, detail->steps_.size(), now_ms, width, height) << '\n';
    return 0;
  }
  auto const rows = read_runs();
  if (!rows) {
    return fail(io, store::outcome::driver_error, rows.error());
  }
  io.out_ << viewer::render_overview(*rows, 0, width, height) << '\n';
  return 0;
}

// ---- impulsor grade (R14) -----------------------------------------------------------------------------------------

// Grades an export from the file alone. Exit 0: every check held and the history shows the recorded outcome; 1: a
// check failed; 2: the file isn't an export.
auto grade_command(cli::arguments const& args, cli::streams& io) -> int {
  auto file = std::ifstream(*args.value("export"), std::ios::binary);
  if (!file) {
    io.err_ << std::format("impulsor grade: cannot read {}\n", *args.value("export"));
    return 2;
  }
  auto lines = std::vector<std::string>{};
  for (auto line = std::string{}; std::getline(file, line);) {
    lines.push_back(std::move(line));
  }
  auto const report = evidence::grade(lines);
  if (!report) {
    io.err_ << std::format("impulsor grade: {}\n", report.error());
    return 2;
  }
  for (auto const& made : report->checks_) {
    if (!made.passed_ || args.flag("verbose")) {
      io.out_ << std::format("{} {:<26} {:<40} {}\n", made.passed_ ? "ok  " : "FAIL", made.step_, made.what_, made.detail_);
    }
  }
  auto const failed = std::ranges::count_if(report->checks_, [](auto const& made) { return !made.passed_; });
  io.out_ << std::format("run {}: {} checks, {} failed, {} decision(s) without a known rule; {} {}\n", report->run_id_,
                         report->checks_.size(), failed, report->unchecked_,
                         report->agrees() ? "the export reproduces" : "the export does NOT reproduce", report->recorded_outcome_);
  return report->agrees() ? 0 : 1;
}

// ---- impulsor setup (architecture 3.12) ---------------------------------------------------------------------------

// The herdr plugin's second build step: link `impulsor` onto PATH and create the data folder. It never replaces a
// file it didn't make.
auto setup_command(environment const& env, cli::streams& io) -> int {
  auto const self = env.executable_ ? env.executable_() : std::nullopt;
  if (!self) {
    return fail(io, store::outcome::driver_error, "cannot tell where this impulsor binary is");
  }
  auto error = std::error_code{};
  std::filesystem::create_directories(env.data_dir_, error);
  if (error) {
    return fail(io, store::outcome::driver_error, std::format("cannot create {}: {}", env.data_dir_.string(), error.message()));
  }
  io.out_ << std::format("data: {}\n", env.data_dir_.string());
  std::filesystem::create_directories(env.bin_dir_, error);
  if (error) {
    return fail(io, store::outcome::driver_error, std::format("cannot create {}: {}", env.bin_dir_.string(), error.message()));
  }
  auto const link   = env.bin_dir_ / "impulsor";
  auto const status = std::filesystem::symlink_status(link, error);
  if (std::filesystem::is_symlink(status)) {
    auto const target = std::filesystem::read_symlink(link, error);
    if (target == *self) {
      io.out_ << std::format("linked: {} -> {} (already)\n", link.string(), self->string());
    } else {
      // A link we made for another install of this plugin is ours to move; anything else isn't touched.
      auto const ours = target.filename() == "impulsor" && target.parent_path().filename() == "bin";
      if (!ours) {
        io.out_ << std::format("skipped: {} points to {}, not a impulsor install\n", link.string(), target.string());
      } else {
        std::filesystem::remove(link, error);
        std::filesystem::create_symlink(*self, link, error);
        io.out_ << std::format("linked: {} -> {} (was {})\n", link.string(), self->string(), target.string());
      }
    }
  } else if (std::filesystem::exists(status)) {
    io.out_ << std::format("skipped: {} exists and isn't a link\n", link.string());
  } else {
    std::filesystem::create_symlink(*self, link, error);
    if (error) {
      return fail(io, store::outcome::driver_error, std::format("cannot link {}: {}", link.string(), error.message()));
    }
    io.out_ << std::format("linked: {} -> {}\n", link.string(), self->string());
  }
  auto const path    = env.variable_ ? env.variable_("PATH").value_or("") : std::string{};
  auto const on_path = std::ranges::any_of(std::views::split(path, ':'), [&](auto const part) {
    return std::filesystem::path(std::string_view(part.begin(), part.end())) == env.bin_dir_;
  });
  if (!on_path) {
    io.out_ << std::format("note: {} isn't on PATH; add it to use `impulsor` directly\n", env.bin_dir_.string());
  }
  return 0;
}

auto executable_path() -> std::optional<std::filesystem::path> {
#if defined(__APPLE__)
  auto size = std::uint32_t{0};
  _NSGetExecutablePath(nullptr, &size);
  auto buffer = std::string(size, '\0');
  if (_NSGetExecutablePath(buffer.data(), &size) != 0) {
    return std::nullopt;
  }
  buffer.resize(std::strlen(buffer.c_str()));
  auto error     = std::error_code{};
  auto canonical = std::filesystem::canonical(buffer, error);
  return error ? std::nullopt : std::optional{canonical};
#else
  auto error     = std::error_code{};
  auto canonical = std::filesystem::canonical("/proc/self/exe", error);
  return error ? std::nullopt : std::optional{canonical};
#endif
}

// ---- Claude Code hooks (architecture 3.4) ------------------------------------------------------------------------

// Run by Claude Code for each hooked event, with the event on stdin. It appends one spool line and prints nothing:
// its exit status and output must never change what Claude does, so it always exits 0.
auto claude_hook_command(environment const& env, cli::arguments const& args, cli::streams& io) -> int {
  auto const input = env.read_input_ ? env.read_input_() : std::string{};
  auto const line =
      host::claude::spool_line(input, std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now()));
  if (!line) {
    io.err_ << std::format("impulsor claude-hook: {}\n", line.error());
    return 0;
  }
  // One write in append mode, so lines from hooks that run at once don't interleave.
  auto out = std::ofstream(*args.value("spool"), std::ios::binary | std::ios::app);
  out << (*line + "\n");
  if (!out) {
    io.err_ << std::format("impulsor claude-hook: cannot append to {}\n", *args.value("spool"));
  }
  return 0;
}

auto quote_argument(std::string_view text) -> std::string {
  auto quoted = std::string{"'"};
  for (auto const c : text) {
    quoted += c == '\'' ? std::string{"'\\''"} : std::string(1, c);
  }
  return quoted + "'";
}

auto claude_settings_command(cli::arguments const& args, cli::streams& io) -> int {
  auto const command =
      std::format("{} claude-hook --spool {}", quote_argument(*args.value("impulsor")), quote_argument(*args.value("spool")));
  io.out_ << host::claude::settings_json(command) << '\n';
  return 0;
}

} // namespace

auto version() -> std::string_view {
  return IMPULSOR_VERSION;
}

auto production_environment() -> environment {
  auto variable = [](std::string_view name) -> std::optional<std::string> {
    // NOLINTNEXTLINE(concurrency-mt-unsafe): read once per lookup on the command's own thread.
    auto const* value = std::getenv(std::string(name).c_str());
    return value == nullptr ? std::nullopt : std::optional<std::string>{value};
  };
  auto const codex_home = variable("CODEX_HOME")
                              .transform([](std::string const& home) { return std::filesystem::path(home); })
                              .value_or(std::filesystem::path(variable("HOME").value_or(".")) / ".codex");
  auto const home       = std::filesystem::path(variable("HOME").value_or("."));
  auto const data_dir   = data_folder(variable("XDG_DATA_HOME")
                                          .transform([](std::string const& dir) { return std::filesystem::path(dir); })
                                          .value_or(home / ".local" / "share"));
  // $IMPULSOR_DATABASE, else impulsor.db in the data folder once setup has made it; empty means impulsor.db here.
  auto const database = variable("IMPULSOR_DATABASE")
                            .transform([](std::string const& file) { return std::filesystem::path(file); })
                            .or_else([&data_dir]() -> std::optional<std::filesystem::path> {
                              auto error = std::error_code{};
                              if (std::filesystem::is_directory(data_dir, error)) {
                                return data_dir / "impulsor.db";
                              }
                              return std::nullopt;
                            })
                            .value_or(std::filesystem::path{});
  auto const bin_dir  = variable("XDG_BIN_HOME")
                            .transform([](std::string const& dir) { return std::filesystem::path(dir); })
                            .value_or(home / ".local" / "bin");
  return environment{
      .open_terminal_ = []() -> std::expected<std::shared_ptr<backend::terminal>, std::string> {
        auto const path = backend::herdr::default_socket_path();
        if (!path) {
          return std::unexpected(std::string{"no herdr socket: set HERDR_SOCKET_PATH or HOME"});
        }
        struct connection {
          backend::herdr::socket_transport transport_;
          backend::herdr::client           client_;
          explicit connection(std::filesystem::path socket) : transport_(std::move(socket)), client_(transport_) {
          }
        };
        auto opened  = std::make_shared<connection>(*path);
        auto checked = opened->client_.check();
        if (!checked) {
          return std::unexpected(std::format("herdr at {}: {}", path->string(), checked.error().message_));
        }
        return std::shared_ptr<backend::terminal>(opened, &opened->client_);
      },
      .sessions_         = codex_home / "sessions",
      .sessions_max_age_ = std::chrono::hours{48},
      .timing_           = {},
      .database_         = database,
      .data_dir_         = data_dir,
      .bin_dir_          = bin_dir,
      .executable_       = executable_path,
      .read_input_       = [] { return std::string{std::istreambuf_iterator<char>(std::cin), std::istreambuf_iterator<char>()}; },
      .variable_         = variable,
      .codex_config_     = codex_home / "config.toml",
      .claude_config_    = variable("CLAUDE_CONFIG_DIR")
                               .transform([](std::string const& dir) { return std::filesystem::path(dir) / ".claude.json"; })
                               .value_or(home / ".claude.json"),
      .processes_        = [] { return host::machine::list_processes(); },
#if defined(IMPULSOR_VT)
      .open_local_ = [] { return std::make_unique<session::local::local_host>(); },
#endif
  };
}

auto run_outcome(engine::workflow_run const& run) -> std::pair<store::outcome, std::string> {
  auto parsed = glz::generic{};
  switch (run.status_) {
  case engine::run_status::completed: {
    if (run.result_json_ && !glz::read_json(parsed, *run.result_json_) && text_of(member(parsed, "outcome")) == "completed") {
      return {store::outcome::completed, {}};
    }
    return {store::outcome::crash, "the scenario finished without {\"outcome\": \"completed\"}"};
  }
  case engine::run_status::nondeterministic:
    return {store::outcome::nondeterministic, "the scenario diverged from its own history"};
  case engine::run_status::cancelled:
    return {store::outcome::needs_session, "the run was cancelled"};
  case engine::run_status::failed: {
    if (!run.error_json_ || glz::read_json(parsed, *run.error_json_)) {
      return {store::outcome::crash, "the run failed without a reason"};
    }
    auto const code    = text_of(member(parsed, "code")).value_or("");
    auto const message = text_of(member(parsed, "message")).value_or(code);
    if (code == "stopped") {
      auto const named =
          text_of(member(parsed, "outcome")).and_then([](std::string const& name) { return store::parse_outcome(name); });
      return {named.value_or(store::outcome::crash), text_of(member(parsed, "reason")).value_or("")};
    }
    if (code == "resource_exhausted" || code == "run_deadline_exceeded") {
      return {store::outcome::driver_error, message};
    }
    if (code == "nondeterministic") {
      return {store::outcome::nondeterministic, message};
    }
    return {store::outcome::crash, std::format("{}: {}", code, message)};
  }
  default:
    return {store::outcome::driver_error, "the run hasn't finished"};
  }
}

auto scenario_budget(std::uint64_t attempts, std::chrono::milliseconds deadline) -> rt::run_budget {
  return rt::run_budget{.input_bytes_          = std::uint64_t{64} << 20U,
                        .result_bytes_         = largest_capture_bytes * scenario_activity_concurrency,
                        .evidence_bytes_       = std::nullopt,
                        .activity_concurrency_ = scenario_activity_concurrency,
                        .attempt_ceiling_      = attempts,
                        .run_deadline_         = deadline};
}

auto fill_placeholders(std::string_view text, std::map<std::string, std::string, std::less<>> const& values,
                       std::function<std::optional<std::string>(std::string_view)> const& variable)
    -> std::expected<std::string, std::string> {
  auto result = std::string{};
  for (auto at = std::size_t{};;) {
    auto const open = text.find("${", at);
    if (open == std::string_view::npos) {
      result += text.substr(at);
      return result;
    }
    auto const close = text.find('}', open + 2);
    if (close == std::string_view::npos) {
      result += text.substr(at);
      return result;
    }
    auto const name  = text.substr(open + 2, close - open - 2);
    auto       value = std::optional<std::string>{};
    if (auto const given = values.find(name); given != values.end()) {
      value = given->second;
    } else if (variable) {
      value = variable(name);
    }
    if (!value) {
      return std::unexpected(std::string(name));
    }
    // The value lands inside a JSON string: escape it as one.
    auto const quoted = glz::write_json(*value).value_or(std::string{R"("")"});
    result += text.substr(at, open - at);
    result += std::string_view(quoted).substr(1, quoted.size() - 2);
    at = close + 1;
  }
}

namespace {

// The session scenarios of this build: beside the binary in a release archive (bin/../scenarios/session), or in the
// checkout a build tree belongs to (build/<preset>/bin/../../../scenarios/session). The binary's real path is used,
// since `impulsor setup` links it onto PATH.
auto session_scenarios(environment const& env) -> std::optional<std::filesystem::path> {
  auto const self = env.executable_ ? env.executable_() : std::nullopt;
  if (!self) {
    return std::nullopt;
  }
  auto       error = std::error_code{};
  auto const real  = std::filesystem::canonical(*self, error);
  if (error) {
    return std::nullopt;
  }
  auto const bin = real.parent_path();
  for (auto const& candidate : {bin / ".." / "scenarios" / "session", bin / ".." / ".." / ".." / "scenarios" / "session"}) {
    if (std::filesystem::is_regular_file(candidate / "launch.lua", error)) {
      return std::filesystem::canonical(candidate, error);
    }
  }
  return std::nullopt;
}

} // namespace

auto data_folder(std::filesystem::path const& data_home) -> std::filesystem::path {
  auto       error   = std::error_code{};
  auto const current = data_home / "impulsor";
  auto const earlier = data_home / "planar-impulsor";
  // Before the rename to impulsor (2026-12-05) the folder was planar-impulsor; keep using one that exists.
  if (!std::filesystem::exists(current, error) && std::filesystem::is_directory(earlier, error)) {
    return earlier;
  }
  return current;
}

auto make_application(environment env) -> std::expected<cli::application, std::string> {
  auto app    = cli::application("impulsor", "Scripted, timed live chats with coding agents, recorded as evidence");
  auto shared = std::make_shared<environment>(std::move(env));
  // Keep an omitted --database distinguishable from an explicit path for local runs.
  if (auto added = app.add_global({.name_ = std::string(database_option), .help_ = "the engine's database file"}); !added) {
    return std::unexpected(added.error());
  }
  for (auto added : {
           app.add(cli::command{
               .path_    = {"version"},
               .help_    = "print the versions this binary was built from",
               .options_ = {{.name_ = "json", .help_ = "print one JSON object, with the capabilities", .flag_ = true}},
               .handler_ =
                   [shared](cli::arguments const& args, cli::streams& io) {
                     auto const engine = centurion::engine::version::to_string(centurion::engine::version::current);
                     if (args.flag("json")) {
                       auto value            = glz::generic{};
                       value["impulsor"]     = std::string(version());
                       value["engine"]       = std::string(engine);
                       value["scenarios"]    = std::string(scenario_engine_version);
                       value["capabilities"] = std::vector<std::string>{capabilities.begin(), capabilities.end()};
                       if (auto const found = session_scenarios(*shared)) {
                         value["session_scenarios"] = found->string();
                       }
                       io.out_ << glz::write_json(value).value_or("{}") << '\n';
                       return 0;
                     }
                     io.out_ << std::format("impulsor {}\n", version());
                     io.out_ << std::format("centurion-engine {}\n", engine);
                     io.out_ << std::format("scenarios {}\n", scenario_engine_version);
                     io.out_ << std::format("codex checked {}\n", host::codex::version_checked);
                     auto line = std::string{"capabilities"};
                     for (auto const name : capabilities) {
                       line += std::format(" {}", name);
                     }
                     io.out_ << line << '\n';
                     return 0;
                   }}),
           app.add(cli::command{
               .path_ = {"run"},
               .help_ =
                   "run a scenario; exits 0 completed, 2 driver_error, 3 needs_session, 4 blocked, 5 crash, 6 nondeterministic",
               .positionals_ = {{.name_ = "scenario", .help_ = "the scenario's Lua file"}},
               .options_     = {{.name_ = "config", .help_ = "its configuration (default: config.json beside it)"},
                                {.name_ = "set", .help_ = "values for ${NAME} in the configuration: NAME=VALUE,NAME=VALUE"},
                                {.name_ = "name", .help_ = "the scenario's name (default: folder/stem, such as t071/a)"},
                                {.name_ = "backend", .help_ = "terminal backend: herdr (default) or local"},
                                {.name_ = "attempts", .help_ = "activity attempts the run may make", .default_ = "1000"},
                                {.name_ = "deadline-minutes", .help_ = "how long the run may take", .default_ = "360"}},
               .handler_ = [shared](cli::arguments const& args, cli::streams& io) { return run_command(*shared, args, io); }}),
           app.add(cli::command{
               .path_ = {"campaign"},
               .help_ = "run a campaign folder's runs in order (campaign.json), stopping at the first that doesn't complete; "
                        "--teardown runs its teardown",
               .positionals_ = {{.name_ = "folder", .help_ = "the folder holding campaign.json, config.json and the scenarios"}},
               .options_     = {{.name_ = "set", .help_ = "values for ${NAME} in the configuration: NAME=VALUE,NAME=VALUE"},
                                {.name_ = "backend", .help_ = "campaigns use the herdr terminal backend"},
                                {.name_ = "from", .help_ = "start at this run, such as b, skipping the earlier ones"},
                                {.name_ = "teardown", .help_ = "run only the teardown", .flag_ = true},
                                {.name_ = "attempts", .help_ = "activity attempts each run may make", .default_ = "1000"},
                                {.name_ = "deadline-minutes", .help_ = "how long each run may take", .default_ = "360"}},
               .handler_     = [shared](cli::arguments const& args,
                                        cli::streams&         io) { return campaign_command(*shared, args, io); }}),
           app.add(cli::command{
               .path_    = {"doctor"},
               .help_    = "check the engine, impulsor's tables, the terminal backend, the host's sessions and the processes "
                           "left in the runs' fixtures",
               .options_ = {{.name_ = "fixture", .help_ = "more folders to look in for leftover processes: DIR,DIR"},
                            {.name_ = "backend", .help_ = "terminal backend: herdr (default) or local"}},
               .handler_ = [shared](cli::arguments const& args, cli::streams& io) { return doctor_command(*shared, args, io); }}),
           app.add(
               cli::command{.path_    = {"claude-hook"},
                            .help_    = "(run by Claude Code) append the hook event on stdin to a spool; prints nothing, exits 0",
                            .options_ = {{.name_ = "spool", .help_ = "the run's spool file", .default_ = "spool.jsonl"}},
                            .handler_ = [shared](cli::arguments const& args,
                                                 cli::streams&         io) { return claude_hook_command(*shared, args, io); }}),
           app.add(cli::command{
               .path_    = {"claude-settings"},
               .help_    = "print a test-only Claude Code settings file whose hooks append to a spool",
               .options_ = {{.name_ = "spool", .help_ = "the run's spool file", .default_ = "spool.jsonl"},
                            {.name_ = "impulsor", .help_ = "the impulsor binary the hooks run", .default_ = "impulsor"}},
               .handler_ = [](cli::arguments const& args, cli::streams& io) { return claude_settings_command(args, io); }}),
           app.add(cli::command{
               .path_        = {"view"},
               .help_        = "show runs, or one run's lanes, live (q quits); --once prints one screen",
               .positionals_ = {{.name_ = "run", .help_ = "a run to open", .required_ = false}},
               .options_     = {{.name_ = "once", .help_ = "print one screen and exit", .flag_ = true},
                                {.name_ = "width", .help_ = "columns, with --once", .default_ = "120"},
                                {.name_ = "height", .help_ = "rows, with --once", .default_ = "40"}},
               .handler_ = [shared](cli::arguments const& args, cli::streams& io) { return view_command(*shared, args, io); }}),
           app.add(cli::command{
               .path_    = {"setup"},
               .help_    = "link impulsor onto PATH and create its data folder",
               .handler_ = [shared](cli::arguments const&, cli::streams& io) { return setup_command(*shared, io); }}),
           app.add(
               cli::command{.path_        = {"grade"},
                            .help_        = "grade an export from the file alone (R14); exits 0 when it reproduces the outcome",
                            .positionals_ = {{.name_ = "export", .help_ = "the export's JSONL file"}},
                            .options_     = {{.name_ = "verbose", .help_ = "list every check, not only failures", .flag_ = true}},
                            .handler_ = [](cli::arguments const& args, cli::streams& io) { return grade_command(args, io); }}),
           app.add(cli::command{
               .path_        = {"note"},
               .help_        = "add an operator's note to a run; notes never reach the run (R15)",
               .positionals_ = {{.name_ = "run", .help_ = "the run"}, {.name_ = "text", .help_ = "the note"}},
               .options_     = {{.name_ = "ref", .help_ = "the seq of the event it is about"},
                                {.name_ = "author", .help_ = "operator or human", .default_ = "operator"}},
               .handler_ = [shared](cli::arguments const& args, cli::streams& io) { return note_command(*shared, args, io); }}),
           app.add(cli::command{
               .path_        = {"export"},
               .help_        = "write a run's evidence for graders as JSONL (architecture 3.6)",
               .positionals_ = {{.name_ = "run", .help_ = "the run"}},
               .options_     = {{.name_ = "out", .help_ = "the file to write (default: standard output)"}},
               .handler_ = [shared](cli::arguments const& args, cli::streams& io) { return export_command(*shared, args, io); }}),
           app.add(cli::command{.path_ = {"release"},
                                .help_ = "release a campaign: unlock its fixtures and unregister its chats (panes stay open)",
                                .positionals_ = {{.name_ = "campaign", .help_ = "the campaign"}},
                                .handler_ = [shared](cli::arguments const& args,
                                                     cli::streams&         io) { return release_command(*shared, args, io); }}),
       }) {
    if (!added) {
      return std::unexpected(added.error());
    }
  }
  return app;
}

} // namespace impulsor::cmd::impulsor
/// @endcond
