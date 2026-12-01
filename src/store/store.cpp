/**
 * @file
 * @brief Implements planar-impulsor's migration series and its tables over the engine's SQLite layer.
 * @see impulsor.store
 */
module;

#include <sqlite3.h>

module impulsor.store;

import centurion.engine.store;
import std;

/// @cond internal
namespace impulsor::store {
namespace {

namespace engine = centurion::engine::store;
namespace sql    = centurion::engine::store::sqlite;

using sql::from_milliseconds;
using sql::sqlite_error;
using sql::statement;
using sql::timestamp;
using sql::to_milliseconds;

constexpr auto core_up = std::string_view{R"sql(
CREATE TABLE impulsor_runs (
  run_id     TEXT PRIMARY KEY REFERENCES workflow_runs (id),
  campaign   TEXT NOT NULL,
  scenario   TEXT NOT NULL,
  started_at INTEGER NOT NULL,
  outcome    TEXT CHECK (outcome IN ('completed', 'driver_error', 'needs_session', 'blocked', 'crash', 'nondeterministic')),
  ended_at   INTEGER
);
CREATE INDEX impulsor_runs_latest ON impulsor_runs (campaign, scenario, started_at);

CREATE TABLE impulsor_chats (
  run_id       TEXT NOT NULL REFERENCES impulsor_runs (run_id),
  chat         TEXT NOT NULL,
  workspace_id TEXT NOT NULL,
  pane_id      TEXT NOT NULL,
  pid          INTEGER,
  thread_id    TEXT,
  launched_at  INTEGER NOT NULL,
  released_at  INTEGER,
  PRIMARY KEY (run_id, chat)
);

CREATE TABLE impulsor_fixture_locks (
  fixture   TEXT PRIMARY KEY,
  campaign  TEXT NOT NULL,
  locked_at INTEGER NOT NULL
);

CREATE TABLE impulsor_notes (
  id         INTEGER PRIMARY KEY AUTOINCREMENT,
  run_id     TEXT NOT NULL REFERENCES impulsor_runs (run_id),
  ref_seq    INTEGER,
  author     TEXT NOT NULL CHECK (author IN ('operator', 'human', 'self-report')),
  text       TEXT NOT NULL,
  created_at INTEGER NOT NULL
);
)sql"};

constexpr auto core_down = std::string_view{R"sql(
DROP TABLE impulsor_notes;
DROP TABLE impulsor_fixture_locks;
DROP TABLE impulsor_chats;
DROP INDEX impulsor_runs_latest;
DROP TABLE impulsor_runs;
)sql"};

// 0002: each run's fixture, kept after its campaign's locks go, so `impulsor doctor` can look for processes left in
// the fixtures this database has used. Runs recorded before it have none.
constexpr auto run_fixture_up = std::string_view{R"sql(
ALTER TABLE impulsor_runs ADD COLUMN fixture TEXT;
)sql"};

constexpr auto run_fixture_down = std::string_view{R"sql(
ALTER TABLE impulsor_runs DROP COLUMN fixture;
)sql"};

constexpr auto outcome_names = std::array{std::pair{outcome::completed, std::string_view{"completed"}},
                                          std::pair{outcome::driver_error, std::string_view{"driver_error"}},
                                          std::pair{outcome::needs_session, std::string_view{"needs_session"}},
                                          std::pair{outcome::blocked, std::string_view{"blocked"}},
                                          std::pair{outcome::crash, std::string_view{"crash"}},
                                          std::pair{outcome::nondeterministic, std::string_view{"nondeterministic"}}};

// Binds each value in order from parameter 1: text, integers, or null.
using parameter = std::variant<std::string_view, std::int64_t, std::nullptr_t>;

auto bind_all(sqlite3* connection, statement const& prepared, std::initializer_list<parameter> values)
    -> std::expected<void, error> {
  auto index = 1;
  for (auto const& value : values) {
    auto const status = std::visit(
        [&]<class T>(T const& held) -> int {
          if constexpr (std::same_as<T, std::string_view>) {
            return sqlite3_bind_text(prepared.get(), index, held.data(), static_cast<int>(held.size()), SQLITE_TRANSIENT);
          } else if constexpr (std::same_as<T, std::int64_t>) {
            return sqlite3_bind_int64(prepared.get(), index, held);
          } else {
            return sqlite3_bind_null(prepared.get(), index);
          }
        },
        value);
    if (status != SQLITE_OK) {
      return std::unexpected(sqlite_error(connection, "bind a impulsor value"));
    }
    ++index;
  }
  return {};
}

auto step_done(sqlite3* connection, statement const& prepared, std::string_view context) -> std::expected<void, error> {
  if (sqlite3_step(prepared.get()) != SQLITE_DONE) {
    return std::unexpected(sql::constraint_error(connection, context));
  }
  return {};
}

auto text_column(sqlite3_stmt* row, int column) -> std::string {
  return sql::optional_text(row, column).value_or(std::string{});
}

auto optional_integer(sqlite3_stmt* row, int column) -> std::optional<std::int64_t> {
  return sqlite3_column_type(row, column) == SQLITE_NULL ? std::nullopt : std::optional{sqlite3_column_int64(row, column)};
}

auto optional_time(sqlite3_stmt* row, int column) -> std::optional<timestamp> {
  auto const value = optional_integer(row, column);
  return value ? std::optional{from_milliseconds(*value)} : std::nullopt;
}

auto read_run(sqlite3_stmt* row) -> run_record {
  auto const named = sql::optional_text(row, 4);
  return run_record{.run_id_     = text_column(row, 0),
                    .campaign_   = text_column(row, 1),
                    .scenario_   = text_column(row, 2),
                    .started_at_ = from_milliseconds(sqlite3_column_int64(row, 3)),
                    .outcome_    = named ? parse_outcome(*named) : std::nullopt,
                    .ended_at_   = optional_time(row, 5),
                    .fixture_    = text_column(row, 6)};
}

auto read_chat(sqlite3_stmt* row) -> chat_binding {
  return chat_binding{.run_id_       = text_column(row, 0),
                      .chat_         = text_column(row, 1),
                      .workspace_id_ = text_column(row, 2),
                      .pane_id_      = text_column(row, 3),
                      .pid_          = optional_integer(row, 4),
                      .thread_id_    = sql::optional_text(row, 5),
                      .launched_at_  = from_milliseconds(sqlite3_column_int64(row, 6)),
                      .released_at_  = optional_time(row, 7)};
}

constexpr auto run_columns  = std::string_view{"run_id, campaign, scenario, started_at, outcome, ended_at, fixture"};
constexpr auto chat_columns = std::string_view{"run_id, chat, workspace_id, pane_id, pid, thread_id, launched_at, released_at"};

} // namespace

auto to_string(outcome value) noexcept -> std::string_view {
  for (auto const& [known, name] : outcome_names) {
    if (known == value) {
      return name;
    }
  }
  return "crash";
}

auto parse_outcome(std::string_view text) -> std::optional<outcome> {
  for (auto const& [known, name] : outcome_names) {
    if (name == text) {
      return known;
    }
  }
  return std::nullopt;
}

auto exit_code(outcome value) noexcept -> int {
  switch (value) {
  case outcome::completed:
    return 0;
  case outcome::driver_error:
    return 2;
  case outcome::needs_session:
    return 3;
  case outcome::blocked:
    return 4;
  case outcome::crash:
    return 5;
  case outcome::nondeterministic:
    return 6;
  }
  return 5;
}

tables::tables(engine::database opened) : _database(std::move(opened)) {
}

auto tables::open(std::filesystem::path const& path) -> std::expected<tables, error> {
  auto opened = engine::database::open(engine::options{.path_ = path});
  if (!opened) {
    return std::unexpected(std::move(opened.error()));
  }
  // Impulsor's tables reference engine runs, so the engine's schema comes first; migrating it is idempotent.
  if (auto migrated = engine::migrate(*opened); !migrated) {
    return std::unexpected(std::move(migrated.error()));
  }
  auto const files  = std::array{sql::migration_file{.name_ = "0001_prompter_core.up.sql", .sql_ = core_up},
                                 sql::migration_file{.name_ = "0001_prompter_core.down.sql", .sql_ = core_down},
                                 sql::migration_file{.name_ = "0002_run_fixture.up.sql", .sql_ = run_fixture_up},
                                 sql::migration_file{.name_ = "0002_run_fixture.down.sql", .sql_ = run_fixture_down}};
  auto       series = engine::migrator::from_files(files, "planar-impulsor:migrations", std::string(migrations_table));
  if (!series) {
    return std::unexpected(std::move(series.error()));
  }
  if (auto applied = series->run(*opened); !applied) {
    return std::unexpected(std::move(applied.error()));
  }
  return tables(std::move(*opened));
}

auto tables::record_start(run_record const& record) -> std::expected<void, error> {
  auto*     connection = _database.native_handle();
  statement insert;
  if (auto ready = insert.prepare(connection, "INSERT INTO impulsor_runs (run_id, campaign, scenario, started_at, fixture) "
                                              "VALUES (?1, ?2, ?3, ?4, NULLIF(?5, ''))");
      !ready) {
    return std::unexpected(std::move(ready.error()));
  }
  if (auto bound =
          bind_all(connection, insert,
                   {record.run_id_, record.campaign_, record.scenario_, to_milliseconds(record.started_at_), record.fixture_});
      !bound) {
    return bound;
  }
  return step_done(connection, insert, "record a impulsor run");
}

auto tables::record_end(std::string_view run_id, outcome how, timestamp at) -> std::expected<void, error> {
  auto*     connection = _database.native_handle();
  statement update;
  if (auto ready = update.prepare(connection, "UPDATE impulsor_runs SET outcome = ?1, ended_at = ?2 WHERE run_id = ?3"); !ready) {
    return std::unexpected(std::move(ready.error()));
  }
  if (auto bound = bind_all(connection, update, {to_string(how), to_milliseconds(at), run_id}); !bound) {
    return bound;
  }
  return step_done(connection, update, "record a impulsor run's outcome");
}

auto tables::latest_run(std::string_view campaign, std::string_view scenario, std::string_view excluding) const
    -> std::expected<std::optional<run_record>, error> {
  auto*     connection = _database.native_handle();
  statement query;
  if (auto ready = query.prepare(
          connection, std::format("SELECT {} FROM impulsor_runs WHERE campaign = ?1 AND scenario = ?2 AND run_id <> ?3 "
                                  "ORDER BY started_at DESC, run_id DESC LIMIT 1",
                                  run_columns));
      !ready) {
    return std::unexpected(std::move(ready.error()));
  }
  if (auto bound = bind_all(connection, query, {campaign, scenario, excluding}); !bound) {
    return std::unexpected(std::move(bound.error()));
  }
  auto const status = sqlite3_step(query.get());
  if (status == SQLITE_DONE) {
    return std::optional<run_record>{};
  }
  if (status != SQLITE_ROW) {
    return std::unexpected(sqlite_error(connection, "read the latest impulsor run"));
  }
  return std::optional{read_run(query.get())};
}

auto tables::run(std::string_view run_id) const -> std::expected<std::optional<run_record>, error> {
  auto*     connection = _database.native_handle();
  statement query;
  if (auto ready = query.prepare(connection, std::format("SELECT {} FROM impulsor_runs WHERE run_id = ?1", run_columns));
      !ready) {
    return std::unexpected(std::move(ready.error()));
  }
  if (auto bound = bind_all(connection, query, {run_id}); !bound) {
    return std::unexpected(std::move(bound.error()));
  }
  auto const status = sqlite3_step(query.get());
  if (status == SQLITE_DONE) {
    return std::optional<run_record>{};
  }
  if (status != SQLITE_ROW) {
    return std::unexpected(sqlite_error(connection, "read a impulsor run"));
  }
  return std::optional{read_run(query.get())};
}

auto tables::runs(std::size_t limit) const -> std::expected<std::vector<run_record>, error> {
  auto*     connection = _database.native_handle();
  statement query;
  if (auto ready = query.prepare(
          connection, std::format("SELECT {} FROM impulsor_runs ORDER BY started_at DESC, run_id DESC LIMIT ?1", run_columns));
      !ready) {
    return std::unexpected(std::move(ready.error()));
  }
  if (auto bound = bind_all(connection, query, {static_cast<std::int64_t>(limit)}); !bound) {
    return std::unexpected(std::move(bound.error()));
  }
  auto result = std::vector<run_record>{};
  while (true) {
    auto const status = sqlite3_step(query.get());
    if (status == SQLITE_DONE) {
      return result;
    }
    if (status != SQLITE_ROW) {
      return std::unexpected(sqlite_error(connection, "list impulsor runs"));
    }
    result.push_back(read_run(query.get()));
  }
}

auto tables::campaign_runs(std::string_view campaign) const -> std::expected<std::vector<run_record>, error> {
  auto*     connection = _database.native_handle();
  statement query;
  if (auto ready = query.prepare(
          connection, std::format("SELECT {} FROM impulsor_runs WHERE campaign = ?1 ORDER BY started_at, run_id", run_columns));
      !ready) {
    return std::unexpected(std::move(ready.error()));
  }
  if (auto bound = bind_all(connection, query, {campaign}); !bound) {
    return std::unexpected(std::move(bound.error()));
  }
  auto result = std::vector<run_record>{};
  while (true) {
    auto const status = sqlite3_step(query.get());
    if (status == SQLITE_DONE) {
      return result;
    }
    if (status != SQLITE_ROW) {
      return std::unexpected(sqlite_error(connection, "list a campaign's runs"));
    }
    result.push_back(read_run(query.get()));
  }
}

auto tables::bind_chat(chat_binding const& binding) -> std::expected<void, error> {
  auto*     connection = _database.native_handle();
  statement insert;
  if (auto ready = insert.prepare(
          connection, std::format("INSERT INTO impulsor_chats ({}) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, NULL)", chat_columns));
      !ready) {
    return std::unexpected(std::move(ready.error()));
  }
  auto const pid    = binding.pid_ ? parameter{*binding.pid_} : parameter{nullptr};
  auto const thread = binding.thread_id_ ? parameter{std::string_view(*binding.thread_id_)} : parameter{nullptr};
  if (auto bound = bind_all(connection, insert,
                            {binding.run_id_, binding.chat_, binding.workspace_id_, binding.pane_id_, pid, thread,
                             to_milliseconds(binding.launched_at_)});
      !bound) {
    return bound;
  }
  return step_done(connection, insert, "bind a chat");
}

auto tables::chats(std::string_view run_id) const -> std::expected<std::vector<chat_binding>, error> {
  auto*     connection = _database.native_handle();
  statement query;
  if (auto ready = query.prepare(
          connection, std::format("SELECT {} FROM impulsor_chats WHERE run_id = ?1 ORDER BY launched_at, chat", chat_columns));
      !ready) {
    return std::unexpected(std::move(ready.error()));
  }
  if (auto bound = bind_all(connection, query, {run_id}); !bound) {
    return std::unexpected(std::move(bound.error()));
  }
  auto result = std::vector<chat_binding>{};
  while (true) {
    auto const status = sqlite3_step(query.get());
    if (status == SQLITE_DONE) {
      return result;
    }
    if (status != SQLITE_ROW) {
      return std::unexpected(sqlite_error(connection, "read a run's chats"));
    }
    result.push_back(read_chat(query.get()));
  }
}

auto tables::registered_chats() const -> std::expected<std::vector<chat_binding>, error> {
  auto*     connection = _database.native_handle();
  statement query;
  if (auto ready = query.prepare(
          connection, std::format("SELECT {} FROM impulsor_chats WHERE released_at IS NULL ORDER BY launched_at, run_id, chat",
                                  chat_columns));
      !ready) {
    return std::unexpected(std::move(ready.error()));
  }
  auto result = std::vector<chat_binding>{};
  while (true) {
    auto const status = sqlite3_step(query.get());
    if (status == SQLITE_DONE) {
      return result;
    }
    if (status != SQLITE_ROW) {
      return std::unexpected(sqlite_error(connection, "read the registered chats"));
    }
    result.push_back(read_chat(query.get()));
  }
}

auto tables::fixtures() const -> std::expected<std::vector<std::string>, error> {
  auto*     connection = _database.native_handle();
  statement query;
  if (auto ready = query.prepare(connection, "SELECT fixture FROM impulsor_runs WHERE fixture IS NOT NULL GROUP BY fixture "
                                             "ORDER BY max(started_at) DESC, fixture");
      !ready) {
    return std::unexpected(std::move(ready.error()));
  }
  auto result = std::vector<std::string>{};
  while (true) {
    auto const status = sqlite3_step(query.get());
    if (status == SQLITE_DONE) {
      return result;
    }
    if (status != SQLITE_ROW) {
      return std::unexpected(sqlite_error(connection, "read the runs' fixtures"));
    }
    result.push_back(text_column(query.get(), 0));
  }
}

auto tables::lock_fixture(std::string_view fixture, std::string_view campaign, timestamp at)
    -> std::expected<std::optional<std::string>, error> {
  auto*     connection = _database.native_handle();
  statement insert;
  if (auto ready =
          insert.prepare(connection, "INSERT INTO impulsor_fixture_locks (fixture, campaign, locked_at) VALUES (?1, ?2, ?3) "
                                     "ON CONFLICT (fixture) DO NOTHING");
      !ready) {
    return std::unexpected(std::move(ready.error()));
  }
  if (auto bound = bind_all(connection, insert, {fixture, campaign, to_milliseconds(at)}); !bound) {
    return std::unexpected(std::move(bound.error()));
  }
  if (auto inserted = step_done(connection, insert, "lock a fixture"); !inserted) {
    return std::unexpected(std::move(inserted.error()));
  }
  statement holder;
  if (auto ready = holder.prepare(connection, "SELECT campaign FROM impulsor_fixture_locks WHERE fixture = ?1"); !ready) {
    return std::unexpected(std::move(ready.error()));
  }
  if (auto bound = bind_all(connection, holder, {fixture}); !bound) {
    return std::unexpected(std::move(bound.error()));
  }
  if (sqlite3_step(holder.get()) != SQLITE_ROW) {
    return std::unexpected(sqlite_error(connection, "read a fixture lock"));
  }
  auto const held_by = text_column(holder.get(), 0);
  return held_by == campaign ? std::optional<std::string>{} : std::optional{held_by};
}

auto tables::release_campaign(std::string_view campaign, timestamp at) -> std::expected<std::size_t, error> {
  auto* connection  = _database.native_handle();
  auto  transaction = sql::writer_transaction(connection);
  if (auto begun = transaction.begin("release a campaign"); !begun) {
    return std::unexpected(std::move(begun.error()));
  }
  statement release;
  if (auto ready =
          release.prepare(connection, "UPDATE impulsor_chats SET released_at = ?1 WHERE released_at IS NULL AND run_id IN "
                                      "(SELECT run_id FROM impulsor_runs WHERE campaign = ?2)");
      !ready) {
    return std::unexpected(std::move(ready.error()));
  }
  if (auto bound = bind_all(connection, release, {to_milliseconds(at), campaign}); !bound) {
    return std::unexpected(std::move(bound.error()));
  }
  if (auto done = step_done(connection, release, "release a campaign's chats"); !done) {
    return std::unexpected(std::move(done.error()));
  }
  auto const released = static_cast<std::size_t>(sqlite3_changes(connection));
  statement  unlock;
  if (auto ready = unlock.prepare(connection, "DELETE FROM impulsor_fixture_locks WHERE campaign = ?1"); !ready) {
    return std::unexpected(std::move(ready.error()));
  }
  if (auto bound = bind_all(connection, unlock, {campaign}); !bound) {
    return std::unexpected(std::move(bound.error()));
  }
  if (auto done = step_done(connection, unlock, "unlock a campaign's fixtures"); !done) {
    return std::unexpected(std::move(done.error()));
  }
  if (auto committed = transaction.commit("release a campaign"); !committed) {
    return std::unexpected(std::move(committed.error()));
  }
  return released;
}

auto tables::add_note(note const& added) -> std::expected<std::int64_t, error> {
  auto*     connection = _database.native_handle();
  statement insert;
  if (auto ready = insert.prepare(
          connection, "INSERT INTO impulsor_notes (run_id, ref_seq, author, text, created_at) VALUES (?1, ?2, ?3, ?4, ?5)");
      !ready) {
    return std::unexpected(std::move(ready.error()));
  }
  auto const ref = added.ref_seq_ ? parameter{*added.ref_seq_} : parameter{nullptr};
  if (auto bound =
          bind_all(connection, insert, {added.run_id_, ref, added.author_, added.text_, to_milliseconds(added.created_at_)});
      !bound) {
    return std::unexpected(std::move(bound.error()));
  }
  if (auto done = step_done(connection, insert, "add a note"); !done) {
    return std::unexpected(std::move(done.error()));
  }
  return sqlite3_last_insert_rowid(connection);
}

auto tables::notes(std::string_view run_id) const -> std::expected<std::vector<note>, error> {
  auto*     connection = _database.native_handle();
  statement query;
  if (auto ready = query.prepare(
          connection, "SELECT id, run_id, ref_seq, author, text, created_at FROM impulsor_notes WHERE run_id = ?1 ORDER BY id");
      !ready) {
    return std::unexpected(std::move(ready.error()));
  }
  if (auto bound = bind_all(connection, query, {run_id}); !bound) {
    return std::unexpected(std::move(bound.error()));
  }
  auto result = std::vector<note>{};
  while (true) {
    auto const status = sqlite3_step(query.get());
    if (status == SQLITE_DONE) {
      return result;
    }
    if (status != SQLITE_ROW) {
      return std::unexpected(sqlite_error(connection, "read a run's notes"));
    }
    result.push_back(note{.id_         = sqlite3_column_int64(query.get(), 0),
                          .run_id_     = text_column(query.get(), 1),
                          .ref_seq_    = optional_integer(query.get(), 2),
                          .author_     = text_column(query.get(), 3),
                          .text_       = text_column(query.get(), 4),
                          .created_at_ = from_milliseconds(sqlite3_column_int64(query.get(), 5))});
  }
}

} // namespace impulsor::store
/// @endcond
