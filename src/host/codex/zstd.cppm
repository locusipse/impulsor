/// @file
/// @brief Decompression of `.jsonl.zst` rollouts (requirement R4).
///
/// An internal partition: the reader's implementation units import it; consumers never see it. Codex compresses a
/// rollout once its session is old, so a compressed file is complete and never appended to.
module prompter.host.codex:zstd;

import std;

/// @cond internal
namespace prompter::host::codex::zstd {

/// The largest decompressed rollout read: a compressed file that expands past this is refused, not read into memory.
inline constexpr auto max_decompressed_bytes = std::size_t{1} << 30U;

/// Whether @p path names a compressed rollout.
/// @param path The file.
/// @return Whether its extension is `.zst`.
auto is_compressed(std::filesystem::path const& path) -> bool;

/// Decompresses a whole `.zst` file.
/// @param path The file.
/// @param limit The largest decompressed size accepted.
/// @return The text, or why it couldn't be read: unopenable, malformed, ending mid-frame, or larger than @p limit.
auto decompress(std::filesystem::path const& path, std::size_t limit = max_decompressed_bytes)
    -> std::expected<std::string, std::string>;

/// Decompresses a `.zst` file only as far as its first newline.
/// @param path The file.
/// @return Line 1 without its newline, or nothing when the file can't be read or has no complete first line.
auto first_line(std::filesystem::path const& path) -> std::optional<std::string>;

} // namespace prompter::host::codex::zstd
/// @endcond
