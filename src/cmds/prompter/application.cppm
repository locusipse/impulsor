/// @file
/// @brief Assembles the `prompter` command tree.
export module prompter.cmd.prompter.application;

import std;
import centurion.engine.cli;

namespace prompter::cmd::prompter {

/// The Lua host surface scenarios are written against: the engine's safe standard library, `json` and `regex`
/// (engine gap G1, ADR-0007 and ADR-0008).
export inline constexpr std::string_view scenario_engine_version = "lua-5.5-v5";

/// Returns herdr-prompter's release version.
/// @return `major.minor.patch`, from the top-level `project(VERSION)`.
export auto version() -> std::string_view;

/// Builds the application.
/// @return The application, or the first registration failure.
export auto make_application() -> std::expected<centurion::engine::cli::application, std::string>;

} // namespace prompter::cmd::prompter
