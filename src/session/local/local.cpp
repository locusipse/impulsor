/// @file
/// @brief Implements the local host: sessions on pseudo-terminals, emulated by libghostty-vt, drained by one I/O thread (ADR 0009).
module;

#include <csignal>
#include <sys/types.h>
#include <unistd.h>

module impulsor.session.local;

import impulsor.host.machine;
import impulsor.session;
import impulsor.session.pty;
import impulsor.session.recording;
import impulsor.session.vt;
import std;

/// @cond internal
namespace impulsor::session::local {
namespace {

namespace machine = impulsor::host::machine;

using steady = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr std::size_t max_log          = 20000; // events kept per session
constexpr int         max_reads_a_turn = 64;    // chunks drained from one session before the others get their turn
constexpr auto        io_wait          = 5ms;   // how long the I/O thread sleeps when nothing happened
constexpr auto        stdout_exit_wait = 100ms; // a descendant can hold stdout open after the direct child exits
constexpr auto        reply_wait       = 20ms;  // how long the terminal's reply may wait for room in the program's input
constexpr auto        default_size     = size{.cols_ = 80, .rows_ = 24};

auto not_owned(std::string_view what, std::string_view id) -> error {
  return error{
      .kind_ = error_kind::not_owned, .code_ = {}, .message_ = std::format("{} {} was not started by this local host", what, id)};
}

auto rejected(std::string what) -> error {
  return error{.kind_ = error_kind::rejected, .code_ = {}, .message_ = std::move(what)};
}

auto name_of(machine::process const& entry) -> std::string {
  return entry.argv_.empty() ? std::string{} : std::filesystem::path(entry.argv_.front()).filename().string();
}

auto describe_exit(exit_status const& status) -> std::string {
  if (status.signal_) {
    return std::format("signal {}", *status.signal_);
  }
  return std::format("exit {}", status.code_.value_or(0));
}

// A prompt that held the end-of-paste marker could end its own paste early, so the marker is dropped from it.
auto without_paste_end(std::string_view text) -> std::string {
  auto out = std::string{text};
  for (auto at = out.find("\x1b[201~"); at != std::string::npos; at = out.find("\x1b[201~", at)) {
    out.erase(at, 6);
  }
  return out;
}

struct watching {
  std::string pattern_;
  bool        present_{};
};

struct captured_stream {
  std::size_t  limit_;
  std::string  bytes_;
  stdout_state state_{stdout_state::running};
  bool         taken_{};
};

// One session. `proc_lock` guards the child's state (try_wait, signal); `write_lock` keeps two writers' bytes from
// interleaving. The host mutex guards events, emulation and recording; pump_lock serializes the I/O thread and teardown
// so each session has only one PTY reader and one finalizer.
struct session_state {
  std::string id_;
  std::string group_id_;
  std::string tab_id_;

  pty::process proc_;
  vt::terminal term_;
  std::mutex   proc_lock_;
  std::mutex   write_lock_;
  std::mutex   pump_lock_;

  // Under impl::mutex.
  std::deque<event>                  log_;
  std::uint64_t                      next_seq_{1};
  steady::time_point                 last_output_{steady::now()};
  bool                               idle_pending_{};
  std::string                        last_text_;
  std::vector<watching>              watches_;
  bool                               ended_{};
  std::optional<exit_status>         exit_;
  size                               dimensions_;
  std::optional<recording::recorder> recorder_;
  steady::time_point                 recording_started_;
  bool                               recording_finished_{};
  std::optional<captured_stream>     captured_;

  // Under pump_lock.
  bool                              eof_{};
  bool                              stdout_closed_{};
  std::optional<steady::time_point> stdout_close_deadline_;
  std::string                       reply_buffer_;

  session_state(pty::process running, vt::terminal emulation, size initial, std::optional<recording::recorder> recording,
                steady::time_point started, std::optional<captured_stream> capture)
      : proc_(std::move(running)), term_(std::move(emulation)), dimensions_(initial), recorder_(std::move(recording)),
        recording_started_(started), captured_(std::move(capture)) {
  }
  session_state(session_state const&)                    = delete;
  auto operator=(session_state const&) -> session_state& = delete;
};

struct group_state {
  std::string              label_;
  std::vector<std::string> sessions_;
};

struct subscription {
  std::string session_id_;
  event_sink  sink_;
};

// Kills a session's whole tree of groups: the child's group and, when a job-control shell runs a job, the job's.
void kill_groups(session_state& s, int signal_number) {
  auto const lock = std::lock_guard{s.proc_lock_};
  auto       fg   = s.proc_.foreground_pgid();
  s.proc_.signal(signal_number);
  if (fg && *fg != s.proc_.pid() && *fg > 1 && !s.proc_.try_wait().value_or(std::nullopt).has_value()) {
    ::killpg(*fg, signal_number);
  }
}

} // namespace

struct local_host::impl {
  options settings_;

  std::mutex                                                         mutex_;
  std::condition_variable_any                                        wake_;
  std::map<std::string, std::shared_ptr<session_state>, std::less<>> sessions_;
  std::map<std::string, group_state, std::less<>>                    groups_;
  std::map<std::uint64_t, subscription>                              subscriptions_;
  std::deque<event>                                                  outbox_;
  std::uint64_t                                                      next_group_{1};
  std::uint64_t                                                      next_tab_{1};
  std::uint64_t                                                      next_session_{1};
  std::uint64_t                                                      next_subscription_{1};
  std::jthread thread_; // last, so it is joined before the rest is destroyed

  explicit impl(options given) : settings_(std::move(given)) {
  }

  // ---- events (mutex held) ------------------------------------------------------------------------------------

  auto recording_elapsed(session_state const& s) const -> std::chrono::microseconds {
    return std::chrono::duration_cast<std::chrono::microseconds>(steady::now() - s.recording_started_);
  }

  void finish_recording(session_state& s) {
    if (s.recorder_ && !s.recording_finished_) {
      s.recording_finished_ = true;
      static_cast<void>(s.recorder_->finish(recording_elapsed(s)));
    }
  }

  void emit(session_state& s, event_kind kind, std::string data) {
    if (s.recorder_ && !s.recording_finished_) {
      auto const elapsed = recording_elapsed(s);
      if (kind == event_kind::exited) {
        if (s.exit_ && (s.exit_->code_ || s.exit_->signal_)) {
          auto const cast_status = s.exit_->code_.value_or(128 + s.exit_->signal_.value_or(0));
          static_cast<void>(s.recorder_->append(kind, std::to_string(cast_status), elapsed));
        }
        finish_recording(s);
      } else {
        static_cast<void>(s.recorder_->append(kind, data, elapsed));
      }
    }
    auto record = event{.seq_        = s.next_seq_++,
                        .kind_       = kind,
                        .session_id_ = s.id_,
                        .at_         = std::chrono::system_clock::now(),
                        .data_       = std::move(data)};
    if (std::ranges::any_of(subscriptions_, [&](auto const& entry) { return entry.second.session_id_ == s.id_; })) {
      outbox_.push_back(record);
    }
    s.log_.push_back(std::move(record));
    if (s.log_.size() > max_log) {
      s.log_.pop_front();
    }
    wake_.notify_all();
  }

  // ---- lookup -------------------------------------------------------------------------------------------------

  auto find(std::string_view id) -> result<std::shared_ptr<session_state>> {
    auto const lock = std::lock_guard{mutex_};
    auto const at   = sessions_.find(id);
    if (at == sessions_.end()) {
      return std::unexpected(not_owned("session", id));
    }
    return at->second;
  }

  // The session, when it is still running.
  auto find_running(std::string_view id) -> result<std::shared_ptr<session_state>> {
    auto found = find(id);
    if (!found) {
      return found;
    }
    auto const lock = std::lock_guard{mutex_};
    if ((*found)->ended_) {
      return std::unexpected(rejected(std::format("session {} has ended", id)));
    }
    return found;
  }

  auto add_group(std::string_view label) -> std::string {
    auto const lock = std::lock_guard{mutex_};
    auto       id   = std::format("g-{}", next_group_++);
    groups_.emplace(id, group_state{.label_ = std::string{label}, .sessions_ = {}});
    return id;
  }

  // ---- starting a session -------------------------------------------------------------------------------------

  auto start(std::string_view group_id, std::filesystem::path const& cwd, std::vector<std::string> argv,
             std::vector<std::pair<std::string, std::string>> env, size dimensions,
             std::optional<std::filesystem::path> const& recording_path = {}, std::optional<std::size_t> stdout_limit = {},
             std::optional<recording_policy> const& recording_rules = {}, bool terminal_replies = true,
             bool inherit_environment = true) -> result<std::shared_ptr<session_state>> {
    auto capture = std::optional<captured_stream>{};
    if (stdout_limit) {
      capture.emplace(captured_stream{.limit_ = *stdout_limit, .bytes_ = {}});
      try {
        capture->bytes_.reserve(*stdout_limit);
      } catch (std::exception const&) {
        return std::unexpected(rejected("cannot allocate the bounded standard output capture"));
      }
    }
    if (recording_path && !recording::recorder::supports_size(dimensions)) {
      return std::unexpected(rejected("unsupported recording dimensions"));
    }
    auto emulation = vt::terminal::create(dimensions);
    if (!emulation) {
      return std::unexpected(emulation.error());
    }
    emulation->set_replies_enabled(terminal_replies);
    auto recorder = std::optional<recording::recorder>{};
    if (recording_path) {
      auto opened = recording::recorder::create(*recording_path, dimensions, recording_rules);
      if (!opened) {
        return std::unexpected(std::move(opened.error()));
      }
      recorder.emplace(std::move(*opened));
    }
    auto const recording_started = steady::now();
    auto       started           = pty::process::spawn({.argv_                = std::move(argv),
                                                        .cwd_                 = cwd,
                                                        .env_                 = std::move(env),
                                                        .size_                = dimensions,
                                                        .inherit_environment_ = inherit_environment,
                                                        .capture_stdout_      = capture.has_value()});
    if (!started) {
      return std::unexpected(started.error());
    }
    auto state = std::make_shared<session_state>(std::move(*started), std::move(*emulation), dimensions, std::move(recorder),
                                                 recording_started, std::move(capture));
    auto lock  = std::lock_guard{mutex_};
    auto group = groups_.find(group_id);
    if (group == groups_.end()) {
      return std::unexpected(not_owned("group", group_id)); // closed meanwhile: the new session dies with `state`
    }
    state->id_       = std::format("s-{}", next_session_++);
    state->tab_id_   = std::format("t-{}", next_tab_++);
    state->group_id_ = std::string{group_id};
    group->second.sessions_.push_back(state->id_);
    sessions_.emplace(state->id_, state);
    wake_.notify_all();
    return state;
  }

  // ---- the I/O thread -----------------------------------------------------------------------------------------

  void handle_output(session_state& s, std::string_view bytes) {
    {
      auto const lock = std::lock_guard{mutex_};
      s.term_.write(bytes);
      s.last_output_  = steady::now();
      s.idle_pending_ = true;
      emit(s, event_kind::output, std::string{bytes});
      for (auto& note : s.term_.take_signals()) {
        emit(s, note.kind_, std::move(note.data_));
      }
      s.reply_buffer_ += s.term_.take_replies();
      auto text = s.term_.text();
      if (text != s.last_text_) {
        s.last_text_ = std::move(text);
        emit(s, event_kind::screen_changed, {});
      }
      for (auto& watched : s.watches_) {
        auto const present = s.last_text_.contains(watched.pattern_);
        if (present && !watched.present_) {
          emit(s, event_kind::matched, watched.pattern_);
        }
        watched.present_ = present;
      }
    }
    flush_replies(s);
  }

  // The terminal's replies to the program's questions: escape sequences, never a person's input (ADR 0002). They go out
  // unless a caller is mid-write, when they wait for the next turn, so the thread that drains the output never blocks.
  void flush_replies(session_state& s) {
    if (s.reply_buffer_.empty()) {
      return;
    }
    auto writing = std::unique_lock{s.write_lock_, std::try_to_lock};
    if (!writing.owns_lock()) {
      return;
    }
    s.proc_.write_all(s.reply_buffer_, reply_wait);
    s.reply_buffer_.clear();
  }

  // Drains what the session wrote; true when there was any.
  auto drain(session_state& s) -> bool {
    auto any = false;
    for (auto turn = 0; turn < max_reads_a_turn && !s.eof_; ++turn) {
      auto piece = s.proc_.read_some(0ms);
      if (!piece) {
        s.eof_ = true;
        break;
      }
      if (!piece->data_.empty()) {
        any = true;
        handle_output(s, piece->data_);
      }
      if (piece->closed_) {
        s.eof_ = true;
        break;
      }
      if (piece->data_.empty()) {
        break;
      }
    }
    return any;
  }

  void fail_stdout(session_state& s, stdout_state reason) {
    s.proc_.close_stdout();
    s.stdout_closed_    = true;
    auto const lock     = std::lock_guard{mutex_};
    s.captured_->state_ = reason;
    s.captured_->bytes_.clear();
  }

  auto stdout_window_expired(session_state const& s) const -> bool {
    return s.stdout_close_deadline_ && steady::now() >= *s.stdout_close_deadline_;
  }

  // A separate quota each turn keeps either output stream from starving the other.
  auto drain_stdout(session_state& s) -> bool {
    if (!s.captured_ || s.stdout_closed_) {
      return false;
    }
    auto changed = false;
    for (auto turn = 0; turn < max_reads_a_turn; ++turn) {
      if (stdout_window_expired(s)) {
        fail_stdout(s, stdout_state::incomplete);
        return true;
      }
      auto piece = s.proc_.read_stdout_some(0ms);
      // A delayed read may observe EOF after the deadline, including on the last drain in end().
      if (!piece || stdout_window_expired(s)) {
        fail_stdout(s, stdout_state::incomplete);
        return true;
      }
      if (piece->closed_) {
        s.proc_.close_stdout();
        s.stdout_closed_ = true;
        return true;
      }
      if (piece->data_.empty()) {
        break;
      }
      auto exceeds_limit = false;
      {
        auto const lock    = std::lock_guard{mutex_};
        auto&      capture = *s.captured_;
        exceeds_limit      = piece->data_.size() > capture.limit_ - capture.bytes_.size();
        if (!exceeds_limit) {
          capture.bytes_.append(piece->data_);
        }
      }
      if (exceeds_limit) {
        // Stop the child rather than change its stdout semantics with an early SIGPIPE.
        kill_groups(s, SIGKILL);
        fail_stdout(s, stdout_state::limit_exceeded);
        return true;
      }
      changed = true;
    }
    return changed;
  }

  // The caller owns pump_lock. Read any last buffered output before publishing the exit or closing the recording.
  void end(session_state& s, std::optional<exit_status> status) {
    s.eof_ = false;
    drain(s);
    drain_stdout(s);
    s.proc_.close_stdout();
    auto const lock = std::lock_guard{mutex_};
    if (s.captured_ && s.captured_->state_ == stdout_state::running) {
      if (s.stdout_closed_ && status && status->code_) {
        s.captured_->state_ = stdout_state::complete;
      } else {
        s.captured_->bytes_.clear();
        s.captured_->state_ = stdout_state::incomplete;
      }
    }
    s.ended_ = true;
    s.exit_  = status;
    if (s.exit_) {
      emit(s, event_kind::exited, describe_exit(*s.exit_));
    } else {
      finish_recording(s);
    }
  }

  // One turn for one session: output, the end of the program, the quiet window. True when something happened.
  auto pump(session_state& s) -> bool {
    auto const pumping = std::lock_guard{s.pump_lock_};
    {
      auto const lock = std::lock_guard{mutex_};
      if (s.ended_) {
        return false;
      }
    }
    auto busy = drain(s);
    busy      = drain_stdout(s) || busy;
    flush_replies(s);
    auto status = result<std::optional<exit_status>>{std::nullopt};
    {
      auto const lock = std::lock_guard{s.proc_lock_};
      status          = s.proc_.try_wait();
    }
    if (status && status->has_value() && s.captured_ && !s.stdout_closed_) {
      auto const now = steady::now();
      if (!s.stdout_close_deadline_) {
        s.stdout_close_deadline_ = now + stdout_exit_wait;
      }
      if (now < *s.stdout_close_deadline_) {
        return busy;
      }
    }
    if (!status || status->has_value()) {
      end(s, status ? **status : exit_status{});
      return true;
    }
    auto const lock = std::lock_guard{mutex_};
    if (s.idle_pending_ && steady::now() - s.last_output_ >= settings_.quiet_) {
      s.idle_pending_ = false;
      emit(s, event_kind::idle, {});
      busy = true;
    }
    return busy;
  }

  void deliver() {
    auto calls = std::vector<std::pair<event_sink, event>>{};
    {
      auto const lock = std::lock_guard{mutex_};
      for (auto& record : outbox_) {
        for (auto const& [id, entry] : subscriptions_) {
          if (entry.session_id_ == record.session_id_) {
            calls.emplace_back(entry.sink_, record);
          }
        }
      }
      outbox_.clear();
    }
    for (auto const& [sink, record] : calls) {
      try {
        sink(record);
      } catch (...) { // a sink's failure is its own; the host goes on
      }
    }
  }

  void run(std::stop_token stop) {
    while (!stop.stop_requested()) {
      auto live = std::vector<std::shared_ptr<session_state>>{};
      {
        auto const lock = std::lock_guard{mutex_};
        for (auto const& entry : sessions_) {
          live.push_back(entry.second);
        }
      }
      auto busy = false;
      for (auto const& s : live) {
        busy = pump(*s) || busy;
      }
      deliver();
      if (!busy) {
        auto lock = std::unique_lock{mutex_};
        wake_.wait_for(lock, stop, io_wait, [&] { return !outbox_.empty(); });
      }
    }
  }

  // ---- foreground processes -----------------------------------------------------------------------------------

  auto foreground(session_state& s) -> result<std::vector<process>> {
    auto const group = s.proc_.foreground_pgid();
    if (!group) {
      return std::vector<process>{}; // the terminal has no foreground group: the program is gone
    }
    auto table = machine::list_processes();
    if (!table) {
      return std::unexpected(rejected(std::format("cannot read the process table: {}", table.error())));
    }
    auto out = std::vector<process>{};
    for (auto const& entry : *table) {
      if (::getpgid(static_cast<pid_t>(entry.pid_)) != *group) {
        continue;
      }
      out.push_back({.pid_  = static_cast<std::uint32_t>(entry.pid_),
                     .name_ = name_of(entry),
                     .argv_ = entry.argv_,
                     .cwd_  = entry.cwd_ ? std::optional{entry.cwd_->string()} : std::nullopt});
    }
    return out;
  }

  auto is_agent(process const& entry, std::string const& name) const -> bool {
    return entry.name_ == name || (!entry.argv_.empty() && std::filesystem::path(entry.argv_.front()).filename() == name);
  }

  // ---- writing ------------------------------------------------------------------------------------------------

  // The `input` event is logged before the bytes are written, so it comes before whatever they cause.
  auto send(session_state& s, std::string_view bytes) -> result<void> {
    {
      auto const lock = std::lock_guard{mutex_};
      emit(s, event_kind::input, std::string{bytes});
    }
    auto const writing = std::lock_guard{s.write_lock_};
    return s.proc_.write_all(bytes);
  }

  void stop_session(session_state& s) {
    auto const pumping = std::lock_guard{s.pump_lock_};
    {
      auto const lock = std::lock_guard{mutex_};
      if (s.ended_) {
        return;
      }
    }
    kill_groups(s, SIGKILL);
    auto const give_up = steady::now() + 2000ms;
    while (steady::now() < give_up) {
      {
        auto waited = [&] {
          auto const lock = std::lock_guard{s.proc_lock_};
          return s.proc_.try_wait();
        }();
        if (!waited || waited->has_value()) {
          end(s, waited ? *waited : std::nullopt);
          return;
        }
      }
      // macOS can hold the child's exit until its output is read.
      auto const terminal_activity = drain(s);
      if (!drain_stdout(s) && !terminal_activity) {
        std::this_thread::sleep_for(io_wait);
      }
    }
    end(s, std::nullopt);
  }

  auto close_session(std::shared_ptr<session_state> const& s) -> result<void> {
    stop_session(*s);
    auto const lock = std::lock_guard{mutex_};
    sessions_.erase(s->id_);
    std::erase_if(subscriptions_, [&](auto const& entry) { return entry.second.session_id_ == s->id_; });
    std::erase_if(outbox_, [&](event const& record) { return record.session_id_ == s->id_; });
    return s->recorder_ ? s->recorder_->status() : result<void>{};
  }
};

local_host::local_host(options settings) : _impl(std::make_unique<impl>(std::move(settings))) {
  _impl->thread_ = std::jthread{[state = _impl.get()](std::stop_token stop) { state->run(stop); }};
}

local_host::~local_host() {
  _impl->thread_.request_stop();
  _impl->thread_.join();
  auto remaining = std::vector<std::shared_ptr<session_state>>{};
  for (auto const& entry : _impl->sessions_) {
    remaining.push_back(entry.second);
  }
  for (auto const& s : remaining) {
    _impl->stop_session(*s);
  }
}

auto local_host::info() -> result<server_info> {
  return server_info{.version_ = "libghostty-vt " + vt::library_version(), .protocol_ = 0};
}

auto local_host::open_group(std::string_view label, std::filesystem::path const& cwd) -> result<group> {
  auto const group_id = _impl->add_group(label);
  auto       first    = _impl->start(group_id, cwd, {_impl->settings_.shell_.string()}, {}, default_size);
  if (!first) {
    auto const lock = std::lock_guard{_impl->mutex_};
    _impl->groups_.erase(group_id);
    return std::unexpected(first.error());
  }
  return group{.group_id_ = group_id, .tab_id_ = (*first)->tab_id_, .session_id_ = (*first)->id_};
}

auto local_host::open_empty_group(std::string_view label) -> result<group> {
  return group{.group_id_ = _impl->add_group(label), .tab_id_ = {}, .session_id_ = {}};
}

auto local_host::group_label(std::string_view group_id) -> result<std::string> {
  auto const lock = std::lock_guard{_impl->mutex_};
  auto const at   = _impl->groups_.find(group_id);
  if (at == _impl->groups_.end()) {
    return std::unexpected(not_owned("group", group_id));
  }
  return at->second.label_;
}

auto local_host::close_group(std::string_view group_id) -> result<void> {
  auto members = std::vector<std::shared_ptr<session_state>>{};
  {
    auto const lock = std::lock_guard{_impl->mutex_};
    auto const at   = _impl->groups_.find(group_id);
    if (at == _impl->groups_.end()) {
      return std::unexpected(not_owned("group", group_id));
    }
    for (auto const& id : at->second.sessions_) {
      if (auto const found = _impl->sessions_.find(id); found != _impl->sessions_.end()) {
        members.push_back(found->second);
      }
    }
    _impl->groups_.erase(at);
  }
  auto closed = result<void>{};
  for (auto const& s : members) {
    if (auto next = _impl->close_session(s); !next && closed) {
      closed = std::move(next);
    }
  }
  return closed;
}

auto local_host::spawn(spawn_request const& request) -> spawn_result {
  {
    auto const lock = std::lock_guard{_impl->mutex_};
    if (!_impl->groups_.contains(request.group_id_)) {
      return std::unexpected(spawn_error{.error_ = not_owned("group", request.group_id_), .opened_ = std::nullopt});
    }
  }
  if (request.command_.empty() && request.argv_.empty()) {
    return std::unexpected(spawn_error{.error_ = rejected("a session needs a command to run"), .opened_ = std::nullopt});
  }
  if (!request.argv_.empty() &&
      (!request.command_.empty() || !std::filesystem::path(request.argv_.front()).is_absolute() ||
       std::ranges::any_of(request.argv_, [](std::string const& argument) { return argument.contains('\0'); }))) {
    return std::unexpected(spawn_error{
        .error_  = rejected("a direct launch needs an absolute executable, arguments without NUL, and no shell command"),
        .opened_ = std::nullopt});
  }
  if (request.stdout_limit_ && (request.argv_.empty() || *request.stdout_limit_ == 0)) {
    return std::unexpected(spawn_error{.error_  = rejected("separate standard output needs direct argv and a positive limit"),
                                       .opened_ = std::nullopt});
  }
  if (request.recording_policy_ && !request.recording_path_) {
    return std::unexpected(spawn_error{.error_ = rejected("a recording policy needs a recording path"), .opened_ = std::nullopt});
  }
  auto argv =
      request.argv_.empty() ? std::vector{_impl->settings_.shell_.string(), std::string{"-c"}, request.command_} : request.argv_;
  auto started = _impl->start(request.group_id_, request.cwd_, std::move(argv), request.env_,
                              request.size_.value_or(default_size), request.recording_path_, request.stdout_limit_,
                              request.recording_policy_, request.terminal_replies_, request.inherit_environment_);
  if (!started) {
    return std::unexpected(spawn_error{.error_ = started.error(), .opened_ = std::nullopt});
  }
  return spawned{.group_id_ = request.group_id_, .tab_id_ = (*started)->tab_id_, .session_id_ = (*started)->id_};
}

auto local_host::send_text(std::string_view session_id, std::string_view text) -> result<void> {
  auto found = _impl->find_running(session_id);
  if (!found) {
    return std::unexpected(found.error());
  }
  return _impl->send(**found, text);
}

auto local_host::send_keys(std::string_view session_id, std::span<std::string const> keys) -> result<void> {
  auto found = _impl->find_running(session_id);
  if (!found) {
    return std::unexpected(found.error());
  }
  auto bytes = std::string{};
  {
    auto const lock = std::lock_guard{_impl->mutex_};
    for (auto const& key : keys) {
      auto encoded = (*found)->term_.encode_key(key);
      if (!encoded) {
        return std::unexpected(encoded.error());
      }
      bytes += *encoded;
    }
  }
  return _impl->send(**found, bytes);
}

auto local_host::prompt(std::string_view session_id, std::string_view text) -> result<void> {
  auto found = _impl->find_running(session_id);
  if (!found) {
    return std::unexpected(found.error());
  }
  auto pasted = std::string{};
  auto enter  = std::string{};
  {
    auto const lock = std::lock_guard{_impl->mutex_};
    auto const key  = (*found)->term_.encode_key("enter");
    if (!key) {
      return std::unexpected(key.error());
    }
    enter  = *key;
    pasted = (*found)->term_.bracketed_paste() ? "\x1b[200~" + without_paste_end(text) + "\x1b[201~" : std::string{text};
  }
  // Two writes: an agent that treats a burst as a paste should see the text first and Enter after it.
  if (auto const written = _impl->send(**found, pasted); !written) {
    return written;
  }
  return _impl->send(**found, enter);
}

auto local_host::recording_status(std::string_view session_id) -> result<void> {
  auto found = _impl->find(session_id);
  if (!found) {
    return std::unexpected(found.error());
  }
  auto const  lock = std::lock_guard{_impl->mutex_};
  auto const& rec  = (*found)->recorder_;
  if (!rec) {
    return std::unexpected(error{.kind_ = error_kind::unsupported, .code_ = {}, .message_ = "this session is not recorded"});
  }
  return rec->status();
}

auto local_host::take_stdout(std::string_view session_id) -> result<stdout_capture> {
  auto found = _impl->find(session_id);
  if (!found) {
    return std::unexpected(found.error());
  }
  auto const lock    = std::lock_guard{_impl->mutex_};
  auto&      capture = (*found)->captured_;
  if (!capture) {
    return std::unexpected(
        error{.kind_ = error_kind::unsupported, .code_ = {}, .message_ = "this session has no separate standard output"});
  }
  if (capture->taken_) {
    return std::unexpected(rejected("separate standard output was already taken"));
  }
  if (capture->state_ == stdout_state::complete) {
    capture->taken_ = true;
    return stdout_capture{.state_ = stdout_state::complete, .bytes_ = std::move(capture->bytes_)};
  }
  return stdout_capture{.state_ = capture->state_, .bytes_ = {}};
}

auto local_host::resize(std::string_view session_id, size to) -> result<void> {
  auto found = _impl->find_running(session_id);
  if (!found) {
    return std::unexpected(found.error());
  }
  auto&      s    = **found;
  auto const lock = std::lock_guard{_impl->mutex_};
  if (s.ended_) {
    return std::unexpected(rejected(std::format("session {} has ended", session_id)));
  }
  if (s.recorder_ && !recording::recorder::supports_size(to)) {
    return std::unexpected(rejected("unsupported recording dimensions"));
  }
  if (auto const resized = s.proc_.resize(to); !resized) {
    return resized;
  }
  if (auto const resized = s.term_.resize(to); !resized) {
    return resized;
  }
  s.dimensions_ = to;
  _impl->emit(s, event_kind::resized, std::format("{}x{}", to.cols_, to.rows_));
  return {};
}

auto local_host::read(std::string_view session_id, read_source source, std::optional<std::uint32_t> lines) -> result<screen> {
  auto found = _impl->find(session_id);
  if (!found) {
    return std::unexpected(found.error());
  }
  auto const lock = std::lock_guard{_impl->mutex_};
  auto&      s    = **found;
  auto       text = s.term_.text(source, lines);
  auto const cut  = lines.has_value() && s.term_.text(source, std::nullopt).size() != text.size();
  return screen{
      .pane_id_ = s.id_, .source_ = source, .text_ = std::move(text), .revision_ = s.term_.revision(), .truncated_ = cut};
}

auto local_host::take_snapshot(std::string_view session_id) -> result<snapshot> {
  auto found = _impl->find(session_id);
  if (!found) {
    return std::unexpected(found.error());
  }
  auto const lock  = std::lock_guard{_impl->mutex_};
  auto&      s     = **found;
  auto       title = s.term_.title();
  return snapshot{.session_id_       = s.id_,
                  .text_             = s.term_.text(),
                  .revision_         = s.term_.revision(),
                  .size_             = s.dimensions_,
                  .cursor_           = s.term_.cursor(),
                  .title_            = title.empty() ? std::nullopt : std::optional{std::move(title)},
                  .alternate_screen_ = s.term_.alternate_screen()};
}

auto local_host::status(std::string_view session_id) -> result<agent_state> {
  auto found = _impl->find(session_id);
  if (!found) {
    return std::unexpected(found.error());
  }
  auto& s           = **found;
  auto  quiet_since = steady::time_point{};
  {
    auto const lock = std::lock_guard{_impl->mutex_};
    if (s.ended_) {
      return agent_state{.pane_id_ = s.id_, .agent_ = std::nullopt, .status_ = agent_status::unknown};
    }
    quiet_since = s.last_output_;
  }
  auto const running = _impl->foreground(s);
  if (!running) {
    return std::unexpected(running.error());
  }
  for (auto const& name : _impl->settings_.agent_names_) {
    if (std::ranges::any_of(*running, [&](process const& entry) { return _impl->is_agent(entry, name); })) {
      auto const busy = steady::now() - quiet_since < _impl->settings_.quiet_;
      return agent_state{.pane_id_ = s.id_, .agent_ = name, .status_ = busy ? agent_status::working : agent_status::idle};
    }
  }
  return agent_state{.pane_id_ = s.id_, .agent_ = std::nullopt, .status_ = agent_status::unknown};
}

auto local_host::list_processes(std::string_view session_id) -> result<processes> {
  auto found = _impl->find(session_id);
  if (!found) {
    return std::unexpected(found.error());
  }
  auto& s = **found;
  {
    auto const lock = std::lock_guard{_impl->mutex_};
    if (s.ended_) {
      return processes{.pane_id_ = s.id_, .shell_pid_ = std::nullopt, .foreground_ = {}};
    }
  }
  auto running = _impl->foreground(s);
  if (!running) {
    return std::unexpected(running.error());
  }
  return processes{
      .pane_id_ = s.id_, .shell_pid_ = static_cast<std::uint32_t>(s.proc_.pid()), .foreground_ = std::move(*running)};
}

auto local_host::events(std::string_view session_id, std::uint64_t after_seq) -> result<std::vector<event>> {
  auto found = _impl->find(session_id);
  if (!found) {
    return std::unexpected(found.error());
  }
  auto const lock = std::lock_guard{_impl->mutex_};
  auto       out  = std::vector<event>{};
  for (auto const& record : (*found)->log_) {
    if (record.seq_ > after_seq) {
      out.push_back(record);
    }
  }
  return out;
}

auto local_host::subscribe(std::string_view session_id, event_sink sink) -> result<std::uint64_t> {
  auto found = _impl->find(session_id);
  if (!found) {
    return std::unexpected(found.error());
  }
  auto const lock = std::lock_guard{_impl->mutex_};
  auto const id   = _impl->next_subscription_++;
  _impl->subscriptions_.emplace(id, subscription{.session_id_ = std::string{session_id}, .sink_ = std::move(sink)});
  return id;
}

auto local_host::unsubscribe(std::uint64_t subscription_id) -> result<void> {
  auto const lock = std::lock_guard{_impl->mutex_};
  if (_impl->subscriptions_.erase(subscription_id) == 0) {
    return std::unexpected(rejected(std::format("subscription {} is not known", subscription_id)));
  }
  return {};
}

auto local_host::kill(std::string_view session_id, stop_signal how) -> result<void> {
  auto found = _impl->find_running(session_id);
  if (!found) {
    return std::unexpected(found.error());
  }
  switch (how) {
  case stop_signal::interrupt:
    return _impl->send(**found, "\x03");
  case stop_signal::terminate:
    kill_groups(**found, SIGTERM);
    return {};
  case stop_signal::kill:
    kill_groups(**found, SIGKILL);
    return {};
  }
  return std::unexpected(rejected("unknown signal"));
}

auto local_host::exit_status_of(std::string_view session_id) -> result<std::optional<exit_status>> {
  auto found = _impl->find(session_id);
  if (!found) {
    return std::unexpected(found.error());
  }
  auto const lock = std::lock_guard{_impl->mutex_};
  return (*found)->exit_;
}

auto local_host::close(std::string_view session_id) -> result<void> {
  auto found = _impl->find(session_id);
  if (!found) {
    return std::unexpected(found.error());
  }
  {
    auto const lock  = std::lock_guard{_impl->mutex_};
    auto const group = _impl->groups_.find((*found)->group_id_);
    if (group != _impl->groups_.end()) {
      std::erase(group->second.sessions_, (*found)->id_);
    }
  }
  return _impl->close_session(*found);
}

auto local_host::watch(std::string_view session_id, std::string_view pattern) -> result<void> {
  if (pattern.empty()) {
    return std::unexpected(rejected("a watch needs a text to look for"));
  }
  auto found = _impl->find(session_id);
  if (!found) {
    return std::unexpected(found.error());
  }
  auto const lock    = std::lock_guard{_impl->mutex_};
  auto&      s       = **found;
  auto const present = s.term_.text().contains(pattern);
  s.watches_.push_back({.pattern_ = std::string{pattern}, .present_ = present});
  if (present) {
    _impl->emit(s, event_kind::matched, std::string{pattern});
  }
  return {};
}

} // namespace impulsor::session::local
/// @endcond
