#include <algorithm>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <doctest/doctest.h>
#include "Cvar/Console.hpp"
#include "Cvar/Cvar.hpp"
#include "Logging/Log.hpp"
#include "Support/SerializationFixtures.hpp"

using namespace cvar;
using fixtures::Mode;

namespace {

bool contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

/** A registry with a few cvars of different kinds, and a console on it. */
struct Setup {
  Registry registry;
  Cvar<std::int32_t> count = registry.define<std::int32_t>("test.count", 5, Meta("How many.").withRange(1, 10));
  Cvar<bool> flag = registry.define<bool>("test.flag", false, Meta("A switch."));
  Cvar<std::string> title = registry.define<std::string>("test.title", "plain", Meta("A name."));
  Cvar<Mode> mode = registry.define<Mode>("test.mode", Mode::Fast);
  Cvar<std::uint32_t> workers =
      registry.define<std::uint32_t>("test.workers", 4, Meta("Threads.").withUnit("threads").restartOnly());
  Cvar<std::int32_t> secret = registry.define<std::int32_t>("test.secret", 1, Meta("Hidden.").asHidden());
  Cvar<std::string> build = registry.define<std::string>("other.build", "abc", Meta("The build.").asReadOnly());
  Console console{registry};

  CommandResult run(std::string_view line) { return console.execute(line); }
};

/** What the console logged on the channel `cvar` while a test ran. */
struct Captured {
  std::shared_ptr<logging::MemorySink> sink = std::make_shared<logging::MemorySink>(1000);
  logging::ScopedSink scope{sink};

  std::string text() const {
    std::string all;
    for (logging::MemorySink::Entry const &entry : sink->entries()) {
      if (entry.channel == "cvar") {
        all += entry.message + "\n";
      }
    }
    return all;
  }
};

} // namespace

TEST_CASE("an_empty_line_and_a_line_with_only_a_comment_are_ok_and_say_nothing") {
  Setup setup;
  for (std::string_view line : {"", "   ", "\t\r\n", "// nothing", "  // a comment with \"quotes", "//"}) {
    CommandResult const result = setup.run(line);
    CHECK_MESSAGE(result.ok, "\"" << line << "\"");
    CHECK_MESSAGE(result.text.empty(), "\"" << line << "\"");
  }
}

TEST_CASE("a_cvar_name_alone_shows_it_and_with_a_value_sets_it") {
  Setup setup;
  CommandResult result = setup.run("test.count");
  CHECK(result.ok);
  CHECK(result.text == "test.count = 5");

  result = setup.run("test.count 7");
  CHECK(result.ok);
  CHECK(result.text == "test.count = 7 [default 5]");
  CHECK(setup.count.get() == 7);

  result = setup.run("  test.count   5  ");
  CHECK(result.text == "test.count = 5");
  CHECK(setup.count.get() == 5);

  result = setup.run("test.title \"two words\"");
  CHECK(result.text == "test.title = \"two words\" [default \"plain\"]");
  CHECK(setup.title.get() == "two words");
  CHECK(setup.run("test.mode Slow").text == "test.mode = Slow [default Fast]");
  CHECK(setup.mode.get() == Mode::Slow);

  result = setup.run("test.count 1 2");
  CHECK(!result.ok);
  CHECK(contains(result.text, "test.count takes one value; put it in quotes if it has spaces"));
  CHECK(setup.count.get() == 5);
}

TEST_CASE("get_set_reset_and_toggle_show_the_cvar_after_the_change_and_say_why_when_they_fail") {
  Setup setup;
  CHECK(setup.run("get test.count").text == "test.count = 5");
  CHECK(setup.run("set test.count 9").text == "test.count = 9 [default 5]");
  CHECK(setup.run("reset test.count").text == "test.count = 5");
  CHECK(setup.count.get() == 5);

  CHECK(setup.run("toggle test.flag").text == "test.flag = true [default false]");
  CHECK(setup.flag.get());
  CHECK(setup.run("toggle test.flag").text == "test.flag = false");
  CHECK(!setup.flag.get());

  CommandResult result = setup.run("set test.count 11");
  CHECK(!result.ok);
  CHECK(contains(result.text, "outside the range 1 to 10"));
  CHECK(setup.count.get() == 5);
  result = setup.run("set other.build x");
  CHECK(!result.ok);
  CHECK(result.text == "other.build is read only");
  CHECK(setup.run("reset other.build").ok);

  result = setup.run("toggle test.count");
  CHECK(!result.ok);
  CHECK(result.text == "test.count is a int32, not a bool");
  result = setup.run("toggle test.nothing");
  CHECK(!result.ok);
  CHECK(result.text == "there is no cvar named test.nothing");
  CHECK(setup.run("get test.nothing").text == "there is no cvar named test.nothing");
  CHECK(setup.run("reset test.nothing").text == "there is no cvar named test.nothing");
  CHECK(setup.run("set test.nothing 1").text == "there is no cvar named test.nothing");
}

TEST_CASE("a_wrong_number_of_arguments_is_a_usage_message_and_changes_nothing") {
  Setup setup;
  CHECK(setup.run("get").text == "usage: get <name>");
  CHECK(setup.run("get a b").text == "usage: get <name>");
  CHECK(setup.run("set test.count").text == "usage: set <name> <value>");
  CHECK(setup.run("set test.count 1 2").text == "usage: set <name> <value>");
  CHECK(setup.run("reset").text == "usage: reset <name>");
  CHECK(setup.run("toggle").text == "usage: toggle <name>");
  CHECK(setup.run("toggle a b").text == "usage: toggle <name>");
  CHECK(setup.run("help a b").text == "usage: help [command or cvar]");
  CHECK(setup.run("list a b c").text == "usage: list [-a] [prefix]");
  CHECK(!setup.run("get").ok);
  CHECK(setup.count.get() == 5);
}

TEST_CASE("quotes_group_words_a_backslash_escapes_a_quote_or_a_backslash_and_a_slash_pair_starts_a_comment") {
  Setup setup;
  CHECK(setup.run("set test.title \"a \\\"q\\\" b\"").ok);
  CHECK(setup.title.get() == "a \"q\" b");
  CHECK(setup.run("set test.title \"back\\\\slash\"").ok);
  CHECK(setup.title.get() == "back\\slash");
  CHECK(setup.run("set test.title \"a // not a comment\"").ok);
  CHECK(setup.title.get() == "a // not a comment");
  CHECK(setup.run("set test.title plain // a comment").ok);
  CHECK(setup.title.get() == "plain");
  // A comment starts at the beginning of a word, so a slash pair inside one is text (an address, say).
  CHECK(setup.run("set test.title http://example.org/a").ok);
  CHECK(setup.title.get() == "http://example.org/a");
  CHECK(setup.run("set test.title plain// not a comment").text == "usage: set <name> <value>");
  CHECK(setup.run("set test.title a/b").ok);
  CHECK(setup.title.get() == "a/b");
  CHECK(setup.run("set test.title \"\"").ok);
  CHECK(setup.title.get().empty());
  CHECK(setup.run("set test.title \"two\"\"words\"").text == "usage: set <name> <value>");

  CommandResult result = setup.run("set test.title \"never closed");
  CHECK(!result.ok);
  CHECK(result.text == "a quote is not closed");
  result = setup.run("set test.title \"bad \\n escape\"");
  CHECK(!result.ok);
  CHECK(contains(result.text, "followed by \" or \\"));
  result = setup.run("set test.title \"ends in a backslash\\");
  CHECK(!result.ok);
  CHECK(contains(result.text, "followed by \" or \\"));
  CHECK(setup.title.get().empty());

  // A string that starts with a quote is a JSON string once the console has taken the outer quotes off.
  CHECK(setup.run("set test.title \"\\\"json\\\"\"").ok);
  CHECK(setup.title.get() == "json");
}

TEST_CASE("an_unknown_word_is_an_error_that_points_at_help") {
  Setup setup;
  CommandResult result = setup.run("frobnicate");
  CHECK(!result.ok);
  CHECK(result.text == "there is no command or cvar named frobnicate (help lists the commands)");
  CHECK(!setup.run("test").ok);
  CHECK(!setup.run("test.").ok);
  CHECK(!setup.run("Test.Count").ok);
  CHECK(setup.run("\"get\" test.count").ok);
}

TEST_CASE("list_shows_the_cvars_by_prefix_with_their_help_and_a_note_for_a_restart_cvar") {
  Setup setup;
  CommandResult result = setup.run("list");
  CHECK(result.ok);
  CHECK(result.text ==
        "other.build = \"abc\"  The build.\n"
        "test.count = 5  How many.\n"
        "test.flag = false  A switch.\n"
        "test.mode = Fast\n"
        "test.title = \"plain\"  A name.\n"
        "test.workers = 4 (restart)  Threads.");

  CHECK(setup.run("list test.c").text == "test.count = 5  How many.");
  CHECK(setup.run("list other.").text == "other.build = \"abc\"  The build.");
  CHECK(setup.run("list nothing").text.empty());
  CHECK(setup.run("list nothing").ok);

  CHECK(contains(setup.run("list -a test.s").text, "test.secret = 1  Hidden."));
  CHECK(!contains(setup.run("list test.s").text, "test.secret"));
  CHECK(contains(setup.run("list test.s -a").text, "test.secret"));
  CHECK(contains(setup.run("list -a").text, "test.secret"));
  CHECK(!contains(setup.run("list").text, "test.secret"));
}

TEST_CASE("list_marks_a_value_that_is_not_the_default_and_a_restart_that_is_waiting") {
  Setup setup;
  setup.registry.finishStartup();
  CHECK(setup.run("set test.workers 8").text == "test.workers = 4 (after a restart: 8)");
  CHECK(setup.workers.get() == 4);
  CHECK(setup.run("test.workers").text == "test.workers = 4 (after a restart: 8)");
  setup.run("set test.count 7");
  std::string const text = setup.run("list test.").text;
  CHECK(contains(text, "test.count = 7 [default 5]  How many."));
  CHECK(contains(text, "test.workers = 4 (after a restart: 8) (restart)  Threads."));
}

TEST_CASE("help_lists_the_commands_and_says_what_a_command_or_a_cvar_is") {
  Setup setup;
  CommandResult result = setup.run("help");
  CHECK(result.ok);
  for (std::string_view usage : {"get <name>", "help [command or cvar]", "list [-a] [prefix]", "reset <name>",
                                 "set <name> <value>", "toggle <name>"}) {
    CHECK_MESSAGE(contains(result.text, usage), usage);
  }
  CHECK(result.text.starts_with("Commands:\n"));

  result = setup.run("help set");
  CHECK(result.text == "set <name> <value>\n  Set a cvar for this user (quote a value that has spaces).");

  result = setup.run("help test.count");
  CHECK(result.text ==
        "test.count = 5\n"
        "  How many.\n"
        "  type: int32, from 1 to 10\n"
        "  from the default layer");
  result = setup.run("help test.mode");
  CHECK(result.text ==
        "test.mode = Fast\n"
        "  type: enum test.Mode (Fast, Slow, Off)\n"
        "  from the default layer");
  result = setup.run("help test.workers");
  CHECK(result.text ==
        "test.workers = 4\n"
        "  Threads.\n"
        "  type: uint32, in threads\n"
        "  from the default layer; read at start-up");
  result = setup.run("help other.build");
  CHECK(contains(result.text, "from the default layer; read only"));
  setup.run("set test.count 3");
  CHECK(contains(setup.run("help test.count").text, "from the user layer"));

  result = setup.run("help nothing");
  CHECK(!result.ok);
  CHECK(result.text == "there is no command or cvar named nothing");
}

TEST_CASE("a_higher_layer_has_the_last_word_and_set_says_so") {
  Setup setup;
  CHECK(setup.registry.applyAssignments("test.count=8").ok());
  CommandResult result = setup.run("set test.count 3");
  CHECK(result.ok);
  CHECK(result.text == "test.count = 8 [default 5] (the command line layer has the last word)");
  CHECK(setup.count.get() == 8);
  CHECK(setup.run("test.count 4").text == "test.count = 8 [default 5] (the command line layer has the last word)");
  // `reset` takes away the user's value, not the command line's.
  CHECK(setup.run("reset test.count").text == "test.count = 8 [default 5]");
  CHECK(setup.count.get() == 8);
  CHECK(contains(setup.run("help test.count").text, "from the command line layer"));
}

TEST_CASE("commands_can_be_added_and_a_name_that_is_taken_or_not_a_name_is_refused") {
  Setup setup;
  Captured log;
  int calls = 0;
  std::vector<std::string> seen;
  CHECK(setup.console.addCommand("echo", "echo <words...>", "Say the words.",
                                 [&](std::span<std::string const> arguments) {
                                   ++calls;
                                   seen.assign(arguments.begin(), arguments.end());
                                   std::string text;
                                   for (std::string const &word : arguments) {
                                     text += (text.empty() ? "" : " ") + word;
                                   }
                                   return CommandResult{true, text};
                                 }));
  CommandResult result = setup.run("echo one \"two three\" four");
  CHECK(result.ok);
  CHECK(result.text == "one two three four");
  CHECK(calls == 1);
  CHECK(seen == std::vector<std::string>{"one", "two three", "four"});
  CHECK(setup.run("echo").text.empty());
  CHECK(contains(setup.run("help").text, "echo <words...>  Say the words."));
  CHECK(setup.run("help echo").text == "echo <words...>\n  Say the words.");

  auto const nothing = [](std::span<std::string const>) { return CommandResult{}; };
  CHECK(!setup.console.addCommand("echo", "again", "again", nothing));
  CHECK(!setup.console.addCommand("set", "mine", "mine", nothing));
  CHECK(contains(log.text(), "the command echo is already there"));
  for (std::string bad : {"", "Echo", "has.dot", "1st", "with space", "dash-ed", "_x", "é"}) {
    CHECK_MESSAGE(!setup.console.addCommand(bad, "u", "h", nothing), "\"" << bad << "\"");
  }
  CHECK(contains(log.text(), "is not a command name"));
  CHECK(setup.console.addCommand("a1_b", "u", "h", nothing));

  std::vector<std::string> const names = setup.console.commandNames();
  CHECK(names == std::vector<std::string>{"a1_b", "echo", "get", "help", "list", "reset", "set", "toggle"});
  // A command wins over a cvar of the same word only if one could exist; a cvar's name has a dot, a command's has none.
  CHECK(setup.run("test.count").ok);
}

TEST_CASE("a_command_that_runs_a_line_may_nest_only_so_deep") {
  Setup setup;
  int depth = 0;
  int deepest = 0;
  CommandResult last;
  setup.console.addCommand("again", "again", "Run itself.", [&](std::span<std::string const>) {
    ++depth;
    deepest = std::max(deepest, depth);
    last = setup.console.execute("again");
    --depth;
    return last;
  });
  CommandResult const result = setup.run("again");
  CHECK(!result.ok);
  CHECK(result.text == "commands run inside one another too deeply");
  CHECK(deepest == static_cast<int>(Console::maxDepth));
  // Once it has unwound the console works again.
  CHECK(setup.run("test.count").ok);
}

TEST_CASE("a_line_has_a_size_limit_and_a_value_may_be_as_long_as_the_cvar_allows") {
  Setup setup;
  std::string const fits = "set test.title " + std::string(Console::maxLineBytes - 15, 'x');
  CHECK(fits.size() == Console::maxLineBytes);
  CHECK(setup.run(fits).ok);
  CHECK(setup.title.get().size() == Console::maxLineBytes - 15);
  CommandResult const result = setup.run(fits + "x");
  CHECK(!result.ok);
  CHECK(result.text == "a line has at most 8192 bytes");
}

TEST_CASE("a_value_that_the_console_prints_is_the_text_it_reads_back") {
  Setup setup;
  for (std::string_view line : {"test.title \"two words\"", "test.title \"quote \\\" inside\"", "test.title 42",
                                "test.mode Off", "test.count 10", "test.flag true"}) {
    setup.run(line);
    std::string const name = std::string(line.substr(0, line.find(' ')));
    std::string const shown = *setup.registry.get(name);
    Info const before = *setup.registry.info(name);
    std::string quoted = "\"";
    for (char c : shown) {
      if (c == '"' || c == '\\') {
        quoted += '\\';
      }
      quoted += c;
    }
    quoted += '"';
    CHECK_MESSAGE(setup.run("set " + name + " " + quoted).ok, line);
    CHECK_MESSAGE(setup.registry.info(name)->value == before.value, line);
  }
}

TEST_CASE("tabs_and_line_ends_separate_words_like_spaces_and_a_word_may_start_with_a_single_slash") {
  Setup setup;
  CHECK(setup.run("set\ttest.count\t7").ok);
  CHECK(setup.count.get() == 7);
  CHECK(setup.run("set\r\ntest.count \r 8\n").ok);
  CHECK(setup.count.get() == 8);
  CHECK(setup.run("set test.title /path/to/file").ok);
  CHECK(setup.title.get() == "/path/to/file");
  CHECK(setup.run("set test.title a//b").ok);
  CHECK(setup.title.get() == "a//b");
  CHECK(setup.run("set test.title \"x\" //").ok);
  CHECK(setup.title.get() == "x");
  CHECK(setup.run("//set test.title y").ok);
  CHECK(setup.title.get() == "x");
}
