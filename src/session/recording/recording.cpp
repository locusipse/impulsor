/// @file
/// @brief Encodes asciicast v3 streams and replays output and resizes through the terminal emulator.
module;

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <glaze/json.hpp>
#include <sys/stat.h>
#include <unistd.h>

module impulsor.session.recording;

import impulsor.session;
import impulsor.session.vt;
import std;

/// @cond internal
namespace impulsor::session::recording {
namespace {

using micros = std::chrono::microseconds;
using node   = glz::generic;

constexpr auto micros_per_second = 1'000'000;
constexpr auto max_line_bytes    = std::size_t{4} * 1024 * 1024;
constexpr auto max_visible_cells = std::uint64_t{1024} * 1024;
constexpr auto replacement       = std::string_view{"\xef\xbf\xbd"};

struct json_read_options : glz::opts {
  bool validate_trailing_whitespace{true};
};
struct json_write_options : glz::opts {
  bool escape_control_characters{true};
};

auto failure(error_kind kind, std::string message) -> std::unexpected<error> {
  return std::unexpected(error{.kind_ = kind, .code_ = {}, .message_ = std::move(message)});
}

auto format_failure(std::size_t line, std::string_view message) -> std::unexpected<error> {
  return failure(error_kind::protocol, std::format("asciicast v3 line {}: {}", line, message));
}

auto file_failure(std::filesystem::path const& path, int code) -> std::unexpected<error> {
  return failure(error_kind::rejected,
                 std::format("cannot create recording {}: {}", path.string(), std::generic_category().message(code)));
}

// The descriptor keeps the file's inode alive during rollback. Leave a replacement or symlink alone.
void remove_provisional(std::filesystem::path const& path, int fd) noexcept {
  struct stat opened{};
  struct stat current{};
  if (::fstat(fd, &opened) == 0 && ::lstat(path.c_str(), &current) == 0 && opened.st_dev == current.st_dev &&
      opened.st_ino == current.st_ino) {
    static_cast<void>(::unlink(path.c_str()));
  }
}

auto parse_dimension(std::string_view text) -> std::uint16_t {
  if (text.empty()) {
    return 0;
  }
  auto value             = std::uint16_t{};
  auto const [end, code] = std::from_chars(text.data(), text.data() + text.size(), value);
  return code == std::errc{} && end == text.data() + text.size() ? value : 0;
}

auto parse_size(std::string_view text) -> size {
  auto const split = text.find('x');
  if (split == std::string_view::npos) {
    return {.cols_ = 0, .rows_ = 0};
  }
  return {.cols_ = parse_dimension(text.substr(0, split)), .rows_ = parse_dimension(text.substr(split + 1))};
}

auto code_for(event_kind kind) -> std::string_view {
  switch (kind) {
  case event_kind::output:
    return "o";
  case event_kind::resized:
    return "r";
  case event_kind::exited:
    return "x";
  case event_kind::screen_changed:
    return "screen_changed";
  case event_kind::idle:
    return "idle";
  case event_kind::matched:
    return "matched";
  case event_kind::bell:
    return "bell";
  case event_kind::title:
    return "title";
  case event_kind::query:
    return "query";
  case event_kind::input:
    return {};
  }
  return {};
}

auto byte(std::string_view bytes, std::size_t at) -> unsigned char {
  return static_cast<unsigned char>(bytes[at]);
}

auto utf8_width(unsigned char lead) -> std::size_t {
  if (lead < 0x80) {
    return 1;
  }
  if (lead >= 0xc2 && lead <= 0xdf) {
    return 2;
  }
  if (lead >= 0xe0 && lead <= 0xef) {
    return 3;
  }
  if (lead >= 0xf0 && lead <= 0xf4) {
    return 4;
  }
  return 0;
}

auto utf8_continuation(unsigned char lead, unsigned char next, std::size_t offset) -> bool {
  if (next < 0x80 || next > 0xbf) {
    return false;
  }
  if (offset != 1) {
    return true;
  }
  // Exclude overlong encodings, surrogate code points, and values above U+10FFFF.
  return !(lead == 0xe0 && next < 0xa0) && !(lead == 0xed && next > 0x9f) && !(lead == 0xf0 && next < 0x90) &&
         !(lead == 0xf4 && next > 0x8f);
}

// Return valid UTF-8, replacing malformed sequences and retaining a partial suffix if more bytes can follow.
auto clean_utf8(std::string_view bytes, std::string* pending = nullptr) -> std::string {
  auto cleaned = std::string{};
  cleaned.reserve(bytes.size());
  for (std::size_t at = 0; at < bytes.size();) {
    auto const lead  = byte(bytes, at);
    auto const width = utf8_width(lead);
    auto       count = std::size_t{1};
    while (count < width && count < bytes.size() - at && utf8_continuation(lead, byte(bytes, at + count), count)) {
      ++count;
    }
    if (width == count) {
      cleaned += bytes.substr(at, width);
    } else if (width > count && count == bytes.size() - at && pending != nullptr) {
      pending->assign(bytes.substr(at));
      break;
    } else {
      cleaned += replacement;
    }
    at += count;
  }
  return cleaned;
}

auto header(size dimensions) -> std::string {
  return std::format("{{\"version\":3,\"term\":{{\"cols\":{},\"rows\":{},\"type\":\"xterm-256color\"}}}}\n", dimensions.cols_,
                     dimensions.rows_);
}

auto dimension_of(node::object_t const& term, std::string_view key) -> std::uint16_t {
  auto const it = term.find(std::string{key});
  if (it == term.end() || !it->second.is_number()) {
    return 0;
  }
  auto const value = it->second.get_number();
  if (!std::isfinite(value) || value < 1 || value > std::numeric_limits<std::uint16_t>::max() || std::floor(value) != value) {
    return 0;
  }
  return static_cast<std::uint16_t>(value);
}

auto read_line(std::istream& stream, std::span<char> buffer, std::size_t number) -> result<std::optional<std::string_view>> {
  try {
    stream.getline(buffer.data(), static_cast<std::streamsize>(buffer.size()));
  } catch (std::ios_base::failure const&) {
    // A stream may be configured to throw at EOF. Its flags still distinguish a final line, EOF, and failure.
  }
  auto const count = static_cast<std::size_t>(stream.gcount());
  if (stream.bad()) {
    return failure(error_kind::rejected, "cannot read the asciicast recording");
  }
  if (stream.eof() && count == 0) {
    return std::nullopt;
  }
  if (stream.fail()) {
    if (count == buffer.size() - 1) {
      return format_failure(number, "line exceeds 4 MiB");
    }
    return failure(error_kind::rejected, "cannot read the asciicast recording");
  }
  auto const length = stream.eof() ? count : count - 1;
  return std::string_view{buffer.data(), length};
}

auto read_header(std::string_view text) -> result<size> {
  auto parsed = node{};
  if (glz::read<json_read_options{}>(parsed, text) || !parsed.is_object()) {
    return format_failure(1, "expected a header object");
  }
  auto const& fields  = parsed.get_object();
  auto const  version = fields.find("version");
  auto const  term    = fields.find("term");
  if (version == fields.end() || !version->second.is_number() || version->second.get_number() != 3) {
    return format_failure(1, "expected version 3");
  }
  if (term == fields.end() || !term->second.is_object()) {
    return format_failure(1, "expected terminal dimensions");
  }
  auto const& dimensions = term->second.get_object();
  auto const  initial    = size{.cols_ = dimension_of(dimensions, "cols"), .rows_ = dimension_of(dimensions, "rows")};
  if (!recorder::supports_size(initial)) {
    return format_failure(1, "unsupported terminal dimensions");
  }
  return initial;
}

constexpr auto max_literals      = std::size_t{32};
constexpr auto max_literal_bytes = std::size_t{64} * 1024;
constexpr auto redacted          = std::string_view{"[redacted]"};

auto budget_error() -> error {
  return {.kind_    = error_kind::rejected,
          .code_    = "recording_limit",
          .message_ = "asciicast recording exceeds its encoded byte limit"};
}

// Delay at most one longest literal so no byte is written before all matches that can cover it are known.
class literal_filter {
  struct rule {
    std::string              needle_;
    std::vector<std::size_t> fallback_;
    std::size_t              matched_{};

    explicit rule(std::string const& literal) : needle_(literal), fallback_(needle_.size()) {
      for (auto at = std::size_t{1}; at < needle_.size(); ++at) {
        fallback_[at] = advance(fallback_[at - 1], needle_[at]);
      }
    }

    auto advance(std::size_t progress, char next) const -> std::size_t {
      while (progress != 0 && needle_[progress] != next) {
        progress = fallback_[progress - 1];
      }
      return needle_[progress] == next ? progress + 1 : progress;
    }

    auto observe(char next) -> std::size_t {
      matched_ = advance(matched_, next);
      if (matched_ != needle_.size()) {
        return 0;
      }
      matched_ = fallback_.back();
      return needle_.size();
    }
  };

  struct interval {
    std::size_t begin_;
    std::size_t end_;
  };

  std::vector<rule>    _rules;
  std::deque<char>     _pending;
  std::deque<interval> _matches;
  std::size_t          _longest{};
  std::size_t          _seen{};
  std::size_t          _sent{};
  bool                 _in_replacement{};

  void mark_suffix(std::size_t length) {
    if (length == 0) {
      return;
    }
    auto begin = _seen - length;
    while (!_matches.empty() && _matches.back().end_ >= begin) {
      begin = std::min(begin, _matches.back().begin_);
      _matches.pop_back();
    }
    _matches.push_back({.begin_ = begin, .end_ = _seen});
  }

  void release_byte(std::string& out) {
    auto const covered = !_matches.empty() && _matches.front().begin_ <= _sent;
    if (!covered) {
      out += _pending.front();
    } else if (!_in_replacement) {
      out += redacted;
    }
    _in_replacement = covered;
    _pending.pop_front();
    ++_sent;
    if (!_matches.empty() && _matches.front().end_ == _sent) {
      _matches.pop_front();
    }
  }

public:
  explicit literal_filter(std::vector<std::string> const& literals) {
    _rules.reserve(literals.size());
    for (auto const& value : literals) {
      _rules.emplace_back(value);
      _longest = std::max(_longest, value.size());
    }
  }

  auto consume(std::string_view bytes) -> std::string {
    auto out = std::string{};
    out.reserve(bytes.size());
    for (auto const next : bytes) {
      _pending.push_back(next);
      ++_seen;
      auto longest_match = std::size_t{};
      for (auto& rule : _rules) {
        longest_match = std::max(longest_match, rule.observe(next));
      }
      mark_suffix(longest_match);
      if (_pending.size() == _longest) {
        release_byte(out);
      }
    }
    return out;
  }

  auto finish() -> std::string {
    if (_pending.empty()) {
      return {};
    }
    // The stream may have stopped midway through a protected literal. Also remove that final prefix.
    auto longest_prefix = std::size_t{};
    for (auto const& rule : _rules) {
      longest_prefix = std::max(longest_prefix, rule.matched_);
    }
    mark_suffix(longest_prefix);
    auto out = std::string{};
    out.reserve(_pending.size());
    while (!_pending.empty()) {
      release_byte(out);
    }
    return out;
  }
};

auto valid_literals(std::vector<std::string> const& literals) -> bool {
  if (literals.empty() || literals.size() > max_literals) {
    return false;
  }
  auto remaining = max_literal_bytes;
  for (auto const& literal : literals) {
    if (literal.empty() || literal.size() > remaining) {
      return false;
    }
    remaining -= literal.size();
  }
  return true;
}

} // namespace

struct recorder::impl {
  using file = std::unique_ptr<std::FILE, decltype(&std::fclose)>;

  std::ostream*                 stream_{};
  file                          owned_{nullptr, &std::fclose};
  std::filesystem::path         provisional_path_;
  std::optional<error>          write_error_;
  std::optional<std::size_t>    max_bytes_;
  std::size_t                   bytes_written_{};
  std::optional<literal_filter> filter_;
  std::string                   utf8_suffix_;
  micros                        last_write_{};
  micros                        last_event_{};
  bool                          exited_{};
  bool                          finished_{};

  static auto make(std::optional<recording_policy> const& policy, std::size_t header_bytes) -> result<std::unique_ptr<impl>> {
    auto state = std::make_unique<impl>();
    if (policy) {
      if (policy->max_bytes_ < header_bytes) {
        return std::unexpected(budget_error());
      }
      if (policy->keep_output_) {
        if (!valid_literals(policy->redact_)) {
          return failure(error_kind::rejected,
                         "keeping terminal output requires 1 to 32 nonempty literals totaling at most 64 KiB");
        }
        state->filter_.emplace(policy->redact_);
      }
      state->max_bytes_ = policy->max_bytes_;
    }
    return state;
  }

  ~impl() {
    if (owned_ && !provisional_path_.empty()) {
      remove_provisional(provisional_path_, ::fileno(owned_.get()));
    }
  }

  auto fail(std::string message = "cannot write the asciicast recording") -> result<void> {
    if (!write_error_) {
      write_error_ = error{.kind_ = error_kind::rejected, .code_ = {}, .message_ = std::move(message)};
    }
    return std::unexpected(*write_error_);
  }

  auto write(std::string_view line) -> result<void> {
    if (max_bytes_ && line.size() > *max_bytes_ - bytes_written_) {
      write_error_ = budget_error();
      return std::unexpected(*write_error_);
    }
    if (stream_ != nullptr) {
      try {
        stream_->write(line.data(), static_cast<std::streamsize>(line.size()));
        if (!*stream_) {
          return fail();
        }
      } catch (std::ios_base::failure const&) {
        return fail();
      }
    } else if (std::fwrite(line.data(), 1, line.size(), owned_.get()) != line.size()) {
      return fail();
    }
    if (max_bytes_) {
      bytes_written_ += line.size();
    }
    return {};
  }

  auto flush() -> result<void> {
    if (stream_ != nullptr) {
      try {
        stream_->flush();
        return *stream_ ? result<void>{} : fail();
      } catch (std::ios_base::failure const&) {
        return fail();
      }
    }
    return std::fclose(owned_.release()) == 0 ? result<void>{} : fail();
  }

  auto event(std::string_view code, std::string_view data, micros elapsed) -> result<void> {
    if (data.size() > max_line_bytes) {
      return fail("asciicast recording line exceeds 4 MiB");
    }
    auto quoted = glz::write<json_write_options{}>(data);
    if (!quoted) {
      return fail();
    }
    if (code.size() > 1) {
      // Use a single extension code so players that represent event codes as one character keep the metadata intact.
      auto const payload = std::format("{{\"kind\":\"{}\",\"data\":{}}}", code, *quoted);
      quoted             = glz::write<json_write_options{}>(payload);
      if (!quoted) {
        return fail();
      }
      code = "p";
    }
    auto const delta = (elapsed - last_write_).count();
    auto const line  = std::format("[{}.{:06},\"{}\",{}]\n", delta / micros_per_second, delta % micros_per_second, code, *quoted);
    if (line.size() - 1 > max_line_bytes) {
      return fail("asciicast recording line exceeds 4 MiB");
    }
    auto const result = write(line);
    if (result) {
      last_write_ = elapsed;
    }
    return result;
  }

  auto output(std::string_view bytes, micros elapsed) -> result<void> {
    auto combined = std::exchange(utf8_suffix_, {});
    combined += bytes;
    auto const valid = clean_utf8(combined, &utf8_suffix_);
    if (valid.empty()) {
      return {};
    }
    return event("o", valid, elapsed);
  }

  auto record_output(std::string_view bytes, micros elapsed) -> result<void> {
    if (filter_) {
      return output(filter_->consume(bytes), elapsed);
    }
    return output(bytes, elapsed);
  }

  auto flush_output(micros elapsed) -> result<void> {
    if (filter_) {
      if (auto tail = output(filter_->finish(), elapsed); !tail) {
        return tail;
      }
    }
    if (utf8_suffix_.empty()) {
      return {};
    }
    utf8_suffix_.clear();
    return event("o", replacement, elapsed);
  }
};

recorder::recorder(std::unique_ptr<impl> state) noexcept : _impl(std::move(state)) {
}

recorder::recorder(recorder&& other) noexcept                    = default;
auto recorder::operator=(recorder&& other) noexcept -> recorder& = default;
recorder::~recorder()                                            = default;

auto recorder::supports_size(size dimensions) noexcept -> bool {
  return dimensions.cols_ > 0 && dimensions.rows_ > 0 &&
         static_cast<std::uint64_t>(dimensions.cols_) * dimensions.rows_ <= max_visible_cells;
}

auto recorder::create(std::ostream& stream, size dimensions, std::optional<recording_policy> const& policy) -> result<recorder> {
  if (!supports_size(dimensions)) {
    return format_failure(1, "unsupported terminal dimensions");
  }
  auto const first = header(dimensions);
  auto       state = impl::make(policy, first.size());
  if (!state) {
    return std::unexpected(std::move(state.error()));
  }
  (*state)->stream_ = &stream;
  if (auto written = (*state)->write(first); !written) {
    return std::unexpected(std::move(written.error()));
  }
  return recorder{std::move(*state)};
}

auto recorder::create(std::filesystem::path const& path, size dimensions, std::optional<recording_policy> const& policy)
    -> result<recorder> {
  if (!supports_size(dimensions)) {
    return format_failure(1, "unsupported terminal dimensions");
  }
  auto const first    = header(dimensions);
  auto       prepared = impl::make(policy, first.size());
  if (!prepared) {
    return std::unexpected(std::move(prepared.error()));
  }
  auto state               = std::move(*prepared);
  auto ec                  = std::error_code{};
  state->provisional_path_ = std::filesystem::absolute(path, ec);
  if (ec) {
    return file_failure(path, ec.value());
  }
  auto const fd = ::open(state->provisional_path_.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  if (fd < 0) {
    return file_failure(path, errno);
  }
  state->owned_.reset(::fdopen(fd, "wb"));
  if (!state->owned_) {
    auto const code = errno;
    remove_provisional(state->provisional_path_, fd);
    ::close(fd);
    return file_failure(path, code);
  }
  if (auto written = state->write(first); !written) {
    return std::unexpected(std::move(written.error()));
  }
  // Detect write failures at spawn time, including a file system that is already full.
  if (std::fflush(state->owned_.get()) != 0) {
    return file_failure(path, errno);
  }
  return recorder{std::move(state)};
}

auto recorder::append(event_kind kind, std::string_view data, micros elapsed) -> result<void> {
  if (auto state = status(); !state) {
    return state;
  }
  if (_impl->finished_ || _impl->exited_) {
    return failure(error_kind::rejected, "the asciicast recording has ended");
  }
  if (elapsed < _impl->last_event_) {
    return failure(error_kind::rejected, "asciicast recording times must be nondecreasing");
  }
  auto code = code_for(kind);
  if (_impl->max_bytes_) {
    switch (kind) {
    case event_kind::title:
    case event_kind::query:
    case event_kind::matched:
      code = {};
      break;
    case event_kind::output:
      if (!_impl->filter_) {
        code = {};
      }
      break;
    case event_kind::bell:
    case event_kind::idle:
    case event_kind::screen_changed:
      data = {};
      break;
    case event_kind::resized:
    case event_kind::exited:
    case event_kind::input:
      break;
    }
  }
  if (code.empty()) {
    _impl->provisional_path_.clear();
    _impl->last_event_ = elapsed;
    return {};
  }
  if (kind == event_kind::resized && !supports_size(parse_size(data))) {
    return failure(error_kind::rejected, "unsupported asciicast resize dimensions");
  }
  if (kind == event_kind::exited) {
    if (data.empty()) {
      return failure(error_kind::rejected, "invalid asciicast exit status");
    }
    auto value           = 0;
    auto const [end, ec] = std::from_chars(data.data(), data.data() + data.size(), value);
    if (ec != std::errc{} || end != data.data() + data.size()) {
      return failure(error_kind::rejected, "invalid asciicast exit status");
    }
    if (auto flushed = _impl->flush_output(elapsed); !flushed) {
      return flushed;
    }
  }
  _impl->provisional_path_.clear();
  _impl->last_event_ = elapsed;
  if (kind == event_kind::output) {
    return _impl->record_output(data, elapsed);
  }
  auto written = _impl->event(code, clean_utf8(data), elapsed);
  if (written && kind == event_kind::exited) {
    _impl->exited_ = true;
  }
  return written;
}

auto recorder::finish(micros elapsed) -> result<void> {
  if (_impl->finished_) {
    return status();
  }
  if (elapsed < _impl->last_event_) {
    return failure(error_kind::rejected, "asciicast recording times must be nondecreasing");
  }
  _impl->provisional_path_.clear();
  _impl->finished_ = true;
  if (!_impl->write_error_) {
    static_cast<void>(_impl->flush_output(elapsed));
  }
  static_cast<void>(_impl->flush());
  return status();
}

auto recorder::status() const -> result<void> {
  return _impl->write_error_ ? result<void>{std::unexpected(*_impl->write_error_)} : result<void>{};
}

auto replay(std::istream& stream, std::optional<micros> until) -> result<snapshot> {
  if (until && *until < micros::zero()) {
    return failure(error_kind::rejected, "asciicast replay duration cannot be negative");
  }

  auto buffer = std::vector<char>(max_line_bytes + 1);
  auto first  = read_line(stream, buffer, 1);
  if (!first) {
    return std::unexpected(std::move(first.error()));
  }
  if (!*first) {
    return format_failure(1, "cannot read the header");
  }
  auto dimensions = read_header(**first);
  if (!dimensions) {
    return std::unexpected(std::move(dimensions.error()));
  }
  auto term = vt::terminal::create(*dimensions);
  if (!term) {
    return std::unexpected(std::move(term.error()));
  }
  term->set_replies_enabled(false);

  auto elapsed = static_cast<long double>(0);
  for (auto line_number = std::size_t{2};; ++line_number) {
    auto line = read_line(stream, buffer, line_number);
    if (!line) {
      return std::unexpected(std::move(line.error()));
    }
    if (!*line) {
      break;
    }
    if ((**line).starts_with('#')) {
      continue;
    }
    auto parsed = node{};
    if (glz::read<json_read_options{}>(parsed, **line) || !parsed.is_array()) {
      return format_failure(line_number, "expected an event array");
    }
    auto const& values = parsed.get_array();
    if (values.size() != 3 || !values[0].is_number() || !values[1].is_string() || !values[2].is_string()) {
      return format_failure(line_number, "expected a delay, event code, and string data");
    }
    auto const interval = values[0].get_number();
    if (!std::isfinite(interval) || interval < 0) {
      return format_failure(line_number, "invalid event delay");
    }
    elapsed += static_cast<long double>(interval) * micros_per_second;
    if (until && std::round(elapsed) > static_cast<long double>(until->count())) {
      break;
    }
    auto const& code = values[1].get<std::string>();
    auto const& data = values[2].get<std::string>();
    if (code == "o") {
      auto const valid = clean_utf8(data);
      if (valid != data) {
        return format_failure(line_number, "invalid UTF-8 output");
      }
      term->write(data);
      static_cast<void>(term->take_signals());
    } else if (code == "r") {
      auto const resized = parse_size(data);
      if (!recorder::supports_size(resized)) {
        return format_failure(line_number, "unsupported resize dimensions");
      }
      if (auto applied = term->resize(resized); !applied) {
        return std::unexpected(std::move(applied.error()));
      }
      *dimensions = resized;
    }
  }
  auto title = term->title();
  return snapshot{.session_id_       = {},
                  .text_             = term->text(),
                  .revision_         = term->revision(),
                  .size_             = *dimensions,
                  .cursor_           = term->cursor(),
                  .title_            = title.empty() ? std::nullopt : std::optional{std::move(title)},
                  .alternate_screen_ = term->alternate_screen()};
}

auto replay(std::filesystem::path const& path, std::optional<micros> until) -> result<snapshot> {
  auto stream = std::ifstream{path, std::ios::binary};
  if (!stream) {
    return failure(error_kind::rejected, std::format("cannot open recording {}", path.string()));
  }
  return replay(stream, until);
}

} // namespace impulsor::session::recording
/// @endcond
