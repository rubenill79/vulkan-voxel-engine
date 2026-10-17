#include <string>
#include <vector>

#include <doctest/doctest.h>
#include "App/CommandLine.hpp"

namespace {

std::expected<app::CommandLine, std::string> parse(std::vector<std::string> const &arguments) {
  return app::parseCommandLine(arguments);
}

bool contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

} // namespace

TEST_CASE("an_empty_command_line_asks_for_nothing") {
  auto const result = parse({});
  REQUIRE(result);
  CHECK(result->cvars.empty());
  CHECK(result->mods.empty());
  CHECK_FALSE(result->stateDirectory);
  CHECK_FALSE(result->console);
  CHECK_FALSE(result->help);
}

TEST_CASE("the_command_line_is_read_in_both_forms_of_an_option_and_in_order") {
  auto const result = parse({"--cvar", "jobs.workers=2", "--cvar=log.level=debug", "--mod", "mods/a", "--mod=mods/b",
                             "--state", "state", "--console", "-h"});
  REQUIRE(result);
  // The text goes to applyAssignments as it is: the first `=` of `--cvar=` splits the option, the second is the cvar's.
  CHECK(result->cvars == "jobs.workers=2;log.level=debug");
  REQUIRE(result->mods.size() == 2);
  CHECK(result->mods[0] == "mods/a");
  CHECK(result->mods[1] == "mods/b");
  REQUIRE(result->stateDirectory);
  CHECK(*result->stateDirectory == "state");
  CHECK(result->console);
  CHECK(result->help);

  auto const longHelp = parse({"--help"});
  REQUIRE(longHelp);
  CHECK(longHelp->help);
}

TEST_CASE("a_bad_command_line_says_what_is_wrong_with_the_first_bad_argument") {
  auto const unknown = parse({"--console", "--verbose"});
  REQUIRE_FALSE(unknown);
  CHECK(contains(unknown.error(), "unknown option"));
  CHECK(contains(unknown.error(), "--verbose"));

  auto const positional = parse({"level.json"});
  REQUIRE_FALSE(positional);
  CHECK(contains(positional.error(), "level.json"));

  auto const missingAtTheEnd = parse({"--mod"});
  REQUIRE_FALSE(missingAtTheEnd);
  CHECK(contains(missingAtTheEnd.error(), "--mod needs a value"));

  // The next word is an option, not the value: a mod is never called `--console`.
  auto const missingBeforeOption = parse({"--mod", "--console"});
  REQUIRE_FALSE(missingBeforeOption);
  CHECK(contains(missingBeforeOption.error(), "--mod needs a value"));

  auto const empty = parse({"--cvar="});
  REQUIRE_FALSE(empty);
  CHECK(contains(empty.error(), "--cvar needs a value"));

  auto const flagWithValue = parse({"--console=yes"});
  REQUIRE_FALSE(flagWithValue);
  CHECK(contains(flagWithValue.error(), "--console takes no value"));

  auto const twice = parse({"--state", "a", "--state", "b"});
  REQUIRE_FALSE(twice);
  CHECK(contains(twice.error(), "--state"));

  // Even a bad option after a good one is found; and the first bad one is the one named.
  auto const first = parse({"--cvar", "a.b=1", "--nope", "--worse"});
  REQUIRE_FALSE(first);
  CHECK(contains(first.error(), "--nope"));
  CHECK_FALSE(contains(first.error(), "--worse"));
}

TEST_CASE("the_usage_text_names_every_option") {
  std::string_view const usage = app::commandLineUsage();
  for (std::string_view const option : {"--cvar", "--mod", "--state", "--console", "--help", "-h"}) {
    CHECK_MESSAGE(contains(usage, option), option);
  }
}
