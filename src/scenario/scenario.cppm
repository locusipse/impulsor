/// @file
/// @brief Scenarios: the impulsor Lua library and the bundle builder (architecture 3.1).
///
/// A scenario is a Lua script written against the library in `lua/impulsor.lua` (docs/scenario-api.md). The
/// builder puts the library in front of the scenario as one entry file (gap G2, option a), so a bundle's frozen
/// source holds everything a run executes and a replay needs nothing else. The library is compiled into the binary,
/// so a bundle is built from the library this build was tested with.
export module impulsor.scenario;

import std;

namespace impulsor::scenario {

/// The engine's Lua surface scenarios are written for: the standard library subset, `json` and `regex` (G1, G8).
export inline constexpr std::string_view engine_version = "lua-5.5-v5";

/// The run input every scenario bundle accepts (docs/scenario-api.md, "Configuration"), as an engine input contract.
export inline constexpr std::string_view input_contract =
    R"({"schema_version":1,"additional_properties":false,"required":{"campaign":"string","fixture":"object",)"
    R"("host":"object","precheck":"object","isolation":"object","vars":"object","resume":"any"}})";

/// Returns the library's source, as compiled into this binary.
/// @return `lua/impulsor.lua`.
export auto library() noexcept -> std::string_view;

/// Returns the library's SHA-256, which names the library a bundle was built with.
/// @return Lowercase hexadecimal.
export auto library_sha256() -> std::string;

/// Puts the library in front of a scenario.
/// @param name The scenario's name, such as `t071/a`, written into a separator comment.
/// @param source The scenario's source.
/// @return The bundle's entry source.
export auto compose(std::string_view name, std::string_view source) -> std::string;

/// A built bundle: its manifest and its entry source.
export struct bundle {
  std::string   name_;          ///< The bundle's name: the scenario's, such as `t071/a`.
  std::uint64_t version_{};     ///< Its version within the name.
  std::string   source_;        ///< The entry source: the library, then the scenario.
  std::string   manifest_json_; ///< The engine's `bundle.json`.
};

/// Builds a bundle from a scenario.
/// @param name The scenario's name.
/// @param version The bundle's version; greater than zero.
/// @param source The scenario's source.
/// @param principals Who may start it; empty makes the bundle inert.
/// @return The bundle.
export auto build(std::string_view name, std::uint64_t version, std::string_view source,
                  std::vector<std::string> const& principals) -> bundle;

/// Writes a bundle as a directory the engine installs (`bundle.json` and `main.lua`) under @p root, in a folder named
/// after the bundle with `/` replaced by `-`.
/// @param built The bundle.
/// @param root The directory of bundles.
/// @return The bundle's directory, or why it couldn't be written.
export auto write(bundle const& built, std::filesystem::path const& root) -> std::expected<std::filesystem::path, std::string>;

} // namespace impulsor::scenario
