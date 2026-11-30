/**
 * @file
 * @brief Implements the `prompter` command tree.
 * @see prompter.cmd.prompter.application
 */
module;

#if !defined(PROMPTER_VERSION)
#error "the build must define PROMPTER_VERSION"
#endif

module prompter.cmd.prompter.application;

import std;
import centurion.engine.cli;
import centurion.engine.version;
import prompter.host.codex;

/// @cond internal
namespace prompter::cmd::prompter {

namespace cli = centurion::engine::cli;

auto version() -> std::string_view {
  return PROMPTER_VERSION;
}

auto make_application() -> std::expected<cli::application, std::string> {
  auto app = cli::application("prompter", "Scripted live chats with coding agents through herdr");
  auto added =
      app.add(cli::command{.path_    = {"version"},
                           .help_    = "print the versions this binary was built from",
                           .handler_ = [](cli::arguments const&, cli::streams& io) {
                             io.out_ << std::format("prompter {}\n", version());
                             io.out_ << std::format("centurion-engine {}\n",
                                                    centurion::engine::version::to_string(centurion::engine::version::current));
                             io.out_ << std::format("scenarios {}\n", scenario_engine_version);
                             io.out_ << std::format("codex checked {}\n", host::codex::version_checked);
                             return 0;
                           }});
  if (!added) {
    return std::unexpected(added.error());
  }
  return app;
}

} // namespace prompter::cmd::prompter
/// @endcond
