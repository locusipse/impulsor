// The libghostty-vt wrapper: the linked version, text read back from a byte stream, the cursor, the title, the screens,
// the terminal's own replies and signals, and key encoding.
#include <catch2/catch_test_macros.hpp>

import impulsor.session;
import impulsor.session.vt;
import std;

namespace {

namespace session = impulsor::session;
namespace vt      = impulsor::session::vt;

auto make(session::size terminal_size = {}) -> vt::terminal {
  auto created = vt::terminal::create(terminal_size);
  REQUIRE(created.has_value());
  return std::move(*created);
}

} // namespace

TEST_CASE("the linked libghostty-vt is the pinned version", "[vt]") {
  CHECK(vt::library_version() == "1.0.2");
}

TEST_CASE("bytes written to a terminal read back as text", "[vt]") {
  auto terminal = make();
  terminal.write("Hello world\r\nline2");
  CHECK(terminal.text() == "Hello world\nline2");
  CHECK(terminal.text(session::read_source::visible) == "Hello world\nline2");
}

TEST_CASE("escape sequences take effect and leave no text", "[vt]") {
  auto terminal = make();
  terminal.write("Hello \x1b[1;32mworld\x1b[0m\r\nline2");
  CHECK(terminal.text() == "Hello world\nline2");
  terminal.write("\x1b[2J\x1b[Hfresh");
  CHECK(terminal.text() == "fresh");
}

TEST_CASE("a sequence split across writes is parsed as one", "[vt]") {
  auto terminal = make();
  terminal.write("a\x1b[3");
  terminal.write("1mb\x1b[0m");
  CHECK(terminal.text() == "ab");
}

TEST_CASE("the cursor follows the text and a resize keeps it", "[vt]") {
  auto terminal = make();
  terminal.write("Hello world\r\nline2");
  auto const before = terminal.cursor();
  CHECK(before.x_ == 5);
  CHECK(before.y_ == 1);
  CHECK(before.visible_);

  REQUIRE(terminal.resize({.cols_ = 100, .rows_ = 30}).has_value());
  auto const after = terminal.cursor();
  CHECK(after.x_ == 5);
  CHECK(after.y_ == 1);
  CHECK(terminal.text() == "Hello world\nline2");
}

TEST_CASE("the cursor is hidden by the program and a size of zero is refused", "[vt]") {
  auto terminal = make({.cols_ = 20, .rows_ = 5});
  terminal.write("\x1b[?25l");
  CHECK_FALSE(terminal.cursor().visible_);
  terminal.write("\x1b[?25h");
  CHECK(terminal.cursor().visible_);

  auto const refused = terminal.resize({.cols_ = 0, .rows_ = 5});
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error().kind_ == session::error_kind::rejected);
  CHECK_FALSE(vt::terminal::create({.cols_ = 80, .rows_ = 0}).has_value());
}

TEST_CASE("a moved terminal keeps its screen", "[vt]") {
  auto first = make();
  first.write("moved");
  auto second = std::move(first);
  CHECK(second.text() == "moved");
}

TEST_CASE("text reads the visible rows, not what scrolled off", "[vt]") {
  auto terminal = make({.cols_ = 20, .rows_ = 3});
  terminal.write("one\r\ntwo\r\nthree\r\nfour");
  CHECK(terminal.text() == "two\nthree\nfour");
}

TEST_CASE("recent keeps the scrollback and visible does not", "[vt]") {
  auto terminal = make({.cols_ = 20, .rows_ = 3});
  terminal.write("l1\r\nl2\r\nl3\r\nl4\r\nl5\r\nl6");
  CHECK(terminal.text(session::read_source::visible) == "l4\nl5\nl6");
  CHECK(terminal.text(session::read_source::recent) == "l1\nl2\nl3\nl4\nl5\nl6");
  CHECK(terminal.text(session::read_source::recent, 2) == "l5\nl6");
  CHECK(terminal.text(session::read_source::recent, 100) == "l1\nl2\nl3\nl4\nl5\nl6");
  CHECK(terminal.text(session::read_source::visible, 1) == "l6");
  CHECK(terminal.text(session::read_source::visible, 0).empty());
}

TEST_CASE("recent_unwrapped joins the lines the screen wrapped", "[vt]") {
  auto terminal = make({.cols_ = 10, .rows_ = 4});
  terminal.write("0123456789abcdef\r\nnext");
  CHECK(terminal.text(session::read_source::recent) == "0123456789\nabcdef\nnext");
  CHECK(terminal.text(session::read_source::recent_unwrapped) == "0123456789abcdef\nnext");
  CHECK(terminal.text(session::read_source::recent_unwrapped, 1) == "next");
}

TEST_CASE("the title and the bell are signals", "[vt]") {
  auto terminal = make();
  CHECK(terminal.title().empty());
  CHECK(terminal.take_signals().empty());

  terminal.write("\x1b]0;first\x07");
  CHECK(terminal.title() == "first");
  terminal.write("\a\x1b]2;second\x1b\\");
  CHECK(terminal.title() == "second");

  auto const signals = terminal.take_signals();
  REQUIRE(signals.size() == 3);
  CHECK(signals[0].kind_ == session::event_kind::title);
  CHECK(signals[0].data_ == "first");
  CHECK(signals[1].kind_ == session::event_kind::bell);
  CHECK(signals[2].kind_ == session::event_kind::title);
  CHECK(signals[2].data_ == "second");
  CHECK(terminal.take_signals().empty());
}

TEST_CASE("the alternate screen is reported and has its own text", "[vt]") {
  auto terminal = make({.cols_ = 20, .rows_ = 4});
  terminal.write("main");
  CHECK_FALSE(terminal.alternate_screen());
  terminal.write("\x1b[?1049h\x1b[Hfull screen");
  CHECK(terminal.alternate_screen());
  CHECK(terminal.text() == "full screen");
  terminal.write("\x1b[?1049l");
  CHECK_FALSE(terminal.alternate_screen());
  CHECK(terminal.text() == "main");
}

TEST_CASE("the revision grows with writes and resizes only", "[vt]") {
  auto       terminal = make();
  auto const start    = terminal.revision();
  terminal.write("");
  CHECK(terminal.revision() == start);
  [[maybe_unused]] auto const text = terminal.text();
  CHECK(terminal.revision() == start);
  terminal.write("x");
  CHECK(terminal.revision() > start);
  auto const after_write = terminal.revision();
  REQUIRE(terminal.resize({.cols_ = 90, .rows_ = 30}).has_value());
  CHECK(terminal.revision() > after_write);
}

TEST_CASE("bracketed paste follows the program's mode", "[vt]") {
  auto terminal = make();
  CHECK_FALSE(terminal.bracketed_paste());
  terminal.write("\x1b[?2004h");
  CHECK(terminal.bracketed_paste());
  terminal.write("\x1b[?2004l");
  CHECK_FALSE(terminal.bracketed_paste());
}

TEST_CASE("the terminal answers device attributes, cursor position and mode queries", "[vt]") {
  auto terminal = make();
  terminal.write("ab");
  terminal.write("\x1b[c");
  auto const attributes = terminal.take_replies();
  REQUIRE(attributes.size() > 4);
  CHECK(attributes.starts_with("\x1b[?"));
  CHECK(attributes.ends_with("c"));

  terminal.write("\x1b[6n");
  CHECK(terminal.take_replies() == "\x1b[1;3R");

  terminal.write("\x1b[?2004$p");
  CHECK(terminal.take_replies() == "\x1b[?2004;2$y");
  terminal.write("\x1b[?2004h\x1b[?2004$p");
  CHECK(terminal.take_replies() == "\x1b[?2004;1$y");
  CHECK(terminal.take_replies().empty());
}

TEST_CASE("each reply is also a query signal", "[vt]") {
  auto terminal = make();
  terminal.write("\x1b[6n");
  auto const signals = terminal.take_signals();
  REQUIRE(signals.size() == 1);
  CHECK(signals[0].kind_ == session::event_kind::query);
  CHECK(signals[0].data_ == "\x1b[1;1R");
  CHECK(terminal.take_replies() == "\x1b[1;1R");
}

TEST_CASE("disabled replies are dropped, and replies stay out of the text", "[vt]") {
  auto terminal = make();
  terminal.set_replies_enabled(false);
  terminal.write("\x1b[6n\x1b[c");
  CHECK(terminal.take_replies().empty());
  CHECK(terminal.take_signals().empty());
  CHECK(terminal.text().empty());

  terminal.set_replies_enabled(true);
  terminal.write("\x1b[6n");
  CHECK(terminal.take_replies() == "\x1b[1;1R");
  CHECK(terminal.text().empty());
}

TEST_CASE("the program-status query gets no reply", "[vt]") {
  auto terminal = make();
  terminal.write("\x1b]7501;?\x1b\\");
  CHECK(terminal.take_replies().empty());
  terminal.write("\x1b]7501;state=working:app=probe\x1b\\");
  CHECK(terminal.take_replies().empty());
  CHECK(terminal.take_signals().empty());
  CHECK(terminal.text().empty());
}

TEST_CASE("keys encode as a terminal would send them", "[vt]") {
  auto       terminal = make();
  auto const key      = [&](std::string_view name) {
    auto const encoded = terminal.encode_key(name);
    REQUIRE(encoded.has_value());
    return *encoded;
  };
  CHECK(key("enter") == "\r");
  CHECK(key("Enter") == "\r");
  CHECK(key("tab") == "\t");
  CHECK(key("esc") == "\x1b");
  CHECK(key("escape") == "\x1b");
  CHECK(key("backspace") == "\x7f");
  CHECK(key("space") == " ");
  CHECK(key("a") == "a");
  CHECK(key("A") == "A");
  CHECK(key("7") == "7");
  CHECK(key("/") == "/");
  CHECK(key("ctrl+c") == "\x03");
  CHECK(key("Ctrl+C") == "\x03");
  CHECK(key("alt+x") == "\x1bx");
  CHECK(key("shift+tab") == "\x1b[Z");
  CHECK(key("up") == "\x1b[A");
  CHECK(key("pageup") == "\x1b[5~");
  CHECK(key("delete") == "\x1b[3~");
  CHECK(key("f1") == "\x1bOP");
  CHECK(key("f5") == "\x1b[15~");
}

TEST_CASE("keys follow the terminal's modes", "[vt]") {
  auto terminal = make();
  terminal.write("\x1b[?1h");
  auto const up = terminal.encode_key("up");
  REQUIRE(up.has_value());
  CHECK(*up == "\x1bOA");
  terminal.write("\x1b[?1l");
  CHECK(*terminal.encode_key("up") == "\x1b[A");

  // The kitty keyboard protocol: disambiguate escape codes.
  terminal.write("\x1b[>1u");
  CHECK(*terminal.encode_key("esc") == "\x1b[27u");
  CHECK(*terminal.encode_key("ctrl+c") == "\x1b[99;5u");
}

TEST_CASE("an unknown key or modifier is refused", "[vt]") {
  auto terminal = make();
  for (auto const* name : {"", "hyper", "ctrl+", "super+a", "f13", "é", "ctrl+nosuchkey"}) {
    auto const refused = terminal.encode_key(name);
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error().kind_ == session::error_kind::rejected);
  }
}
