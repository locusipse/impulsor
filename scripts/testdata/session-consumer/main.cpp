// An external consumer links only the session aggregate and imports its public modules.
import impulsor.session;
import impulsor.session.local;
import impulsor.session.recording;
import std;

namespace {

namespace session = impulsor::session;
using namespace std::chrono_literals;

auto fail(std::string_view what) -> int {
  std::cerr << what << '\n';
  return 1;
}

template <class Check> auto wait_until(Check const& check) -> bool {
  auto const deadline = std::chrono::steady_clock::now() + 5s;
  while (!check()) {
    if (std::chrono::steady_clock::now() >= deadline) {
      return false;
    }
    std::this_thread::sleep_for(5ms);
  }
  return true;
}

} // namespace

auto main() -> int {
  auto const cwd     = std::filesystem::current_path();
  auto const cast    = cwd / std::format("session-{}.cast", std::chrono::steady_clock::now().time_since_epoch().count());
  auto       cleanup = [&cast](void const*) {
    auto ignored = std::error_code{};
    std::filesystem::remove(cast, ignored);
  };
  auto       host  = session::local::local_host{};
  auto const group = host.open_group("external consumer", cwd);
  if (!group) {
    return fail(group.error().message_);
  }

  constexpr auto shell_script =
      R"(printf 'consumer-ready\n'; IFS= read -r input; printf 'consumer-saw:%s\nconsumer-argv:%s\n' "$input" "$1"; exit 7)";
  auto const started = host.spawn({.group_id_       = group->group_id_,
                                   .label_          = "probe",
                                   .cwd_            = cwd,
                                   .command_        = {},
                                   .env_            = {},
                                   .size_           = session::size{.cols_ = 60, .rows_ = 12},
                                   .recording_path_ = cast,
                                   .argv_           = {"/bin/sh", "-c", shell_script, "consumer-probe", "space;$literal"}});
  if (!started) {
    return fail(started.error().error_.message_);
  }
  auto const  remove_cast = std::unique_ptr<void const, decltype(cleanup)>{&cast, cleanup};
  auto const& id          = started->session_id_;
  if (!wait_until([&] {
        auto const screen = host.read(id, session::read_source::visible, std::nullopt);
        return screen && screen->text_.contains("consumer-ready");
      })) {
    return fail("the shell never became ready for input");
  }

  auto const enter = std::array<std::string, 1>{"enter"};
  if (!host.send_text(id, "native-ping") || !host.send_keys(id, enter)) {
    return fail("the shell could not receive input");
  }
  if (!wait_until([&] { return host.exit_status_of(id).value_or(std::nullopt).has_value(); })) {
    return fail("the shell did not exit");
  }
  auto const status = host.exit_status_of(id);
  if (!status || !*status || (**status).code_ != 7 || !host.recording_status(id)) {
    return fail("the shell's exit or recording status was incorrect");
  }

  auto const live = host.take_snapshot(id);
  if (!live || !live->text_.contains("consumer-saw:native-ping") || !live->text_.contains("consumer-argv:space;$literal")) {
    return fail("the shell output did not preserve input and the literal argument");
  }
  auto const replayed = session::recording::replay(cast);
  if (!replayed) {
    return fail(replayed.error().message_);
  }
  if (replayed->text_ != live->text_ || !replayed->size_ || replayed->size_->cols_ != 60 || replayed->size_->rows_ != 12) {
    return fail("replay did not reconstruct the terminal screen and size");
  }
  std::cout << "session consumer: spawned, sent input, recorded and replayed\n";
  return 0;
}
