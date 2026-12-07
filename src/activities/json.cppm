/// @file
/// @brief The JSON helpers the engine-bound activities share: input parsing, result writing and key naming.
///
/// An internal partition: the engine-bound implementation units import it; consumers never see it. It holds copies of
/// the helpers `impulsor.activities:support` has, so that the units that stay engine-side don't import the support
/// partition, which moves with the terminal work (architecture 5.2).
module;

#include <glaze/json.hpp>

module impulsor.activities:json;

import std;

/// @cond internal
namespace impulsor::activities {

/// Maps a struct's members to JSON keys without their trailing underscore (`pane_id_` is `pane_id`).
template <class T> struct underscore_keys {
  static constexpr auto rename_key(std::string_view key) -> std::string_view {
    return key.ends_with('_') ? key.substr(0, key.size() - 1) : key;
  }
};

/// Parses @p text into @p T, refusing unknown members.
template <class T> auto read_input(std::string_view text) -> std::expected<T, std::string> {
  auto value = T{};
  if (auto const failed = glz::read<glz::opts{.error_on_unknown_keys = true}>(value, text)) {
    return std::unexpected(glz::format_error(failed, text));
  }
  return value;
}

/// Writes @p value as minified JSON, leaving out empty optionals.
template <class T> auto write_result(T const& value) -> std::string {
  return glz::write_json(value).value_or(std::string{R"({"outcome":"driver_error","reason":"result not writable"})"});
}

} // namespace impulsor::activities
/// @endcond
