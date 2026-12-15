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

// The cell size libghostty-vt wants with a resize. A program sees it only through the pixel-size reports (XTWINOPS),
// which have no callback here and so get no answer.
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

auto rejected(std::string message) -> error {
  return error{.kind_ = error_kind::rejected, .code_ = {}, .message_ = std::move(message)};
}

auto lower(std::string_view text) -> std::string {
  auto out = std::string{text};
  for (auto& c : out) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return out;
}

// The key a name stands for, without modifiers. Single characters are handled by the caller.
auto named_key(std::string_view name) -> std::optional<GhosttyKey> {
  static auto const keys = std::map<std::string_view, GhosttyKey>{
      {"enter", GHOSTTY_KEY_ENTER},        {"return", GHOSTTY_KEY_ENTER},      {"tab", GHOSTTY_KEY_TAB},
      {"esc", GHOSTTY_KEY_ESCAPE},         {"escape", GHOSTTY_KEY_ESCAPE},     {"backspace", GHOSTTY_KEY_BACKSPACE},
      {"space", GHOSTTY_KEY_SPACE},        {"delete", GHOSTTY_KEY_DELETE},     {"insert", GHOSTTY_KEY_INSERT},
      {"home", GHOSTTY_KEY_HOME},          {"end", GHOSTTY_KEY_END},           {"pageup", GHOSTTY_KEY_PAGE_UP},
      {"pagedown", GHOSTTY_KEY_PAGE_DOWN}, {"up", GHOSTTY_KEY_ARROW_UP},       {"down", GHOSTTY_KEY_ARROW_DOWN},
      {"left", GHOSTTY_KEY_ARROW_LEFT},    {"right", GHOSTTY_KEY_ARROW_RIGHT},
  };
  if (auto const found = keys.find(name); found != keys.end()) {
    return found->second;
  }
  // f1 to f12 are consecutive.
  if (name.size() >= 2 && name.front() == 'f') {
    auto number          = 0;
    auto const [end, ec] = std::from_chars(name.data() + 1, name.data() + name.size(), number);
    if (ec == std::errc{} && end == name.data() + name.size() && number >= 1 && number <= 12) {
      return static_cast<GhosttyKey>(GHOSTTY_KEY_F1 + (number - 1));
    }
  }
  return std::nullopt;
}

} // namespace

auto library_version() -> std::string {
  return ghostty_version();
}

struct terminal::impl {
  GhosttyTerminal     handle_{};
  size                dimensions_{};
  std::uint64_t       revision_{};
  bool                replies_enabled_{true};
  std::string         replies_;
  std::vector<signal> signals_;

  impl() = default;
  ~impl() {
    ghostty_terminal_free(handle_);
  }
  impl(impl const&)                    = delete;
  auto operator=(impl const&) -> impl& = delete;

  // The callbacks below run inside ghostty_terminal_vt_write on the caller's thread. They only queue; calling back
  // into the terminal from them is not allowed.
  static void on_write_pty(GhosttyTerminal /*handle*/, void* userdata, std::uint8_t const* data, std::size_t length) {
    auto& self = *static_cast<impl*>(userdata);
    if (!self.replies_enabled_ || data == nullptr || length == 0) {
      return;
    }
    auto const bytes = std::string_view{reinterpret_cast<char const*>(data), length};
    self.replies_.append(bytes);
    self.signals_.push_back({.kind_ = event_kind::query, .data_ = std::string{bytes}});
  }

  static void on_bell(GhosttyTerminal /*handle*/, void* userdata) {
    static_cast<impl*>(userdata)->signals_.push_back({.kind_ = event_kind::bell, .data_ = {}});
  }

  static void on_title_changed(GhosttyTerminal handle, void* userdata) {
    auto title = GhosttyString{};
    ghostty_terminal_get(handle, GHOSTTY_TERMINAL_DATA_TITLE, &title);
    static_cast<impl*>(userdata)->signals_.push_back(
        {.kind_ = event_kind::title,
         .data_ = title.ptr == nullptr ? std::string{} : std::string{reinterpret_cast<char const*>(title.ptr), title.len}});
  }
};

terminal::terminal(std::unique_ptr<impl> state) noexcept : _impl(std::move(state)) {
}

terminal::terminal(terminal&&) noexcept                    = default;
auto terminal::operator=(terminal&&) noexcept -> terminal& = default;
terminal::~terminal()                                      = default;

auto terminal::create(size terminal_size) -> result<terminal> {
  if (!valid(terminal_size)) {
    return std::unexpected(rejected("a terminal needs at least one column and one row"));
  }
  auto state         = std::make_unique<impl>();
  state->dimensions_ = terminal_size;
  if (auto const code = ghostty_terminal_new(nullptr, &state->handle_, terminal_size.cols_, terminal_size.rows_);
      code != GHOSTTY_SUCCESS) {
    return std::unexpected(failure("ghostty_terminal_new", code));
  }
  // Only these three callbacks are set. DEVICE_ATTRIBUTES stays unset, so the library answers with its defaults;
  // PROGRAM_STATUS stays unset, so the OSC 7501 query gets no answer (ADR 0009).
  auto* const self = state.get();
  ghostty_terminal_set(self->handle_, GHOSTTY_TERMINAL_OPT_USERDATA, self);
  ghostty_terminal_set(self->handle_, GHOSTTY_TERMINAL_OPT_WRITE_PTY, reinterpret_cast<void const*>(&impl::on_write_pty));
  ghostty_terminal_set(self->handle_, GHOSTTY_TERMINAL_OPT_BELL, reinterpret_cast<void const*>(&impl::on_bell));
  ghostty_terminal_set(self->handle_, GHOSTTY_TERMINAL_OPT_TITLE_CHANGED, reinterpret_cast<void const*>(&impl::on_title_changed));
  return terminal{std::move(state)};
}

void terminal::write(std::string_view bytes) {
  if (bytes.empty()) {
    return;
  }
  ++_impl->revision_;
  ghostty_terminal_vt_write(_impl->handle_, reinterpret_cast<std::uint8_t const*>(bytes.data()), bytes.size());
}

auto terminal::resize(size terminal_size) -> result<void> {
  if (!valid(terminal_size)) {
    return std::unexpected(rejected("a terminal needs at least one column and one row"));
  }
  if (auto const code =
          ghostty_terminal_resize(_impl->handle_, terminal_size.cols_, terminal_size.rows_, cell_width_px, cell_height_px);
      code != GHOSTTY_SUCCESS) {
    return std::unexpected(failure("ghostty_terminal_resize", code));
  }
  _impl->dimensions_ = terminal_size;
  ++_impl->revision_;
  return {};
}

auto terminal::text(read_source source, std::optional<std::uint32_t> lines) const -> std::string {
  auto formatter = GhosttyFormatter{};
  if (ghostty_formatter_terminal_new(nullptr, &formatter, _impl->handle_) != GHOSTTY_SUCCESS) {
    return {};
  }
  if (source == read_source::recent_unwrapped) {
    auto const unwrap = true;
    ghostty_formatter_set(formatter, GHOSTTY_FORMATTER_OPT_UNWRAP, &unwrap);
  }
  if (source == read_source::visible) {
    // The formatter reads the whole active screen, scrollback included; a selection from the viewport's first cell to
    // its last narrows it to the rows a person sees.
    auto from     = GhosttyPoint{.tag = GHOSTTY_POINT_TAG_VIEWPORT, .value = {.coordinate = {.x = 0, .y = 0}}};
    auto to       = GhosttyPoint{.tag   = GHOSTTY_POINT_TAG_VIEWPORT,
                                 .value = {.coordinate = {.x = static_cast<std::uint16_t>(_impl->dimensions_.cols_ - 1),
                                                          .y = static_cast<std::uint32_t>(_impl->dimensions_.rows_ - 1)}}};
    auto viewport = GhosttySelection{};
    if (ghostty_terminal_grid_ref(_impl->handle_, from, &viewport.start) == GHOSTTY_SUCCESS &&
        ghostty_terminal_grid_ref(_impl->handle_, to, &viewport.end) == GHOSTTY_SUCCESS) {
      ghostty_formatter_set(formatter, GHOSTTY_FORMATTER_OPT_SELECTION, &viewport);
    }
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
  if (lines.has_value()) {
    // Keep the last `lines` lines.
    auto kept = std::size_t{};
    auto from = out.size();
    while (from > 0 && kept < *lines) {
      auto const newline = out.rfind('\n', from - 1);
      from               = newline == std::string::npos ? 0 : newline;
      ++kept;
    }
    out = *lines == 0 ? std::string{} : out.substr(from == 0 ? 0 : from + 1);
  }
  return out;
}

auto terminal::cursor() const -> session::cursor {
  auto out = session::cursor{};
  ghostty_terminal_get(_impl->handle_, GHOSTTY_TERMINAL_DATA_CURSOR_X, &out.x_);
  ghostty_terminal_get(_impl->handle_, GHOSTTY_TERMINAL_DATA_CURSOR_Y, &out.y_);
  ghostty_terminal_get(_impl->handle_, GHOSTTY_TERMINAL_DATA_CURSOR_VISIBLE, &out.visible_);
  return out;
}

auto terminal::title() const -> std::string {
  auto title = GhosttyString{};
  if (ghostty_terminal_get(_impl->handle_, GHOSTTY_TERMINAL_DATA_TITLE, &title) != GHOSTTY_SUCCESS || title.ptr == nullptr) {
    return {};
  }
  return std::string{reinterpret_cast<char const*>(title.ptr), title.len};
}

auto terminal::alternate_screen() const -> bool {
  auto screen = GHOSTTY_TERMINAL_SCREEN_PRIMARY;
  ghostty_terminal_get(_impl->handle_, GHOSTTY_TERMINAL_DATA_ACTIVE_SCREEN, &screen);
  return screen == GHOSTTY_TERMINAL_SCREEN_ALTERNATE;
}

auto terminal::revision() const -> std::uint64_t {
  return _impl->revision_;
}

auto terminal::bracketed_paste() const -> bool {
  auto config = GhosttyTerminalModeConfig{.mode = GHOSTTY_MODE_BRACKETED_PASTE, .value = false};
  ghostty_terminal_get(_impl->handle_, GHOSTTY_TERMINAL_DATA_MODE, &config);
  return config.value;
}

auto terminal::encode_key(std::string_view key) const -> result<std::string> {
  // Peel the modifier prefixes; what is left is the key itself. A lone `+` is the plus key.
  auto const original = std::string{key};
  auto       rest     = key;
  auto       mods     = GhosttyMods{};
  for (;;) {
    auto const plus = rest.find('+');
    if (plus == std::string_view::npos || plus == 0 || plus + 1 == rest.size()) {
      break;
    }
    auto const prefix = lower(rest.substr(0, plus));
    if (prefix == "ctrl" || prefix == "control") {
      mods = static_cast<GhosttyMods>(mods | GHOSTTY_MODS_CTRL);
    } else if (prefix == "alt" || prefix == "meta") {
      mods = static_cast<GhosttyMods>(mods | GHOSTTY_MODS_ALT);
    } else if (prefix == "shift") {
      mods = static_cast<GhosttyMods>(mods | GHOSTTY_MODS_SHIFT);
    } else {
      return std::unexpected(rejected(std::format("unknown key modifier in '{}'", original)));
    }
    rest.remove_prefix(plus + 1);
  }

  auto code = GHOSTTY_KEY_UNIDENTIFIED;
  auto text = std::string{};
  auto base = std::uint32_t{};
  if (auto const named = named_key(lower(rest)); named.has_value()) {
    code = *named;
    if (code == GHOSTTY_KEY_SPACE) {
      text = " ";
      base = ' ';
    }
  } else if (rest.size() == 1 && static_cast<unsigned char>(rest.front()) >= 0x20 &&
             static_cast<unsigned char>(rest.front()) < 0x7f) {
    auto const c = rest.front();
    text         = std::string{c};
    base         = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(c)));
    if (c >= 'A' && c <= 'Z' && (mods & (GHOSTTY_MODS_CTRL | GHOSTTY_MODS_ALT)) == 0) {
      mods = static_cast<GhosttyMods>(mods | GHOSTTY_MODS_SHIFT);
    }
    if (base >= 'a' && base <= 'z') {
      code = static_cast<GhosttyKey>(GHOSTTY_KEY_A + (base - 'a'));
    } else if (base >= '0' && base <= '9') {
      code = static_cast<GhosttyKey>(GHOSTTY_KEY_DIGIT_0 + (base - '0'));
    }
  } else {
    return std::unexpected(rejected(std::format("unknown key '{}'", original)));
  }

  auto encoder = GhosttyKeyEncoder{};
  auto event   = GhosttyKeyEvent{};
  if (ghostty_key_encoder_new(nullptr, &encoder) != GHOSTTY_SUCCESS) {
    return std::unexpected(rejected("libghostty-vt: ghostty_key_encoder_new failed"));
  }
  if (ghostty_key_event_new(nullptr, &event) != GHOSTTY_SUCCESS) {
    ghostty_key_encoder_free(encoder);
    return std::unexpected(rejected("libghostty-vt: ghostty_key_event_new failed"));
  }
  ghostty_key_encoder_set_from_terminal(encoder, _impl->handle_);
  // Alt sends an escape prefix, as xterm-style terminals do by default; the library's own default is off.
  auto const alt_prefix = true;
  ghostty_key_encoder_set(encoder, GHOSTTY_KEY_ENCODER_OPT_ALT_ESC_PREFIX, &alt_prefix);
  // The alt asked for is a real alt key, not macOS's option key that composes characters.
  auto const option_as_alt = GHOSTTY_OPTION_AS_ALT_TRUE;
  ghostty_key_encoder_set(encoder, GHOSTTY_KEY_ENCODER_OPT_MACOS_OPTION_AS_ALT, &option_as_alt);
  ghostty_key_event_set_action(event, GHOSTTY_KEY_ACTION_PRESS);
  ghostty_key_event_set_key(event, code);
  ghostty_key_event_set_mods(event, mods);
  if (base != 0) {
    ghostty_key_event_set_unshifted_codepoint(event, base);
  }
  // Text goes with every key but a ctrl one, where the encoder derives the control byte from the key itself.
  if (!text.empty() && (mods & GHOSTTY_MODS_CTRL) == 0) {
    ghostty_key_event_set_utf8(event,
                               GhosttyString{.ptr = reinterpret_cast<std::uint8_t const*>(text.data()), .len = text.size()});
  }

  auto out     = std::string(64, '\0');
  auto written = std::size_t{};
  auto status  = ghostty_key_encoder_encode(encoder, event, reinterpret_cast<std::uint8_t*>(out.data()), out.size(), &written);
  if (status == GHOSTTY_OUT_OF_SPACE) {
    out.assign(written, '\0');
    status = ghostty_key_encoder_encode(encoder, event, reinterpret_cast<std::uint8_t*>(out.data()), out.size(), &written);
  }
  ghostty_key_event_free(event);
  ghostty_key_encoder_free(encoder);
  if (status != GHOSTTY_SUCCESS) {
    return std::unexpected(failure("ghostty_key_encoder_encode", status));
  }
  out.resize(written);
  return out;
}

auto terminal::take_replies() -> std::string {
  return std::exchange(_impl->replies_, {});
}

auto terminal::take_signals() -> std::vector<signal> {
  return std::exchange(_impl->signals_, {});
}

void terminal::set_replies_enabled(bool enabled) {
  _impl->replies_enabled_ = enabled;
}

} // namespace impulsor::session::vt
/// @endcond
