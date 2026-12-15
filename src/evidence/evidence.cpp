/**
 * @file
 * @brief Implements the grader's export: the header, then each engine event and note in the envelope of docs/cli.md.
 * @see impulsor.evidence
 */
module;

#include <glaze/json.hpp>

module impulsor.evidence;

import centurion.engine.store;
import centurion.engine.version;
import impulsor.store;
import std;

/// @cond internal
namespace impulsor::evidence {
namespace {

namespace engine = centurion::engine::store;

auto quote(std::string_view text) -> std::string {
  return glz::write_json(std::string(text)).value_or(std::string{R"("")"});
}

auto quote_or_null(std::optional<std::string> const& text) -> std::string {
  return text ? quote(*text) : std::string{"null"};
}

auto iso(engine::timestamp at) -> std::string {
  return std::format("{:%Y-%m-%dT%H:%M:%S}Z", at);
}

auto parse(std::string_view text) -> glz::generic {
  auto value = glz::generic{};
  if (glz::read_json(value, text)) {
    return glz::generic{};
  }
  return value;
}

auto member(glz::generic const& value, std::string_view name) -> glz::generic const* {
  if (!value.is_object()) {
    return nullptr;
  }
  auto const& members = value.get_object();
  auto const  found   = members.find(name);
  return found == members.end() ? nullptr : &found->second;
}

auto text_of(glz::generic const& value, std::string_view name) -> std::optional<std::string> {
  auto const* found = member(value, name);
  return found != nullptr && found->is_string() ? std::optional{found->get_string()} : std::nullopt;
}

// Each impulsor activity's author and kind in the export (docs/cli.md): who observed what. `host` is the run's host,
// `host:codex` or `host:claude`. `backend` is the terminal backend named by the launch.
struct shape {
  std::string_view author_;
  std::string_view kind_;
};

auto shape_of(std::string_view type) -> std::optional<shape> {
  static constexpr auto shapes = std::array{
      std::pair{std::string_view{"impulsor.launch@1"}, shape{"backend", "chat_launched"}},
      std::pair{std::string_view{"impulsor.send@1"}, shape{"backend", "sent"}},
      std::pair{std::string_view{"impulsor.await_turn@1"}, shape{"host", "turn_ended"}},
      std::pair{std::string_view{"impulsor.await_quiet@1"}, shape{"host", "quiet"}},
      std::pair{std::string_view{"impulsor.capture@1"}, shape{"backend", "captured"}},
      std::pair{std::string_view{"impulsor.precondition@1"}, shape{"scenario", "precondition"}},
      std::pair{std::string_view{"impulsor.decide@1"}, shape{"scenario", "decision"}},
      std::pair{std::string_view{"impulsor.stop@1"}, shape{"scenario", "stop"}},
  };
  for (auto const& [name, known] : shapes) {
    if (name == type) {
      return known;
    }
  }
  return std::nullopt;
}

// What the export needs to know about the run's chats, read from the history.
struct chats {
  std::map<std::string, std::string, std::less<>> pane_to_chat_;
  std::set<std::string, std::less<>>              ungraded_chats_;
  std::set<std::string, std::less<>>              excluded_threads_;
  std::optional<std::string>                      backend_json_;  // the first launch's backend record
  std::optional<std::string>                      identity_json_; // the first send's host identity
  std::string                                     host_{"codex"}; // the first launch's host: who observes the turns
  std::string                                     backend_{"herdr"};
};

auto json_of(glz::generic const* value) -> std::optional<std::string> {
  if (value == nullptr) {
    return std::nullopt;
  }
  return glz::write_json(*value).value_or(std::string{"null"});
}

auto collect(std::vector<engine::activity> const& run_activities) -> chats {
  auto found = chats{};
  for (auto const& activity : run_activities) {
    if (!activity.result_json_) {
      continue;
    }
    auto const result = parse(*activity.result_json_);
    if (activity.activity_type_ == "impulsor.launch@1") {
      auto const label = text_of(result, "label").value_or("");
      if (auto const pane = text_of(result, "pane_id")) {
        found.pane_to_chat_.insert_or_assign(*pane, label);
      }
      auto const* grade = member(result, "grade");
      if (grade != nullptr && grade->is_boolean() && !grade->get_boolean()) {
        found.ungraded_chats_.insert(label);
        if (auto const thread = text_of(result, "thread_id")) {
          found.excluded_threads_.insert(*thread);
        }
      }
      if (!found.backend_json_) {
        auto const* backend = member(result, "backend");
        found.backend_json_ = json_of(backend);
        if (backend != nullptr) {
          found.backend_ = text_of(*backend, "name").value_or("herdr");
        }
        found.host_ =
            text_of(result, "host").or_else([&] { return text_of(parse(activity.input_json_), "agent"); }).value_or("codex");
      }
    } else if (activity.activity_type_ == "impulsor.send@1" && !found.identity_json_) {
      found.identity_json_ = json_of(member(result, "identity"));
    }
  }
  // A probe's descendants, as its turns saw them, are excluded with it.
  for (auto const& activity : run_activities) {
    if (activity.activity_type_ != "impulsor.await_turn@1" || !activity.result_json_) {
      continue;
    }
    auto const input = parse(activity.input_json_);
    auto const pane  = text_of(input, "pane_id").value_or("");
    auto const chat  = found.pane_to_chat_.find(pane);
    if (chat == found.pane_to_chat_.end() || !found.ungraded_chats_.contains(chat->second)) {
      continue;
    }
    auto const result = parse(*activity.result_json_);
    for (auto const* list : {member(result, "subagents"), member(result, "descendants")}) {
      if (list == nullptr || !list->is_array()) {
        continue;
      }
      for (auto const& entry : list->get_array()) {
        if (auto const thread = text_of(entry, "thread_id")) {
          found.excluded_threads_.insert(*thread);
        }
      }
    }
  }
  return found;
}

auto library_sha256(std::string_view source) -> std::optional<std::string> {
  constexpr auto mark = std::string_view{"library sha256 "};
  auto const     at   = source.find(mark);
  if (at == std::string_view::npos || at + mark.size() + 64 > source.size()) {
    return std::nullopt;
  }
  return std::string(source.substr(at + mark.size(), 64));
}

auto line(std::string_view seq, engine::timestamp at, std::string_view run_id, std::optional<std::string> const& chat,
          std::string_view author, std::string_view kind, std::optional<std::string> const& step, std::string_view refs,
          std::string_view data, bool excluded) -> std::string {
  return std::format(R"({{"seq":{},"t":{},"run":{},"chat":{},"author":{},"kind":{},"step":{},"refs":[{}],"data":{}{}}})", seq,
                     quote(iso(at)), quote(run_id), quote_or_null(chat), quote(author), quote(kind), quote_or_null(step), refs,
                     data, excluded ? R"(,"excluded":true)" : "");
}

} // namespace

auto export_run(engine::workflow_repository const& workflows, engine::activity_repository const& activities,
                store::tables const& tables, std::string_view run_id) -> std::expected<std::vector<std::string>, std::string> {
  auto const run = workflows.run(run_id);
  if (!run) {
    return std::unexpected(std::string(run.error().message()));
  }
  if (!*run) {
    return std::unexpected(std::format("no run {}", run_id));
  }
  auto const definition = workflows.definition((**run).definition_id_);
  if (!definition || !*definition) {
    return std::unexpected(std::format("run {} has no readable definition", run_id));
  }
  auto const events = workflows.events(run_id);
  if (!events) {
    return std::unexpected(std::string(events.error().message()));
  }
  auto const record = tables.run(run_id);
  auto const notes  = tables.notes(run_id);
  if (!record || !notes) {
    return std::unexpected(std::string{"cannot read impulsor's records of the run"});
  }

  // Every activity the history names, once.
  auto run_activities = std::vector<engine::activity>{};
  auto seen           = std::set<std::string, std::less<>>{};
  for (auto const& event : *events) {
    if (event.activity_id_ && seen.insert(*event.activity_id_).second) {
      auto const found = activities.find(*event.activity_id_);
      if (found && *found) {
        run_activities.push_back(**found);
      }
    }
  }
  auto const by_id = [&run_activities](std::string_view id) -> engine::activity const* {
    auto const found = std::ranges::find(run_activities, id, &engine::activity::id_);
    return found == run_activities.end() ? nullptr : &*found;
  };
  auto const known = collect(run_activities);

  auto lines = std::vector<std::string>{};
  {
    auto const& def      = **definition;
    auto        excluded = std::string{};
    for (auto const& thread : known.excluded_threads_) {
      excluded += excluded.empty() ? "" : ",";
      excluded += quote(thread);
    }
    auto const outcome =
        *record && (**record).outcome_ ? std::optional{std::string(store::to_string(*(**record).outcome_))} : std::nullopt;
    lines.push_back(
        std::format(R"({{"kind":"header","format":{},"run":{},"scenario":{},"campaign":{},"outcome":{},"failure":{},)"
                    R"("definition":{{"name":{},"version":{},"source_sha256":{},"engine_version":{}}},"library_sha256":{},)"
                    R"("engine":{},"activity_contract_version":1,"host":{{"kind":{},"identity":{}}},"backend":{},)"
                    R"("send_method":{},"excluded_threads":[{}]}})",
                    format_version, quote(run_id), quote_or_null(*record ? std::optional{(**record).scenario_} : std::nullopt),
                    quote_or_null(*record ? std::optional{(**record).campaign_} : std::nullopt), quote_or_null(outcome),
                    (**run).error_json_.value_or("null"), quote(def.name_), def.version_, quote(def.source_sha256_),
                    quote(def.engine_version_), quote_or_null(library_sha256(def.source_)),
                    quote(centurion::engine::version::to_string(centurion::engine::version::current)), quote(known.host_),
                    known.identity_json_.value_or("null"), known.backend_json_.value_or("null"), quote(send_method), excluded));
  }

  auto scheduled_at = std::map<std::string, std::uint64_t, std::less<>>{};
  for (auto const& event : *events) {
    auto const  seq      = std::to_string(event.sequence_);
    auto const* activity = event.activity_id_ ? by_id(*event.activity_id_) : nullptr;
    auto const  shaped   = activity != nullptr ? shape_of(activity->activity_type_) : std::nullopt;
    auto        chat     = std::optional<std::string>{};
    if (activity != nullptr) {
      auto const input = parse(activity->input_json_);
      if (auto const label = text_of(input, "label")) {
        chat = label;
      } else if (auto const pane = text_of(input, "pane_id")) {
        if (auto const found = known.pane_to_chat_.find(*pane); found != known.pane_to_chat_.end()) {
          chat = found->second;
        }
      }
    }
    auto const excluded = chat && known.ungraded_chats_.contains(*chat);
    if (event.event_type_ == "activity.scheduled" && event.activity_id_) {
      scheduled_at.insert_or_assign(*event.activity_id_, event.sequence_);
    }
    auto refs = std::string{};
    if (event.activity_id_ && event.event_type_ != "activity.scheduled") {
      if (auto const found = scheduled_at.find(*event.activity_id_); found != scheduled_at.end()) {
        refs = std::to_string(found->second);
      }
    }

    if (shaped && activity != nullptr && (event.event_type_ == "activity.completed" || event.event_type_ == "activity.failed")) {
      // The step's own record: what was asked and what came back, as the history holds them.
      auto const data   = std::format(R"({{"input":{},"result":{},"error":{}}})", activity->input_json_,
                                      activity->result_json_.value_or("null"), activity->error_json_.value_or("null"));
      auto       author = std::string(shaped->author_);
      if (shaped->author_ == "host") {
        author = "host:" + known.host_;
      } else if (shaped->author_ == "backend") {
        author = "backend:" + known.backend_;
      }
      lines.push_back(
          line(seq, event.created_at_, run_id, chat, author, shaped->kind_, event.command_key_, refs, data, excluded));
      continue;
    }
    lines.push_back(line(seq, event.created_at_, run_id, chat, "engine", event.event_type_, event.command_key_, refs,
                         event.payload_json_.empty() ? "null" : event.payload_json_, excluded));
  }

  for (auto const& added : *notes) {
    lines.push_back(line("null", added.created_at_, run_id, std::nullopt, added.author_, "note", std::nullopt,
                         added.ref_seq_ ? std::to_string(*added.ref_seq_) : "",
                         std::format(R"({{"id":{},"text":{}}})", added.id_, quote(added.text_)), false));
  }
  return lines;
}

} // namespace impulsor::evidence
/// @endcond
