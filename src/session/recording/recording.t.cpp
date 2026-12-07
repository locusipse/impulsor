// The asciicast v3 wire format, UTF-8 across read boundaries, and replay through libghostty-vt.
#include <catch2/catch_test_macros.hpp>
#include <glaze/json.hpp>

import impulsor.session;
import impulsor.session.recording;
import std;

namespace {

namespace session   = impulsor::session;
namespace recording = impulsor::session::recording;
using namespace std::chrono_literals;

auto json_lines(std::string const& text) -> std::vector<glz::generic> {
  auto lines   = std::istringstream{text};
  auto records = std::vector<glz::generic>{};
  for (std::string line; std::getline(lines, line);) {
    auto value = glz::generic{};
    CAPTURE(line);
    REQUIRE_FALSE(glz::read_json(value, line));
    records.push_back(std::move(value));
  }
  return records;
}

auto field(glz::generic const& value, std::string_view name) -> glz::generic const& {
  REQUIRE(value.is_object());
  auto const found = value.get_object().find(name);
  REQUIRE(found != value.get_object().end());
  return found->second;
}

auto event_data(glz::generic const& value, double interval, std::string_view code) -> std::string const& {
  REQUIRE(value.is_array());
  auto const& values = value.get_array();
  REQUIRE(values.size() == 3);
  REQUIRE(values[0].is_number());
  REQUIRE(values[1].is_string());
  REQUIRE(values[2].is_string());
  CHECK(values[0].get_number() == interval);
  CHECK(values[1].get_string() == code);
  return values[2].get_string();
}

// A hand-authored v3 recording. The extension and the input payload are intentionally visible-looking text.
constexpr auto external_cast = R"cast({"version":3,"term":{"cols":8,"rows":3,"type":"xterm-256color"},"extension":true}
[0.125,"o","old\r"]
# intervals continue across a comment and an extension event
[0.125,"future-extension","do not draw"]
[0.125,"i","do not echo"]
[0.125,"o","\u001b[Knew\u001b[6n"]
[0.125,"r","16x4"]
[0.125,"o","\u001b[4;12H!"]
[0.125,"x","0"]
)cast";

} // namespace

TEST_CASE("a cast uses v3 metadata and intervals between written events", "[recording]") {
  auto bytes = std::ostringstream{};
  auto cast  = recording::recorder::create(bytes, {.cols_ = 80, .rows_ = 24});
  REQUIRE(cast.has_value());
  REQUIRE(cast->append(session::event_kind::output, "\x1b[31mred\x1b[0m\r\n", 125ms).has_value());
  REQUIRE(cast->append(session::event_kind::input, "sensitive test input", 250ms).has_value());
  REQUIRE(cast->append(session::event_kind::screen_changed, "", 375ms).has_value());
  REQUIRE(cast->append(session::event_kind::resized, "90x30", 500ms).has_value());
  REQUIRE(cast->append(session::event_kind::exited, "7", 750ms).has_value());
  REQUIRE(cast->finish(750ms).has_value());

  auto const records = json_lines(bytes.str());
  REQUIRE(records.size() == 5);
  auto const& header = records.front();
  CHECK(field(header, "version").get_number() == 3.0);
  auto const& term = field(header, "term");
  CHECK(field(term, "cols").get_number() == 80.0);
  CHECK(field(term, "rows").get_number() == 24.0);
  CHECK(event_data(records[1], 0.125, "o") == "\x1b[31mred\x1b[0m\r\n");
  auto metadata = glz::generic{};
  REQUIRE_FALSE(glz::read_json(metadata, event_data(records[2], 0.250, "p")));
  CHECK(field(metadata, "kind").get_string() == "screen_changed");
  CHECK(field(metadata, "data").get_string().empty());
  CHECK(event_data(records[3], 0.125, "r") == "90x30");
  CHECK(event_data(records[4], 0.250, "x") == "7");
}

TEST_CASE("a UTF-8 character survives a PTY read boundary and a custom event", "[recording]") {
  auto bytes = std::ostringstream{};
  auto cast  = recording::recorder::create(bytes, {});
  REQUIRE(cast.has_value());
  REQUIRE(cast->append(session::event_kind::output, "euro \xe2\x82", 10ms).has_value());
  REQUIRE(cast->append(session::event_kind::bell, "", 20ms).has_value());
  REQUIRE(cast->append(session::event_kind::output, "\xac\r\n", 30ms).has_value());
  REQUIRE(cast->finish(30ms).has_value());

  auto const wire = bytes.str();
  CHECK(wire.contains("bell"));
  auto       input = std::istringstream{wire};
  auto const frame = recording::replay(input);
  REQUIRE(frame.has_value());
  CHECK(frame->text_ == "euro \xe2\x82\xac");
}

TEST_CASE("malformed PTY bytes do not invalidate the rest of a cast", "[recording]") {
  auto bytes = std::ostringstream{};
  auto cast  = recording::recorder::create(bytes, {});
  REQUIRE(cast.has_value());
  REQUIRE(cast->append(session::event_kind::output, "kept \xff okay \xe2", 10ms).has_value());
  REQUIRE(cast->finish(30ms).has_value());

  auto const wire = bytes.str();
  CHECK_FALSE(wire.contains('\xff'));
  auto       input = std::istringstream{wire};
  auto const frame = recording::replay(input);
  REQUIRE(frame.has_value());
  CHECK(frame->text_.contains("kept "));
  CHECK(frame->text_.contains(" okay"));
}

TEST_CASE("replay uses the initial size, cumulative delays, and subsequent resize", "[recording]") {
  auto       before_resize = std::istringstream{external_cast};
  auto const early         = recording::replay(before_resize, 550ms);
  REQUIRE(early.has_value());
  REQUIRE(early->size_.has_value());
  CHECK(early->size_->cols_ == 8);
  CHECK(early->size_->rows_ == 3);
  CHECK(early->text_ == "new");

  auto       full = std::istringstream{external_cast};
  auto const end  = recording::replay(full);
  REQUIRE(end.has_value());
  REQUIRE(end->size_.has_value());
  CHECK(end->size_->cols_ == 16);
  CHECK(end->size_->rows_ == 4);
  CHECK(end->text_ == "new\n\n\n           !");
  REQUIRE(end->cursor_.has_value());
  CHECK(end->cursor_->x_ == 12);
  CHECK(end->cursor_->y_ == 3);
}

TEST_CASE("replay rejects a bad header, incomplete event, or invalid resize", "[recording]") {
  auto const rejected = [](std::string_view text) {
    auto stream = std::istringstream{std::string{text}};
    CHECK_FALSE(recording::replay(stream).has_value());
  };
  rejected(R"({"version":2,"width":8,"height":3})");
  rejected(R"({"version":3,"term":{"cols":0,"rows":3}})");
  rejected(R"({"version":3,"term":{"cols":8,"rows":3}}
[0.125,"o"])");
  rejected(R"({"version":3,"term":{"cols":8,"rows":3}}
[0.125,"r","100x0"])");
  rejected(R"({"version":3,"term":{"cols":8,"rows":3}}
[-0.125,"o","invalid time"])");
}

TEST_CASE("a recorder reports a failed destination stream", "[recording]") {
  auto bytes = std::ostringstream{};
  bytes.setstate(std::ios::badbit);
  CHECK_FALSE(recording::recorder::create(bytes, {}).has_value());
}

TEST_CASE("recording and replay bound terminal allocation and event size", "[recording]") {
  auto bytes = std::ostringstream{};
  CHECK_FALSE(recording::recorder::create(bytes, {.cols_ = 65535, .rows_ = 65535}).has_value());

  auto header = std::istringstream{R"({"version":3,"term":{"cols":65535,"rows":65535}})"};
  CHECK_FALSE(recording::replay(header).has_value());
  auto resize = std::istringstream{R"({"version":3,"term":{"cols":8,"rows":3}}
[0.125,"r","65535x65535"]
)"};
  CHECK_FALSE(recording::replay(resize).has_value());

  auto payload = std::string(4U * 1024U * 1024U, 'x');
  auto line    = std::string{R"({"version":3,"term":{"cols":8,"rows":3}}
[0.125,"o",")"};
  line += payload;
  line += "\"]\n";
  auto source = std::istringstream{std::move(line)};
  CHECK_FALSE(recording::replay(source).has_value());

  auto cast = recording::recorder::create(bytes, {});
  REQUIRE(cast.has_value());
  CHECK_FALSE(cast->append(session::event_kind::output, payload, 125ms).has_value());
}

TEST_CASE("guarded recording redacts split and overlapping literals before writing", "[recording][policy]") {
  using enum session::event_kind;
  auto wire = std::ostringstream{};
  auto cast = recording::recorder::create(
      wire, {},
      session::recording_policy{
          .max_bytes_ = 8192, .keep_output_ = true, .redact_ = {"alpha-secret", "secret-tail", "private-literal"}});
  REQUIRE(cast.has_value());
  REQUIRE(cast->append(output, "before alpha-se", 10ms).has_value());
  REQUIRE(cast->append(title, "a private title", 11ms).has_value());
  REQUIRE(cast->append(output, "cret-ta", 20ms).has_value());
  REQUIRE(cast->append(matched, "a private watch pattern", 21ms).has_value());
  REQUIRE(cast->append(output, "il between private-li", 30ms).has_value());
  REQUIRE(cast->append(query, "a private terminal response", 40ms).has_value());
  REQUIRE(cast->append(exited, "0", 50ms).has_value());
  REQUIRE(cast->finish(50ms).has_value());

  auto const bytes = wire.str();
  CHECK_FALSE(bytes.contains("alpha"));
  CHECK_FALSE(bytes.contains("secret"));
  CHECK_FALSE(bytes.contains("tail"));
  CHECK_FALSE(bytes.contains("private"));
  auto replay_input = std::istringstream{bytes};
  auto state        = recording::replay(replay_input);
  REQUIRE(state.has_value());
  CHECK(state->text_ == "before [redacted] between [redacted]");
}

TEST_CASE("guarded recordings can omit terminal data while retaining safe metadata", "[recording][policy]") {
  using enum session::event_kind;
  auto wire = std::ostringstream{};
  auto cast = recording::recorder::create(wire, {}, session::recording_policy{.max_bytes_ = 8192});
  REQUIRE(cast.has_value());
  REQUIRE(cast->append(output, "unclassified output", 10ms).has_value());
  REQUIRE(cast->append(title, "unclassified title", 20ms).has_value());
  REQUIRE(cast->append(bell, "unclassified metadata", 30ms).has_value());
  REQUIRE(cast->append(resized, "90x24", 40ms).has_value());
  REQUIRE(cast->append(exited, "3", 50ms).has_value());
  REQUIRE(cast->finish(50ms).has_value());

  auto const bytes = wire.str();
  CHECK_FALSE(bytes.contains("unclassified"));
  auto const records = json_lines(bytes);
  REQUIRE(records.size() == 4);
  auto marker = glz::generic{};
  REQUIRE_FALSE(glz::read_json(marker, event_data(records[1], 0.030, "p")));
  CHECK(field(marker, "kind").get_string() == "bell");
  CHECK(field(marker, "data").get_string().empty());
  CHECK(event_data(records[2], 0.010, "r") == "90x24");
  CHECK(event_data(records[3], 0.010, "x") == "3");
}

TEST_CASE("the guarded cast stops before an encoded line would exceed the byte budget", "[recording][policy]") {
  using enum session::event_kind;
  auto policy = session::recording_policy{.max_bytes_ = 8192, .keep_output_ = true, .redact_ = {"secret"}};
  auto run    = [&](std::ostream& wire) {
    auto cast = recording::recorder::create(wire, {}, policy);
    REQUIRE(cast.has_value());
    REQUIRE(cast->append(output, "\"\\\x01\nsecret tail", 10ms).has_value());
    auto exit     = cast->append(exited, "0", 20ms);
    auto finished = cast->finish(20ms);
    CHECK(finished.has_value() == exit.has_value());
    CHECK(cast->status().has_value() == exit.has_value());
    return exit;
  };

  auto full = std::ostringstream{};
  REQUIRE(run(full).has_value());
  auto const encoded = full.str();
  REQUIRE(encoded.contains("\\u0001"));
  REQUIRE(encoded.contains("[redacted]"));
  policy.max_bytes_ = encoded.size();
  auto exact        = std::ostringstream{};
  REQUIRE(run(exact).has_value());
  CHECK(exact.str() == encoded);

  --policy.max_bytes_;
  auto limited = std::ostringstream{};
  auto missed  = run(limited);
  REQUIRE_FALSE(missed.has_value());
  CHECK(missed.error().code_ == "recording_limit");
  auto const prefix = limited.str();
  CHECK(prefix.size() <= policy.max_bytes_);
  CHECK(prefix.ends_with('\n'));
  CHECK(prefix == encoded.substr(0, encoded.rfind('\n', encoded.size() - 2) + 1));
}

TEST_CASE("invalid guarded policies cannot write a header", "[recording][policy]") {
  auto wire = std::ostringstream{};
  CHECK_FALSE(recording::recorder::create(wire, {}, session::recording_policy{.max_bytes_ = 1}).has_value());
  CHECK_FALSE(
      recording::recorder::create(wire, {}, session::recording_policy{.max_bytes_ = 8192, .keep_output_ = true}).has_value());
  CHECK_FALSE(
      recording::recorder::create(wire, {}, session::recording_policy{.max_bytes_ = 8192, .keep_output_ = true, .redact_ = {""}})
          .has_value());
  CHECK(wire.str().empty());
}
