/// @file
/// @brief Implements the libghostty-vt wrapper; the only unit that sees the C header (ADR 0009).
module;

// libghostty-vt is linked statically: GHOSTTY_STATIC (set by the ghostty::vt target) keeps the header from declaring
// dllimport symbols.
#include <ghostty/vt.h>

module impulsor.session.vt;

import impulsor.session;
import std;

/// @cond internal
namespace impulsor::session::vt {
namespace {

// The cell size libghostty-vt wants with a resize. A program sees it only through the pixel-size reports, which
// nothing here answers (S5 revisits it with the query replies).
constexpr std::uint32_t cell_width_px  = 8;
constexpr std::uint32_t cell_height_px = 16;

auto failure(std::string_view what, GhosttyResult code) -> error {
  return error{.kind_    = error_kind::rejected,
               .code_    = std::to_string(static_cast<int>(code)),
               .message_ = std::format("libghostty-vt: {} failed with result {}", what, static_cast<int>(code))};
}

auto valid(size terminal_size) -> bool {
  return terminal_size.cols_ > 0 && terminal_size.rows_ > 0;
}

} // namespace

auto library_version() -> std::string {
  return ghostty_version();
}

struct terminal::impl {
  GhosttyTerminal handle{};
  size            dimensions{};

  impl() = default;
  ~impl() {
    ghostty_terminal_free(handle);
  }
  impl(impl const&)                    = delete;
  auto operator=(impl const&) -> impl& = delete;
};

terminal::terminal(std::unique_ptr<impl> state) noexcept : _impl(std::move(state)) {
}

terminal::terminal(terminal&&) noexcept                    = default;
auto terminal::operator=(terminal&&) noexcept -> terminal& = default;
terminal::~terminal()                                      = default;

auto terminal::create(size terminal_size) -> result<terminal> {
  if (!valid(terminal_size)) {
    return std::unexpected(
        error{.kind_ = error_kind::rejected, .code_ = {}, .message_ = "a terminal needs at least one column and one row"});
  }
  auto state        = std::make_unique<impl>();
  state->dimensions = terminal_size;
  if (auto const code = ghostty_terminal_new(nullptr, &state->handle, terminal_size.cols_, terminal_size.rows_);
      code != GHOSTTY_SUCCESS) {
    return std::unexpected(failure("ghostty_terminal_new", code));
  }
  return terminal{std::move(state)};
}

void terminal::write(std::string_view bytes) {
  ghostty_terminal_vt_write(_impl->handle, reinterpret_cast<std::uint8_t const*>(bytes.data()), bytes.size());
}

auto terminal::resize(size terminal_size) -> result<void> {
  if (!valid(terminal_size)) {
    return std::unexpected(
        error{.kind_ = error_kind::rejected, .code_ = {}, .message_ = "a terminal needs at least one column and one row"});
  }
  if (auto const code =
          ghostty_terminal_resize(_impl->handle, terminal_size.cols_, terminal_size.rows_, cell_width_px, cell_height_px);
      code != GHOSTTY_SUCCESS) {
    return std::unexpected(failure("ghostty_terminal_resize", code));
  }
  _impl->dimensions = terminal_size;
  return {};
}

auto terminal::text(read_source /*source*/) const -> std::string {
  auto formatter = GhosttyFormatter{};
  if (ghostty_formatter_terminal_new(nullptr, &formatter, _impl->handle) != GHOSTTY_SUCCESS) {
    return {};
  }
  // The formatter reads the whole active screen, scrollback included; a selection from the viewport's first cell to
  // its last narrows it to the rows a person sees.
  auto from     = GhosttyPoint{.tag = GHOSTTY_POINT_TAG_VIEWPORT, .value = {.coordinate = {.x = 0, .y = 0}}};
  auto to       = GhosttyPoint{.tag   = GHOSTTY_POINT_TAG_VIEWPORT,
                               .value = {.coordinate = {.x = static_cast<std::uint16_t>(_impl->dimensions.cols_ - 1),
                                                        .y = static_cast<std::uint32_t>(_impl->dimensions.rows_ - 1)}}};
  auto viewport = GhosttySelection{};
  if (ghostty_terminal_grid_ref(_impl->handle, from, &viewport.start) == GHOSTTY_SUCCESS &&
      ghostty_terminal_grid_ref(_impl->handle, to, &viewport.end) == GHOSTTY_SUCCESS) {
    ghostty_formatter_set(formatter, GHOSTTY_FORMATTER_OPT_SELECTION, &viewport);
  }
  auto*      data   = static_cast<std::uint8_t*>(nullptr);
  auto       length = std::size_t{};
  auto const code   = ghostty_formatter_format_alloc(formatter, nullptr, &data, &length);
  auto       out    = std::string{};
  if (code == GHOSTTY_SUCCESS && data != nullptr) {
    out.assign(reinterpret_cast<char const*>(data), length);
    ghostty_free(nullptr, data, length);
  }
  ghostty_formatter_free(formatter);
  return out;
}

auto terminal::cursor() const -> session::cursor {
  auto out = session::cursor{};
  ghostty_terminal_get(_impl->handle, GHOSTTY_TERMINAL_DATA_CURSOR_X, &out.x_);
  ghostty_terminal_get(_impl->handle, GHOSTTY_TERMINAL_DATA_CURSOR_Y, &out.y_);
  ghostty_terminal_get(_impl->handle, GHOSTTY_TERMINAL_DATA_CURSOR_VISIBLE, &out.visible_);
  return out;
}

} // namespace impulsor::session::vt
/// @endcond
