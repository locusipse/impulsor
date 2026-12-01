/**
 * @file
 * @brief Implements `.jsonl.zst` decompression over the vendored zstd (cmake/dependencies.cmake).
 * @see impulsor.host.codex
 */
module;

#include <zstd.h>

module impulsor.host.codex;

import :zstd;
import std;

/// @cond internal
namespace impulsor::host::codex::zstd {
namespace {

struct context_deleter {
  auto operator()(ZSTD_DCtx* context) const noexcept -> void {
    ZSTD_freeDCtx(context);
  }
};

// Streams @p path through the decoder, appending to the result until the input ends, the output passes @p limit,
// or, with @p stop_at_newline, a newline has been produced.
auto stream(std::filesystem::path const& path, std::size_t limit, bool stop_at_newline)
    -> std::expected<std::string, std::string> {
  auto file = std::ifstream(path, std::ios::binary);
  if (!file) {
    return std::unexpected(std::format("cannot open {}", path.string()));
  }
  auto const context = std::unique_ptr<ZSTD_DCtx, context_deleter>(ZSTD_createDCtx());
  if (!context) {
    return std::unexpected(std::format("cannot decompress {}: no memory for the decoder", path.string()));
  }
  auto in_buffer  = std::vector<char>(ZSTD_DStreamInSize());
  auto out_buffer = std::vector<char>(ZSTD_DStreamOutSize());
  auto result     = std::string{};
  auto in_frame   = false; // the last call left a frame unfinished
  while (file) {
    file.read(in_buffer.data(), static_cast<std::streamsize>(in_buffer.size()));
    auto input = ZSTD_inBuffer{.src = in_buffer.data(), .size = static_cast<std::size_t>(file.gcount()), .pos = 0};
    if (input.size == 0U) {
      break;
    }
    // A full output buffer may hold back more output even when the input is consumed, so call until it doesn't fill.
    auto output = ZSTD_outBuffer{.dst = out_buffer.data(), .size = out_buffer.size(), .pos = 0};
    do {
      output.pos         = 0;
      auto const pending = ZSTD_decompressStream(context.get(), &output, &input);
      if (ZSTD_isError(pending) != 0U) {
        return std::unexpected(std::format("cannot decompress {}: {}", path.string(), ZSTD_getErrorName(pending)));
      }
      in_frame = pending != 0U;
      if (result.size() + output.pos > limit) {
        return std::unexpected(std::format("{} decompresses to more than {} bytes", path.string(), limit));
      }
      result.append(out_buffer.data(), output.pos);
      if (stop_at_newline && result.contains('\n')) {
        return result;
      }
    } while (input.pos < input.size || output.pos == output.size);
  }
  if (in_frame) {
    return std::unexpected(std::format("{} ends in the middle of a zstd frame", path.string()));
  }
  return result;
}

} // namespace

auto is_compressed(std::filesystem::path const& path) -> bool {
  return path.extension() == ".zst";
}

auto decompress(std::filesystem::path const& path, std::size_t limit) -> std::expected<std::string, std::string> {
  return stream(path, limit, false);
}

auto first_line(std::filesystem::path const& path) -> std::optional<std::string> {
  auto text = stream(path, max_decompressed_bytes, true);
  if (!text) {
    return std::nullopt;
  }
  auto const newline = text->find('\n');
  if (newline == std::string::npos) {
    return std::nullopt;
  }
  text->resize(newline);
  return std::move(*text);
}

} // namespace impulsor::host::codex::zstd
/// @endcond
