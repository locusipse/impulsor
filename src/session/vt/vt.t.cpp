// The libghostty-vt wrapper: the linked version, text read back from a byte stream, and the cursor after a resize.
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
