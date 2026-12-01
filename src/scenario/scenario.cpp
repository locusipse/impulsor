/**
 * @file
 * @brief Implements the embedded library, composition and bundle writing.
 * @see impulsor.scenario
 */
module;

#include <glaze/json.hpp>

module impulsor.scenario;

import centurion.engine.crypto;
import std;

/// @cond internal
namespace impulsor::scenario {
namespace {

// #embed is standard C++26; this clang still calls it an extension under -Wpedantic.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
constexpr char embedded_library[] = {
#embed "../../lua/impulsor.lua"
};
#pragma clang diagnostic pop

auto json_string(std::string_view text) -> std::string {
  return glz::write_json(std::string(text)).value_or(std::string{R"("")"});
}

} // namespace

auto library() noexcept -> std::string_view {
  return {static_cast<char const*>(embedded_library), sizeof(embedded_library)};
}

auto library_sha256() -> std::string {
  return centurion::engine::crypto::sha256_hex(library());
}

auto compose(std::string_view name, std::string_view source) -> std::string {
  auto entry = std::string(library());
  if (!entry.ends_with('\n')) {
    entry += '\n';
  }
  entry += std::format("-- ---- scenario {} (library sha256 {}) ----\n", name, library_sha256());
  entry += source;
  if (!entry.ends_with('\n')) {
    entry += '\n';
  }
  return entry;
}

auto build(std::string_view name, std::uint64_t version, std::string_view source, std::vector<std::string> const& principals)
    -> bundle {
  auto listed = std::string{};
  for (auto const& principal : principals) {
    listed += listed.empty() ? "" : ",";
    listed += json_string(principal);
  }
  return bundle{
      .name_          = std::string(name),
      .version_       = version,
      .source_        = compose(name, source),
      .manifest_json_ = std::format(R"({{"schema_version":1,"name":{},"version":{},"entry":"main.lua","lua_version":"5.5",)"
                                    R"("engine_version":{},"input_contract":{},"authorized_principals":[{}]}})",
                                    json_string(name), version, json_string(engine_version), input_contract, listed),
  };
}

auto write(bundle const& built, std::filesystem::path const& root) -> std::expected<std::filesystem::path, std::string> {
  auto folder = built.name_;
  std::ranges::replace(folder, '/', '-');
  auto const directory = root / folder;
  auto       failure   = std::error_code{};
  std::filesystem::create_directories(directory, failure);
  if (failure) {
    return std::unexpected(std::format("cannot create {}: {}", directory.string(), failure.message()));
  }
  for (auto const& [file, text] : {std::pair{"bundle.json", std::string_view(built.manifest_json_)},
                                   std::pair{"main.lua", std::string_view(built.source_)}}) {
    auto out = std::ofstream(directory / file, std::ios::binary | std::ios::trunc);
    out << text;
    if (!out) {
      return std::unexpected(std::format("cannot write {}", (directory / file).string()));
    }
  }
  return directory;
}

} // namespace impulsor::scenario
/// @endcond
