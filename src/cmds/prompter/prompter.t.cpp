// The prompter binary's command tree, and the engine it is built against (the git submodule at
// extern/centurion-engine): the engine must serve the Lua surface scenarios are written for.
#include <catch2/catch_test_macros.hpp>

import centurion.engine.runtime;
import centurion.engine.workflow;
import prompter.cmd.prompter.application;
import std;

namespace {

namespace app = prompter::cmd::prompter;
namespace rt  = centurion::engine::runtime;

auto run(std::vector<char const*> argv) -> std::pair<int, std::string> {
  auto application = app::make_application();
  REQUIRE(application.has_value());
  auto out  = std::ostringstream{};
  auto err  = std::ostringstream{};
  auto code = application->run(std::span<char const* const>(argv), out, err);
  return {code, out.str()};
}

} // namespace

TEST_CASE("prompter version names this build and the engine it links", "[prompter][version]") {
  auto const [code, out] = run({"prompter", "version"});
  CHECK(code == 0);
  CHECK(out.starts_with(std::format("prompter {}\n", app::version())));
  CHECK(out.contains("\ncenturion-engine "));
  CHECK(out.contains(std::format("\nscenarios {}\n", app::scenario_engine_version)));
  CHECK(out.contains("\ncodex checked "));
}

TEST_CASE("the linked engine serves the scenario surface, with json and regex", "[prompter][engine]") {
  auto host = rt::runtime::open(rt::runtime_options{.database_ = {.path_ = ":memory:"}});
  REQUIRE(host.has_value());
  auto const checked = rt::check_script(*host,
                                        R"(local input = json.decode(workflow.input())
workflow.complete(json.encode({found = regex.find(input.text, "b+") ~= nil, keys = input.keys})))",
                                        app::scenario_engine_version, R"({"text":"abbbc","keys":[2,1]})");
  REQUIRE(checked.has_value());
  CHECK(checked->status_ == centurion::engine::workflow::evaluation_status::completed);
  CHECK(checked->result_json_ == R"({"found":true,"keys":[2,1]})");
}
