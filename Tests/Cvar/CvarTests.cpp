#include <atomic>
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <doctest/doctest.h>
#include "Assert/Assert.hpp"
#include "Cvar/Cvar.hpp"
#include "Logging/Log.hpp"
#include "Serialization/Json.hpp"
#include "Support/SerializationFixtures.hpp"

using namespace cvar;
using fixtures::Mode;

namespace {

// A handler is a plain function pointer, so what it saw is kept here.
std::mutex seenMutex;
std::vector<std::string> seenMessages;

void recordFailure(assertion::Failure const &failure) {
  std::lock_guard lock(seenMutex);
  seenMessages.emplace_back(failure.message);
}

/** Sees the failed checks and asserts of a test and lets the code go on. */
struct Failures {
  Failures() { clear(); }
  void clear() {
    std::lock_guard lock(seenMutex);
    seenMessages.clear();
  }
  std::size_t count() const {
    std::lock_guard lock(seenMutex);
    return seenMessages.size();
  }
  std::string first() const {
    std::lock_guard lock(seenMutex);
    return seenMessages.empty() ? std::string() : seenMessages.front();
  }
  assertion::ScopedHandler handler{&recordFailure};
};

/** What the registry logged on its channel while a test ran (warnings and up: the channel's threshold). */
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

/** A bus that keeps every `Changed` it is given. */
struct Heard {
  events::EventBus bus;
  std::vector<Changed> changes;
  events::Subscription subscription =
      bus.subscribe<Changed>([this](Changed const &event) { changes.push_back(event); });

  /** The names of the events delivered since the last call, in order. */
  std::vector<std::string> names() {
    bus.dispatch();
    std::vector<std::string> names;
    for (Changed const &change : changes) {
      names.push_back(change.name);
    }
    changes.clear();
    return names;
  }
};

bool contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

/** Sets a value that must be accepted; says whether it changed anything. */
bool set(Registry &registry, std::string_view name, std::string_view text, Layer layer = Layer::User) {
  std::expected<bool, std::string> result = registry.set(name, text, layer);
  REQUIRE_MESSAGE(result.has_value(), name << " = " << text << ": " << (result ? std::string() : result.error()));
  return *result;
}

/** Sets a value that must be refused, and returns the reason. */
std::string refused(Registry &registry, std::string_view name, std::string_view text, Layer layer = Layer::User) {
  std::expected<bool, std::string> result = registry.set(name, text, layer);
  REQUIRE_MESSAGE(!result.has_value(), name << " = " << text << " was accepted");
  return result.error();
}

} // namespace

TEST_CASE("a_defined_cvar_reads_its_default_through_its_handle_in_every_supported_type") {
  Registry registry;
  Cvar<bool> flag = registry.define<bool>("test.flag", true);
  Cvar<std::int32_t> count = registry.define<std::int32_t>("test.count", -7);
  Cvar<std::uint64_t> size = registry.define<std::uint64_t>("test.size", 5'000'000'000ull);
  Cvar<float> ratio = registry.define<float>("test.ratio", 0.5f);
  Cvar<double> precise = registry.define<double>("test.precise", 0.1);
  Cvar<std::string> title = registry.define<std::string>("test.title", "hello");
  Cvar<Mode> mode = registry.define<Mode>("test.mode", Mode::Slow);
  Cvar<glm::vec3> where = registry.define<glm::vec3>("test.where", glm::vec3(1, 2, 3));

  CHECK(flag.get());
  CHECK(count.get() == -7);
  CHECK(size.get() == 5'000'000'000ull);
  CHECK(ratio.get() == 0.5f);
  CHECK(precise.get() == 0.1);
  CHECK(title.get() == "hello");
  CHECK(mode.get() == Mode::Slow);
  CHECK(where.get() == glm::vec3(1, 2, 3));
  CHECK(flag.name() == "test.flag");
  CHECK(where.valid());

  Cvar<int> nothing;
  CHECK(!nothing.valid());
  CHECK(nothing.get() == 0);
  CHECK(nothing.name().empty());
}

TEST_CASE("set_reads_the_text_by_the_type_of_the_cvar") {
  Registry registry;
  Cvar<bool> flag = registry.define<bool>("test.flag", false);
  Cvar<std::int32_t> count = registry.define<std::int32_t>("test.count", 0);
  Cvar<std::uint8_t> small = registry.define<std::uint8_t>("test.small", 0);
  Cvar<float> ratio = registry.define<float>("test.ratio", 0.0f);
  Cvar<double> precise = registry.define<double>("test.precise", 0.0);
  Cvar<std::string> title = registry.define<std::string>("test.title", "");
  Cvar<Mode> mode = registry.define<Mode>("test.mode", Mode::Fast);
  Cvar<glm::vec3> where = registry.define<glm::vec3>("test.where", glm::vec3(0));

  SUBCASE("a bool is true, false, 1 or 0, and nothing else") {
    CHECK(set(registry, "test.flag", "true"));
    CHECK(flag.get());
    CHECK(set(registry, "test.flag", "false"));
    CHECK(!flag.get());
    CHECK(set(registry, "test.flag", "1"));
    CHECK(flag.get());
    CHECK(set(registry, "test.flag", "0"));
    CHECK(!flag.get());
    CHECK(contains(refused(registry, "test.flag", "yes"), "expected true or false"));
    CHECK(contains(refused(registry, "test.flag", "2"), "expected true or false"));
    CHECK(contains(refused(registry, "test.flag", ""), "expected true or false"));
    CHECK(!flag.get());
  }
  SUBCASE("an integer is JSON, held exactly, and has to fit") {
    CHECK(set(registry, "test.count", "-42"));
    CHECK(count.get() == -42);
    CHECK(set(registry, "test.count", " 7 "));
    CHECK(count.get() == 7);
    CHECK(contains(refused(registry, "test.count", "4.5"), "expected an integer"));
    CHECK(contains(refused(registry, "test.count", "abc"), "expected an integer, found a string"));
    CHECK(contains(refused(registry, "test.count", "0x10"), "expected an integer"));
    CHECK(contains(refused(registry, "test.count", "+5"), "expected an integer"));
    CHECK(contains(refused(registry, "test.count", "3000000000"), "does not fit"));
    CHECK(contains(refused(registry, "test.small", "-1"), "does not fit"));
    CHECK(contains(refused(registry, "test.small", "256"), "does not fit"));
    CHECK(set(registry, "test.small", "255"));
    CHECK(small.get() == 255);
    CHECK(count.get() == 7);
  }
  SUBCASE("a float takes an integer that it holds exactly and a real") {
    CHECK(set(registry, "test.ratio", "3"));
    CHECK(ratio.get() == 3.0f);
    CHECK(set(registry, "test.ratio", "0.1"));
    CHECK(ratio.get() == 0.1f);
    CHECK(set(registry, "test.precise", "0.1"));
    CHECK(precise.get() == 0.1);
    CHECK(set(registry, "test.precise", "1e3"));
    CHECK(precise.get() == 1000.0);
    CHECK(contains(refused(registry, "test.ratio", "nan"), "expected a number"));
    CHECK(contains(refused(registry, "test.ratio", "1e50"), "too large for a float"));
    CHECK(ratio.get() == 0.1f);
  }
  SUBCASE("a string is the text as it is, or a JSON string in quotes") {
    CHECK(set(registry, "test.title", "two words"));
    CHECK(title.get() == "two words");
    CHECK(set(registry, "test.title", "42"));
    CHECK(title.get() == "42");
    CHECK(set(registry, "test.title", "\"in quotes\""));
    CHECK(title.get() == "in quotes");
    CHECK(set(registry, "test.title", "\"tab\\there\""));
    CHECK(title.get() == "tab\there");
    CHECK(set(registry, "test.title", "  spaces kept  "));
    CHECK(title.get() == "  spaces kept  ");
    CHECK(set(registry, "test.title", ""));
    CHECK(title.get().empty());
    CHECK(contains(refused(registry, "test.title", "\"no end"), "one whole JSON string"));
    CHECK(contains(refused(registry, "test.title", "\"a\" \"b\""), "one whole JSON string"));
  }
  SUBCASE("an enum is the name of a value, bare or in quotes") {
    CHECK(set(registry, "test.mode", "Slow"));
    CHECK(mode.get() == Mode::Slow);
    CHECK(set(registry, "test.mode", "\"Off\""));
    CHECK(mode.get() == Mode::Off);
    CHECK(contains(refused(registry, "test.mode", "slow"), "test.mode"));
    CHECK(contains(refused(registry, "test.mode", "10"), "test.mode"));
    CHECK(mode.get() == Mode::Off);
  }
  SUBCASE("a vector is a JSON array of exactly its length") {
    CHECK(set(registry, "test.where", "[1, 2.5, -3]"));
    CHECK(where.get() == glm::vec3(1, 2.5f, -3));
    CHECK(contains(refused(registry, "test.where", "[1, 2]"), "3"));
    CHECK(contains(refused(registry, "test.where", "[1, 2, \"x\"]"), "[2]"));
    CHECK(contains(refused(registry, "test.where", "5"), "expected an array"));
    CHECK(where.get() == glm::vec3(1, 2.5f, -3));
  }
}

TEST_CASE("setting_says_whether_the_value_changed_and_a_value_that_is_refused_changes_nothing") {
  Registry registry;
  Cvar<std::int32_t> count = registry.define<std::int32_t>("test.count", 5);

  CHECK(!set(registry, "test.count", "5"));
  CHECK(set(registry, "test.count", "6"));
  CHECK(!set(registry, "test.count", "6"));
  CHECK(count.get() == 6);

  CHECK(contains(refused(registry, "test.count", "x"), "test.count"));
  CHECK(count.get() == 6);
  CHECK(refused(registry, "test.nothing", "1") == "there is no cvar named test.nothing");
  CHECK(registry.get("test.nothing").error() == "there is no cvar named test.nothing");
  CHECK(registry.reset("test.nothing").error() == "there is no cvar named test.nothing");
  CHECK(!registry.info("test.nothing").has_value());
}

TEST_CASE("a_number_outside_its_range_is_refused_whole_and_so_is_one_component_of_a_vector") {
  Registry registry;
  Cvar<std::int32_t> count = registry.define<std::int32_t>("test.count", 5, Meta("A count.").withRange(1, 10));
  Cvar<double> ratio = registry.define<double>("test.ratio", 0.5, Meta("A ratio.").withRange(0, 1));
  Cvar<glm::vec3> where = registry.define<glm::vec3>("test.where", glm::vec3(0), Meta("A place.").withRange(-1, 1));
  Cvar<std::uint64_t> big = registry.define<std::uint64_t>("test.big", 0, Meta("Big.").withRange(0, 1e15));

  CHECK(set(registry, "test.count", "1"));
  CHECK(set(registry, "test.count", "10"));
  CHECK(contains(refused(registry, "test.count", "0"), "outside the range 1 to 10"));
  CHECK(contains(refused(registry, "test.count", "11"), "outside the range 1 to 10"));
  CHECK(count.get() == 10);
  CHECK(set(registry, "test.ratio", "1"));
  CHECK(contains(refused(registry, "test.ratio", "1.0000001"), "outside the range 0 to 1"));
  CHECK(contains(refused(registry, "test.ratio", "-0.0000001"), "outside the range 0 to 1"));
  CHECK(ratio.get() == 1.0);
  CHECK(set(registry, "test.where", "[1, -1, 0]"));
  CHECK(contains(refused(registry, "test.where", "[0, 0, 1.5]"), "component 2"));
  CHECK(contains(refused(registry, "test.where", "[-2, 0, 0]"), "component 0"));
  CHECK(where.get() == glm::vec3(1, -1, 0));
  // An integer past 2^53 is not rounded into the range.
  CHECK(set(registry, "test.big", "1000000000000000"));
  CHECK(contains(refused(registry, "test.big", "1000000000000001"), "outside the range"));
  CHECK(contains(refused(registry, "test.big", "18446744073709551615"), "outside the range"));
  CHECK(big.get() == 1'000'000'000'000'000ull);
}

TEST_CASE("a_default_outside_the_range_or_a_range_that_is_empty_or_inexact_is_a_programmers_mistake") {
#ifdef NDEBUG
  MESSAGE("skipped: an assert exists only without NDEBUG");
#else
  Failures failures;
  Registry registry;
  registry.define<std::int32_t>("test.low", 0, Meta("").withRange(1, 10));
  CHECK(contains(failures.first(), "outside its range"));
  failures.clear();
  registry.define<std::int32_t>("test.empty", 5, Meta("").withRange(10, 1));
  CHECK(failures.count() >= 1);
  CHECK(contains(failures.first(), "empty"));
  failures.clear();
  registry.define<std::int64_t>("test.exact", 0, Meta("").withRange(0, 9007199254740992.0));
  CHECK(contains(failures.first(), "2^53"));
  failures.clear();
  registry.define<float>("test.floaty", 0.0f, Meta("").withRange(0, 9007199254740992.0));
  CHECK(failures.count() == 0);
#endif
}

TEST_CASE("a_read_only_cvar_is_set_by_no_layer") {
  Registry registry;
  Cvar<std::string> build = registry.define<std::string>("test.build", "abc123", Meta("The build.").asReadOnly());

  CHECK(refused(registry, "test.build", "x") == "test.build is read only");
  CHECK(refused(registry, "test.build", "x", Layer::Override) == "test.build is read only");
  Report report = registry.loadDocument(Layer::User, R"({"test.build": "x"})", {.file = "user.json"});
  CHECK(!report.ok());
  REQUIRE(report.lines.size() == 1);
  CHECK(contains(report.lines[0], "user.json:1:16: error: $[\"test.build\"]: it is read only"));
  report = registry.applyAssignments("test.build=x");
  CHECK(!report.ok());
  CHECK(build.get() == "abc123");

  // A value that came before the definition is dropped with a warning in the same way.
  Registry early;
  Captured log;
  CHECK(early.loadDocument(Layer::Base, R"({"test.fixed": 5})").ok());
  Cvar<std::int32_t> fixed = early.define<std::int32_t>("test.fixed", 1, Meta("").asReadOnly());
  CHECK(fixed.get() == 1);
  CHECK(contains(log.text(), "base: test.fixed: it is read only"));
}

TEST_CASE("the_layers_stack_in_order_and_reset_goes_back_to_the_layer_below") {
  Registry registry;
  Cvar<std::int32_t> count = registry.define<std::int32_t>("test.count", 1);

  CHECK(registry.info("test.count")->source == Layer::Default);
  CHECK(set(registry, "test.count", "2", Layer::Base));
  CHECK(count.get() == 2);
  CHECK(registry.info("test.count")->source == Layer::Base);
  CHECK(set(registry, "test.count", "3", Layer::User));
  CHECK(count.get() == 3);
  CHECK(set(registry, "test.count", "4", Layer::Override));
  CHECK(count.get() == 4);
  CHECK(registry.info("test.count")->source == Layer::Override);

  // A lower layer may be set while a higher one has the last word: no change in use.
  CHECK(!set(registry, "test.count", "30", Layer::User));
  CHECK(count.get() == 4);
  CHECK(!set(registry, "test.count", "20", Layer::Base));
  CHECK(count.get() == 4);

  CHECK(*registry.reset("test.count", Layer::Override));
  CHECK(count.get() == 30);
  CHECK(*registry.reset("test.count"));
  CHECK(count.get() == 20);
  CHECK(*registry.reset("test.count", Layer::Base));
  CHECK(count.get() == 1);
  CHECK(registry.info("test.count")->source == Layer::Default);
  // Resetting a layer that holds nothing changes nothing.
  CHECK(!*registry.reset("test.count"));
  CHECK(!*registry.reset("test.count", Layer::Override));
}

TEST_CASE("a_name_that_breaks_the_rules_is_a_failed_check_and_an_invalid_handle") {
  Failures failures;
  Registry registry;
  for (std::string_view bad : {"", "a", "ab", "nodot", "Upper.case", "a..b", ".a.b", "a.b.", "a.1b", "a.b-c",
                               "a.b c", "_a.b", "a._b", "a.b\n", "é.b"}) {
    failures.clear();
    Cvar<int> handle = registry.define<int>(bad, 1);
    CHECK_MESSAGE(!handle.valid(), "\"" << bad << "\"");
    CHECK_MESSAGE(failures.count() == 1, "\"" << bad << "\"");
    CHECK_MESSAGE(contains(failures.first(), "is not a cvar name"), "\"" << bad << "\"");
  }
  failures.clear();
  CHECK(registry.define<int>("a.b", 1).valid());
  CHECK(registry.define<int>("area_1.sub_name.leaf2", 1).valid());
  CHECK(registry.define<int>(std::string(96, 'x').replace(5, 1, "."), 1).valid());
  CHECK(!registry.define<int>(std::string(97, 'x').replace(5, 1, "."), 1).valid());
  CHECK(failures.count() == 1);
  CHECK(registry.names().size() == 3);
}

TEST_CASE("a_default_that_cannot_be_written_is_a_failed_check") {
  Failures failures;
  Registry registry;
  Cvar<float> nan = registry.define<float>("test.nan", std::numeric_limits<float>::quiet_NaN());
  CHECK(!nan.valid());
  CHECK(contains(failures.first(), "cannot be written"));
  CHECK(registry.names().empty());
}

TEST_CASE("defining_a_name_again_gives_the_same_cvar_and_another_type_or_default_is_noticed") {
  Failures failures;
  Captured log;
  Registry registry;
  Cvar<std::int32_t> first = registry.define<std::int32_t>("test.count", 5);
  CHECK(set(registry, "test.count", "9"));

  Cvar<std::int32_t> again = registry.define<std::int32_t>("test.count", 5);
  CHECK(again.valid());
  CHECK(again.get() == 9);
  CHECK(log.text().empty());
  CHECK(failures.count() == 0);

  Cvar<std::int32_t> other = registry.define<std::int32_t>("test.count", 6);
  CHECK(other.get() == 9);
  CHECK(contains(log.text(), "test.count is defined again with another default"));
  CHECK(*registry.reset("test.count"));
  CHECK(first.get() == 5);
  CHECK(other.get() == 5);

  Cvar<std::int64_t> wrong = registry.define<std::int64_t>("test.count", 5);
  CHECK(!wrong.valid());
  CHECK(contains(failures.first(), "another type"));
  CHECK(!registry.find<std::int64_t>("test.count").has_value());
  REQUIRE(registry.find<std::int32_t>("test.count").has_value());
  CHECK(registry.find<std::int32_t>("test.count")->get() == 5);
  CHECK(!registry.find<std::int32_t>("test.other").has_value());
  // An enum is not its underlying integer, and a vec3 is not a vec4.
  registry.define<Mode>("test.mode", Mode::Fast);
  registry.define<glm::vec3>("test.where", glm::vec3(0));
  CHECK(!registry.find<std::uint8_t>("test.mode").has_value());
  CHECK(!registry.find<glm::vec4>("test.where").has_value());
  CHECK(registry.find<Mode>("test.mode").has_value());
}

TEST_CASE("a_value_given_before_the_cvar_is_defined_waits_for_it_and_is_checked_then") {
  Captured log;
  Registry registry;
  Report report = registry.loadDocument(Layer::User, R"({
    // read at start-up, before the subsystems define anything
    "test.count": 12,
    "test.late": 1,
    "test.mode": "Slow",
    "test.bad": "not a number",
    "test.out": 500,
  })");
  CHECK(report.ok());
  CHECK(registry.undefinedNames(Layer::User) ==
        std::vector<std::string>{"test.bad", "test.count", "test.late", "test.mode", "test.out"});
  CHECK(!registry.get("test.count").has_value());

  Cvar<std::int32_t> count = registry.define<std::int32_t>("test.count", 1);
  CHECK(count.get() == 12);
  CHECK(registry.info("test.count")->source == Layer::User);
  Cvar<Mode> mode = registry.define<Mode>("test.mode", Mode::Fast);
  CHECK(mode.get() == Mode::Slow);
  Cvar<std::int32_t> bad = registry.define<std::int32_t>("test.bad", 3);
  CHECK(bad.get() == 3);
  CHECK(contains(log.text(), "user: test.bad: expected an integer, found a string"));
  Cvar<std::int32_t> out = registry.define<std::int32_t>("test.out", 4, Meta("").withRange(0, 100));
  CHECK(out.get() == 4);
  CHECK(contains(log.text(), "user: test.out: 500 is outside the range 0 to 100"));
  // What was taken or dropped is no longer waiting; what is still not defined is.
  CHECK(registry.undefinedNames(Layer::User) == std::vector<std::string>{"test.late"});
}

TEST_CASE("a_value_from_the_command_line_is_read_by_the_type_the_cvar_turns_out_to_have") {
  Captured log;
  Registry registry;
  Report report = registry.applyAssignments("test.title=42; test.where=[1,2,3];test.mode=Off;test.flag=1; test.num=7");
  CHECK(report.ok());
  CHECK(registry.undefinedNames(Layer::Override) ==
        std::vector<std::string>{"test.flag", "test.mode", "test.num", "test.title", "test.where"});

  // `42` is a number for a number and the text 42 for a string, because the type is known only now.
  Cvar<std::string> title = registry.define<std::string>("test.title", "x");
  CHECK(title.get() == "42");
  Cvar<glm::vec3> where = registry.define<glm::vec3>("test.where", glm::vec3(0));
  CHECK(where.get() == glm::vec3(1, 2, 3));
  Cvar<Mode> mode = registry.define<Mode>("test.mode", Mode::Fast);
  CHECK(mode.get() == Mode::Off);
  Cvar<bool> flag = registry.define<bool>("test.flag", false);
  CHECK(flag.get());
  CHECK(registry.info("test.flag")->source == Layer::Override);
  Cvar<std::int32_t> num = registry.define<std::int32_t>("test.num", 1, Meta("").withRange(0, 5));
  CHECK(num.get() == 1);
  CHECK(contains(log.text(), "command line: test.num: 7 is outside the range 0 to 5"));
  CHECK(registry.undefinedNames(Layer::Override).empty());
}

TEST_CASE("assignments_are_split_at_semicolons_outside_quotes_and_report_what_they_cannot_read") {
  Registry registry;
  Cvar<std::string> text = registry.define<std::string>("test.text", "");
  Cvar<std::int32_t> count = registry.define<std::int32_t>("test.count", 0);

  Report report = registry.applyAssignments(R"(test.text="a;b\"c;d"; test.count = 5 ;;  )");
  CHECK(report.ok());
  CHECK(text.get() == "a;b\"c;d");
  CHECK(count.get() == 5);

  report = registry.applyAssignments("nothing; Bad.Name=1; test.count=x; =3; test.count=6");
  CHECK(report.errors == 4);
  REQUIRE(report.lines.size() == 4);
  CHECK(contains(report.lines[0], "\"nothing\": expected name=value"));
  CHECK(contains(report.lines[1], "\"Bad.Name\" is not a cvar name"));
  CHECK(contains(report.lines[2], "test.count: expected an integer"));
  CHECK(contains(report.lines[3], "\"\" is not a cvar name"));
  CHECK(count.get() == 6);
  CHECK(registry.applyAssignments("").ok());
  CHECK(registry.applyAssignments(" ; ; ").ok());
}

TEST_CASE("the_environment_variable_is_read_like_an_assignment_list_and_nothing_happens_without_it") {
  Registry registry;
  Cvar<std::int32_t> count = registry.define<std::int32_t>("test.count", 0);
  char const *variable = "ENGINE_CVARS_TEST_ONLY";
#ifdef _WIN32
  _putenv_s(variable, "");
#else
  unsetenv(variable);
#endif
  CHECK(registry.applyEnvironment(variable).ok());
  CHECK(count.get() == 0);
#ifdef _WIN32
  _putenv_s(variable, "test.count=3;test.nothing=4");
#else
  setenv(variable, "test.count=3;test.nothing=4", 1);
#endif
  CHECK(registry.applyEnvironment(variable).ok());
  CHECK(count.get() == 3);
  CHECK(registry.undefinedNames(Layer::Override) == std::vector<std::string>{"test.nothing"});
#ifdef _WIN32
  _putenv_s(variable, "");
#else
  unsetenv(variable);
#endif
}

TEST_CASE("loading_a_document_makes_the_layer_the_file_and_names_it_lacks_are_cleared") {
  Registry registry;
  Cvar<std::int32_t> count = registry.define<std::int32_t>("test.count", 1);
  Cvar<std::int32_t> other = registry.define<std::int32_t>("test.other", 2);
  Cvar<std::string> title = registry.define<std::string>("test.title", "t");

  CHECK(registry.loadDocument(Layer::User, R"({"test.count": 10, "test.other": 20})").ok());
  CHECK(count.get() == 10);
  CHECK(other.get() == 20);

  // The edited file: one value changed, one name gone, one added.
  CHECK(registry.loadDocument(Layer::User, R"({"test.count": 11, "test.title": "x"})").ok());
  CHECK(count.get() == 11);
  CHECK(other.get() == 2);
  CHECK(title.get() == "x");
  CHECK(registry.info("test.other")->source == Layer::Default);

  // Loading the same text again changes nothing, and other layers are not touched.
  CHECK(set(registry, "test.other", "99", Layer::Base));
  CHECK(registry.loadDocument(Layer::User, R"({"test.count": 11, "test.title": "x"})").ok());
  CHECK(other.get() == 99);
  CHECK(registry.loadDocument(Layer::User, "{}").ok());
  CHECK(count.get() == 1);
  CHECK(title.get() == "t");
  CHECK(other.get() == 99);
}

TEST_CASE("a_document_that_does_not_parse_or_is_not_an_object_leaves_the_layer_as_it_was") {
  Registry registry;
  Cvar<std::int32_t> count = registry.define<std::int32_t>("test.count", 1);
  CHECK(registry.loadDocument(Layer::User, R"({"test.count": 10, "test.later": 1})").ok());

  Report report = registry.loadDocument(Layer::User, "{\n  \"test.count\": 5,\n  oops\n}", {.file = "cvars.json"});
  CHECK(!report.ok());
  REQUIRE(report.lines.size() == 1);
  CHECK(contains(report.lines[0], "cvars.json:3:3: error:"));
  CHECK(count.get() == 10);

  report = registry.loadDocument(Layer::User, "[1, 2]", {.file = "cvars.json"});
  CHECK(!report.ok());
  REQUIRE(report.lines.size() == 1);
  CHECK(contains(report.lines[0], "cvars.json:1:1: error: the document must be an object"));
  report = registry.loadDocument(Layer::User, "", {.file = "cvars.json"});
  CHECK(!report.ok());
  CHECK(count.get() == 10);
  CHECK(registry.undefinedNames(Layer::User) == std::vector<std::string>{"test.later"});
}

TEST_CASE("a_value_that_does_not_fit_is_reported_where_it_is_and_the_rest_of_the_document_is_taken") {
  Registry registry;
  Cvar<std::int32_t> count = registry.define<std::int32_t>("test.count", 1, Meta("").withRange(0, 5));
  Cvar<std::int32_t> good = registry.define<std::int32_t>("test.good", 1);
  Cvar<Mode> mode = registry.define<Mode>("test.mode", Mode::Fast);

  std::string const text =
      "{\n  \"test.count\": 50,\n  \"test.good\": 7,\n  \"test.mode\": \"Nope\",\n  \"Bad\": 1,\n}\n";
  Report report = registry.loadDocument(Layer::Base, text, {.file = "base.json"});
  CHECK(!report.ok());
  CHECK(report.errors == 3);
  REQUIRE(report.lines.size() == 3);
  CHECK(report.lines[0] == "base.json:2:17: error: $[\"test.count\"]: 50 is outside the range 0 to 5");
  CHECK(contains(report.lines[1], "base.json:4:16: error: $[\"test.mode\"]:"));
  CHECK(report.lines[2] ==
        "base.json:5:10: error: $.Bad: this is not a cvar name: area.name, in lower case letters, digits and _");
  CHECK(count.get() == 1);
  CHECK(good.get() == 7);
  CHECK(mode.get() == Mode::Fast);
  CHECK(registry.info("test.count")->source == Layer::Default);
}

TEST_CASE("only_a_report_of_twenty_lines_is_kept_and_the_rest_are_counted") {
  Registry registry;
  std::string text = "{";
  for (int i = 0; i < 30; ++i) {
    text += "\"Bad" + std::to_string(i) + "\": 1,";
  }
  text += "}";
  Report report = registry.loadDocument(Layer::User, text);
  CHECK(report.errors == 30);
  CHECK(report.lines.size() == Report::maxLines);
  CHECK(report.suppressed == 10);
}

TEST_CASE("a_document_has_a_version_and_a_limit_and_a_mod_may_only_set_names_under_its_prefix") {
  Registry registry;
  Cvar<std::int32_t> mine = registry.define<std::int32_t>("mymod.count", 1);
  Cvar<std::int32_t> engine = registry.define<std::int32_t>("jobs.workers", 1);

  CHECK(registry.loadDocument(Layer::Base, R"({"$version": 1, "mymod.count": 2, "$comment": "free"})").ok());
  CHECK(mine.get() == 2);
  Report report = registry.loadDocument(Layer::Base, R"({"$version": 2, "mymod.count": 3})");
  CHECK(!report.ok());
  CHECK(contains(report.lines[0], "this build reads version 1"));
  report = registry.loadDocument(Layer::Base, R"({"$version": "one", "mymod.count": 3})");
  CHECK(!report.ok());
  CHECK(mine.get() == 2);

  report = registry.loadDocument(Layer::Base, R"({"a.a": 1, "a.b": 2, "a.c": 3})", {.maxEntries = 2});
  CHECK(!report.ok());
  CHECK(contains(report.lines[0], "3 names; at most 2 are read"));
  CHECK(mine.get() == 2);

  report = registry.loadDocument(Layer::Base, R"({"mymod.count": 4, "jobs.workers": 64, "other.thing": 1})",
                                 {.file = "mod.json", .onlyPrefix = "mymod."});
  CHECK(report.errors == 2);
  CHECK(contains(report.lines[0], "mod.json:1:36: error: $[\"jobs.workers\"]: only names that start with \"mymod.\""));
  CHECK(mine.get() == 4);
  CHECK(engine.get() == 1);
  CHECK(registry.undefinedNames(Layer::Base).empty());

  // The limits of the parser are a document's too.
  std::string deep = "{\"mymod.count\": ";
  deep += std::string(100, '[');
  report = registry.loadDocument(Layer::Base, deep);
  CHECK(!report.ok());
  CHECK(mine.get() == 4);
}

TEST_CASE("the_default_layer_is_the_code_and_cannot_be_loaded_set_or_reset") {
  Failures failures;
  Registry registry;
  Cvar<std::int32_t> count = registry.define<std::int32_t>("test.count", 1);
#ifndef NDEBUG
  Report report = registry.loadDocument(Layer::Default, "{}");
  CHECK(!report.ok());
  CHECK(failures.count() == 1);
  CHECK(!registry.set("test.count", "2", Layer::Default).has_value());
  CHECK(!registry.reset("test.count", Layer::Default).has_value());
  CHECK(failures.count() == 3);
#else
  CHECK(!registry.loadDocument(Layer::Default, "{}").ok());
  CHECK(!registry.set("test.count", "2", Layer::Default).has_value());
  CHECK(!registry.reset("test.count", Layer::Default).has_value());
#endif
  CHECK(count.get() == 1);
  CHECK(registry.undefinedNames(Layer::Default).empty());
}

TEST_CASE("a_dump_has_only_what_differs_from_the_layers_below_and_reads_back_to_the_same_values") {
  Registry registry;
  registry.define<std::int32_t>("test.count", 1);
  registry.define<std::string>("test.title", "t");
  registry.define<Mode>("test.mode", Mode::Fast);
  registry.define<glm::vec3>("test.where", glm::vec3(0));
  registry.define<float>("test.ratio", 0.1f);
  registry.define<std::int32_t>("test.session", 0, Meta("").unsaved());

  CHECK(registry.dumpLayer(Layer::User) == "{\n  \"$version\": 1\n}\n");

  set(registry, "test.count", "2");
  set(registry, "test.title", "two words");
  set(registry, "test.mode", "Off");
  set(registry, "test.where", "[1, 2.5, 3]");
  set(registry, "test.ratio", "0.2");
  set(registry, "test.session", "5");
  std::string const dump = registry.dumpLayer(Layer::User);
  CHECK(dump ==
        "{\n"
        "  \"$version\": 1,\n"
        "  \"test.count\": 2,\n"
        "  \"test.mode\": \"Off\",\n"
        "  \"test.ratio\": 0.2,\n"
        "  \"test.title\": \"two words\",\n"
        "  \"test.where\": [1.0, 2.5, 3.0]\n"
        "}\n");

  // Back to a value the layers below already give: no longer a difference.
  set(registry, "test.count", "1");
  CHECK(!contains(registry.dumpLayer(Layer::User), "test.count"));
  // ...but a value that differs from the base layer's is kept even when it equals the default.
  set(registry, "test.count", "7", Layer::Base);
  set(registry, "test.count", "1");
  CHECK(contains(registry.dumpLayer(Layer::User), "\"test.count\": 1"));
  CHECK(contains(registry.dumpLayer(Layer::Base), "\"test.count\": 7"));

  // The text reads back into a fresh registry to the same values.
  Registry fresh;
  CHECK(fresh.loadDocument(Layer::User, dump).ok());
  Cvar<std::int32_t> count = fresh.define<std::int32_t>("test.count", 1);
  Cvar<std::string> title = fresh.define<std::string>("test.title", "t");
  Cvar<Mode> mode = fresh.define<Mode>("test.mode", Mode::Fast);
  Cvar<glm::vec3> where = fresh.define<glm::vec3>("test.where", glm::vec3(0));
  Cvar<float> ratio = fresh.define<float>("test.ratio", 0.1f);
  Cvar<std::int32_t> session = fresh.define<std::int32_t>("test.session", 0, Meta("").unsaved());
  CHECK(count.get() == 2);
  CHECK(title.get() == "two words");
  CHECK(mode.get() == Mode::Off);
  CHECK(where.get() == glm::vec3(1, 2.5f, 3));
  CHECK(ratio.get() == 0.2f);
  CHECK(session.get() == 0);
}

TEST_CASE("a_dump_keeps_the_names_that_no_cvar_has_yet_in_order_among_the_rest") {
  Registry registry;
  CHECK(registry.loadDocument(Layer::User, R"({"zz.mod": {"deep": [1, 2]}, "aa.later": "x", "test.count": 4})").ok());
  Cvar<std::int32_t> count = registry.define<std::int32_t>("test.count", 1);
  CHECK(count.get() == 4);
  CHECK(registry.dumpLayer(Layer::User) ==
        "{\n"
        "  \"$version\": 1,\n"
        "  \"aa.later\": \"x\",\n"
        "  \"test.count\": 4,\n"
        "  \"zz.mod\": {\n"
        "    \"deep\": [1, 2]\n"
        "  }\n"
        "}\n");
}

TEST_CASE("a_float_survives_the_text_of_a_dump_with_every_bit") {
  Registry registry;
  Cvar<float> ratio = registry.define<float>("test.ratio", 99.0f);
  // The last two are the floats whose shortest text reads back as the neighbour through a double (Convert.cpp).
  for (float value : {0.1f, 1.0f / 3.0f, 16777216.0f, 1e-30f, 3.4028235e38f, -0.5f, std::bit_cast<float>(0x15ae43fdu),
                      std::bit_cast<float>(0x95ae43fdu)}) {
    // The exact value of the float as a double, in the shortest text that reads back as that double.
    static_cast<void>(registry.set("test.ratio", std::format("{}", static_cast<double>(value))));
    CHECK(std::bit_cast<std::uint32_t>(ratio.get()) == std::bit_cast<std::uint32_t>(value));

    Registry again;
    Cvar<float> back = again.define<float>("test.ratio", 99.0f);
    CHECK(again.loadDocument(Layer::User, registry.dumpLayer(Layer::User)).ok());
    CHECK(std::bit_cast<std::uint32_t>(back.get()) == std::bit_cast<std::uint32_t>(value));
  }
  // The text a value is shown as is the text that sets it again.
  Cvar<double> precise = registry.define<double>("test.precise", 0.0);
  set(registry, "test.precise", "0.1");
  std::string const shown = *registry.get("test.precise");
  CHECK(shown == "0.1");
  CHECK(!set(registry, "test.precise", shown));
  CHECK(precise.get() == 0.1);
}

TEST_CASE("info_says_what_a_cvar_is_and_where_its_value_comes_from") {
  Registry registry;
  registry.define<bool>("test.flag", true, Meta("A flag."));
  registry.define<std::int32_t>("test.count", 3, Meta("A count.").withRange(1, 9).withUnit("items"));
  registry.define<std::uint64_t>("test.size", 4);
  registry.define<float>("test.ratio", 0.5f);
  registry.define<double>("test.precise", 0.25);
  registry.define<std::string>("test.title", "two words");
  registry.define<Mode>("test.mode", Mode::Slow);
  registry.define<glm::vec3>("test.where", glm::vec3(1, 2, 3));
  registry.define<std::int8_t>("test.tiny", 1, Meta("").asHidden().restartOnly().asReadOnly().unsaved());

  CHECK(registry.info("test.flag")->type == "bool");
  CHECK(registry.info("test.count")->type == "int32");
  CHECK(registry.info("test.size")->type == "uint64");
  CHECK(registry.info("test.ratio")->type == "float");
  CHECK(registry.info("test.precise")->type == "double");
  CHECK(registry.info("test.title")->type == "string");
  CHECK(registry.info("test.mode")->type == "enum test.Mode");
  CHECK(registry.info("test.where")->type == "float[3]");
  CHECK(registry.info("test.tiny")->type == "int8");

  Info const count = *registry.info("test.count");
  CHECK(count.name == "test.count");
  CHECK(count.value == "3");
  CHECK(count.wanted == "3");
  CHECK(count.defaultValue == "3");
  CHECK(count.meta.help == "A count.");
  CHECK(count.meta.unit == "items");
  REQUIRE(count.meta.range.has_value());
  CHECK(count.meta.range->minimum == 1);
  CHECK(count.meta.range->maximum == 9);
  CHECK(!count.pendingRestart);
  CHECK(count.choices.empty());

  Info const mode = *registry.info("test.mode");
  CHECK(mode.value == "Slow");
  CHECK(mode.choices == std::vector<std::string>{"Fast", "Slow", "Off"});
  CHECK(registry.info("test.title")->value == "\"two words\"");
  CHECK(registry.info("test.where")->value == "[1.0,2.0,3.0]");
  CHECK(registry.info("test.flag")->value == "true");

  Info const tiny = *registry.info("test.tiny");
  CHECK(tiny.meta.hidden);
  CHECK(tiny.meta.restart);
  CHECK(tiny.meta.readOnly);
  CHECK(!tiny.meta.saved);

  CHECK(*registry.get("test.title") == "\"two words\"");
  CHECK(*registry.get("test.mode") == "Slow");
}

TEST_CASE("names_are_listed_by_prefix_in_byte_order_and_hidden_ones_only_when_asked_for") {
  Registry registry;
  registry.define<int>("zeta.one", 1);
  registry.define<int>("alpha.two", 1);
  registry.define<int>("alpha.one", 1);
  registry.define<int>("alpha.secret", 1, Meta("").asHidden());
  registry.define<int>("alphabet.soup", 1);

  CHECK(registry.names() == std::vector<std::string>{"alpha.one", "alpha.two", "alphabet.soup", "zeta.one"});
  CHECK(registry.names("alpha.") == std::vector<std::string>{"alpha.one", "alpha.two"});
  CHECK(registry.names("alpha") == std::vector<std::string>{"alpha.one", "alpha.two", "alphabet.soup"});
  CHECK(registry.names("alpha.", true) == std::vector<std::string>{"alpha.one", "alpha.secret", "alpha.two"});
  CHECK(registry.names("nothing").empty());
}

TEST_CASE("a_change_is_announced_once_at_the_next_dispatch_and_only_when_the_value_changed") {
  Heard heard;
  Registry registry(&heard.bus);
  registry.define<std::int32_t>("test.count", 1);
  registry.define<std::int32_t>("test.other", 1);
  CHECK(heard.names().empty());

  set(registry, "test.count", "2");
  CHECK(heard.bus.pendingCount() == 1);
  CHECK(heard.changes.empty());
  CHECK(heard.names() == std::vector<std::string>{"test.count"});
  CHECK(!heard.changes.size());

  set(registry, "test.count", "2");
  set(registry, "test.count", "3");
  set(registry, "test.other", "5");
  CHECK(*registry.reset("test.count"));
  CHECK(!*registry.reset("test.count"));
  CHECK(heard.names() == std::vector<std::string>{"test.count", "test.other", "test.count"});

  // A value that a higher layer hides does not change what is in use, so it is not announced.
  set(registry, "test.count", "9", Layer::Override);
  heard.names();
  set(registry, "test.count", "10", Layer::User);
  CHECK(heard.names().empty());
  // Nor is one that is refused.
  CHECK(!registry.set("test.count", "x").has_value());
  CHECK(heard.names().empty());
}

TEST_CASE("loading_a_document_announces_each_cvar_that_changed_in_name_order_after_all_are_updated") {
  Heard heard;
  Registry registry(&heard.bus);
  Cvar<std::int32_t> b = registry.define<std::int32_t>("test.b", 1);
  Cvar<std::int32_t> a = registry.define<std::int32_t>("test.a", 1);
  Cvar<std::int32_t> c = registry.define<std::int32_t>("test.c", 1);

  CHECK(registry.loadDocument(Layer::User, R"({"test.c": 3, "test.b": 2, "test.a": 1, "test.late": 1})").ok());
  CHECK(heard.names() == std::vector<std::string>{"test.b", "test.c"});
  CHECK(registry.loadDocument(Layer::User, R"({"test.c": 3, "test.b": 5})").ok());
  CHECK(heard.names() == std::vector<std::string>{"test.b"});
  CHECK(registry.loadDocument(Layer::User, "{}").ok());
  CHECK(heard.names() == std::vector<std::string>{"test.b", "test.c"});
  CHECK(a.get() == 1);
  CHECK(b.get() == 1);
  CHECK(c.get() == 1);
}

TEST_CASE("a_registry_without_a_bus_announces_nothing_and_a_value_given_early_is_no_event") {
  Heard heard;
  Registry quiet;
  Cvar<std::int32_t> count = quiet.define<std::int32_t>("test.count", 1);
  set(quiet, "test.count", "2");
  CHECK(count.get() == 2);
  CHECK(heard.names().empty());
  CHECK(quiet.bus() == nullptr);

  Registry registry(&heard.bus);
  CHECK(registry.bus() == &heard.bus);
  CHECK(registry.loadDocument(Layer::User, R"({"test.count": 5})").ok());
  Cvar<std::int32_t> early = registry.define<std::int32_t>("test.count", 1);
  CHECK(early.get() == 5);
  CHECK(heard.names().empty());
}

TEST_CASE("a_restart_cvar_keeps_the_value_in_use_once_start_up_is_over_and_says_what_the_next_run_gets") {
  Heard heard;
  Registry registry(&heard.bus);
  Cvar<std::uint32_t> workers = registry.define<std::uint32_t>("test.workers", 4, Meta("").restartOnly());
  registry.define<std::int32_t>("test.live", 1);
  CHECK(!registry.started());

  // During start-up it is like any other cvar: the files are read, then the owner reads the value.
  set(registry, "test.workers", "8");
  CHECK(workers.get() == 8);
  CHECK(!registry.info("test.workers")->pendingRestart);
  heard.names();

  registry.finishStartup();
  CHECK(registry.started());
  CHECK(set(registry, "test.workers", "16"));
  CHECK(workers.get() == 8);
  Info info = *registry.info("test.workers");
  CHECK(info.value == "8");
  CHECK(info.wanted == "16");
  CHECK(info.pendingRestart);
  CHECK(*registry.get("test.workers") == "8");
  CHECK(heard.names() == std::vector<std::string>{"test.workers"});
  REQUIRE(heard.bus.pendingCount() == 0);

  // Another change while it waits is announced too, and the cvars that are not restart ones are not held back.
  set(registry, "test.workers", "32");
  CHECK(workers.get() == 8);
  set(registry, "test.live", "2");
  CHECK(registry.get("test.live").value() == "2");
  CHECK(heard.names() == std::vector<std::string>{"test.workers", "test.live"});

  // Put back to what is in use: nothing is waiting any more, and that is announced as a change.
  heard.names();
  set(registry, "test.workers", "8");
  heard.bus.dispatch();
  REQUIRE(heard.changes.size() == 1);
  CHECK(heard.changes[0].name == "test.workers");
  CHECK(!heard.changes[0].pendingRestart);
  CHECK(!registry.info("test.workers")->pendingRestart);
  heard.changes.clear();

  set(registry, "test.workers", "2");
  heard.bus.dispatch();
  REQUIRE(heard.changes.size() == 1);
  CHECK(heard.changes[0].pendingRestart);
  CHECK(workers.get() == 8);

  // A loaded document is held back in the same way, and the dump says what the next run will have.
  CHECK(registry.loadDocument(Layer::User, R"({"test.workers": 12})").ok());
  CHECK(workers.get() == 8);
  CHECK(registry.info("test.workers")->wanted == "12");
  CHECK(contains(registry.dumpLayer(Layer::User), "\"test.workers\": 12"));

  // A cvar defined after start-up starts with its stored value: nothing has read it yet.
  CHECK(registry.loadDocument(Layer::User, R"({"test.workers": 12, "test.later": 6})").ok());
  Cvar<std::uint32_t> later = registry.define<std::uint32_t>("test.later", 1, Meta("").restartOnly());
  CHECK(later.get() == 6);
  CHECK(!registry.info("test.later")->pendingRestart);
}

TEST_CASE("handles_are_read_from_other_threads_while_the_owner_changes_the_value_and_none_is_torn") {
  Registry registry;
  Cvar<std::uint64_t> number = registry.define<std::uint64_t>("test.number", 0);
  Cvar<std::string> text = registry.define<std::string>("test.text", std::string(300, 'a'));
  Cvar<glm::vec3> where = registry.define<glm::vec3>("test.where", glm::vec3(0));

  std::atomic<bool> stop{false};
  std::atomic<int> reads{0};
  std::atomic<int> torn{0};
  std::vector<std::thread> readers;
  for (int i = 0; i < 4; ++i) {
    readers.emplace_back([&] {
      while (!stop.load()) {
        std::uint64_t const n = number.get();
        if (n != 0 && n != 0xFFFFFFFFFFFFFFFFull) {
          ++torn;
        }
        std::string const s = text.get();
        if (s.size() != 300 || s.find_first_not_of(s[0]) != std::string::npos) {
          ++torn;
        }
        glm::vec3 const v = where.get();
        if (v.x != v.y || v.y != v.z) {
          ++torn;
        }
        ++reads;
      }
    });
  }
  while (reads.load() == 0) {
    std::this_thread::yield();
  }
  for (int i = 0; i < 20000; ++i) {
    bool const even = i % 2 == 0;
    static_cast<void>(registry.set("test.number", even ? "18446744073709551615" : "0"));
    static_cast<void>(registry.set("test.text", even ? std::string(300, 'b') : std::string(300, 'a')));
    static_cast<void>(registry.set("test.where", even ? "[1, 1, 1]" : "[2, 2, 2]"));
  }
  stop = true;
  for (std::thread &reader : readers) {
    reader.join();
  }
  CHECK(torn.load() == 0);
  CHECK(reads.load() > 0);
}

TEST_CASE("a_string_cvar_refuses_text_that_is_not_utf_8_and_text_that_is_too_long") {
  Registry registry;
  Cvar<std::string> title = registry.define<std::string>("test.title", "ok");

  CHECK(contains(refused(registry, "test.title", std::string("bad \xff byte")), "not valid UTF-8"));
  CHECK(contains(refused(registry, "test.title", std::string("nul\0inside", 10)), "not valid UTF-8"));
  CHECK(contains(refused(registry, "test.title", std::string("\xed\xa0\x80")), "not valid UTF-8"));
  CHECK(set(registry, "test.title", "h\xc3\xa9llo \xe2\x82\xac"));
  CHECK(title.get() == "h\xc3\xa9llo \xe2\x82\xac");

  CHECK(set(registry, "test.title", std::string(maxStringBytes, 'x')));
  CHECK(title.get().size() == maxStringBytes);
  CHECK(contains(refused(registry, "test.title", std::string(maxStringBytes + 1, 'x')), "at most 65536 are kept"));
  CHECK(title.get().size() == maxStringBytes);

  // A long text in a document is held to the same size.
  std::string document = "{\"test.title\": \"" + std::string(maxStringBytes + 1, 'y') + "\"}";
  CHECK(!registry.loadDocument(Layer::User, document).ok());
  // The file is the layer: it had no usable value, so the user's value is gone and the default speaks.
  CHECK(title.get() == "ok");
}

TEST_CASE("the_registry_belongs_to_one_thread_until_another_adopts_it") {
#ifdef NDEBUG
  MESSAGE("skipped: an assert exists only without NDEBUG");
#else
  Failures failures;
  Registry registry;
  registry.define<int>("test.count", 1);
  CHECK(failures.count() == 0);

  std::thread other([&] { registry.names(); });
  other.join();
  CHECK(failures.count() == 1);
  CHECK(contains(failures.first(), "thread that made it"));

  failures.clear();
  std::thread adopter([&] {
    registry.adoptCurrentThread();
    registry.names();
    static_cast<void>(registry.set("test.count", "2"));
  });
  adopter.join();
  CHECK(failures.count() == 0);
  registry.adoptCurrentThread();
  CHECK(failures.count() == 0);
  CHECK(*registry.get("test.count") == "2");
#endif
}

TEST_CASE("a_range_is_checked_in_every_width_of_integer_and_of_float") {
  Registry registry;
  Cvar<std::int8_t> i8 = registry.define<std::int8_t>("test.i8", 0, Meta("").withRange(-100, 100));
  Cvar<std::int16_t> i16 = registry.define<std::int16_t>("test.i16", 0, Meta("").withRange(-1000, 1000));
  Cvar<std::int64_t> i64 = registry.define<std::int64_t>("test.i64", 0, Meta("").withRange(-1e15, 1e15));
  Cvar<std::uint8_t> u8 = registry.define<std::uint8_t>("test.u8", 10, Meta("").withRange(10, 200));
  Cvar<std::uint16_t> u16 = registry.define<std::uint16_t>("test.u16", 100, Meta("").withRange(100, 60000));
  Cvar<std::uint32_t> u32 = registry.define<std::uint32_t>("test.u32", 1, Meta("").withRange(1, 4e9));
  Cvar<float> f32 = registry.define<float>("test.f32", 0.0f, Meta("").withRange(-1.5, 2.5));
  Cvar<double> f64 = registry.define<double>("test.f64", 0.0, Meta("").withRange(-1.5, 2.5));

  CHECK(set(registry, "test.i8", "-100"));
  CHECK(set(registry, "test.i8", "100"));
  CHECK(contains(refused(registry, "test.i8", "101"), "outside the range -100 to 100"));
  CHECK(contains(refused(registry, "test.i8", "-101"), "outside the range -100 to 100"));
  CHECK(i8.get() == 100);

  CHECK(set(registry, "test.i16", "-1000"));
  CHECK(i16.get() == -1000);
  CHECK(set(registry, "test.i16", "1000"));
  CHECK(contains(refused(registry, "test.i16", "1001"), "outside the range"));
  CHECK(contains(refused(registry, "test.i16", "-1001"), "outside the range"));
  CHECK(i16.get() == 1000);

  CHECK(set(registry, "test.i64", "-1000000000000000"));
  CHECK(i64.get() == -1'000'000'000'000'000);
  CHECK(set(registry, "test.i64", "1000000000000000"));
  CHECK(contains(refused(registry, "test.i64", "-1000000000000001"), "outside the range"));
  CHECK(i64.get() == 1'000'000'000'000'000);

  CHECK(set(registry, "test.u8", "200"));
  CHECK(u8.get() == 200);
  CHECK(contains(refused(registry, "test.u8", "201"), "outside the range 10 to 200"));
  CHECK(contains(refused(registry, "test.u8", "9"), "outside the range 10 to 200"));
  CHECK(set(registry, "test.u8", "10"));

  CHECK(set(registry, "test.u16", "60000"));
  CHECK(u16.get() == 60000);
  CHECK(contains(refused(registry, "test.u16", "60001"), "outside the range"));
  CHECK(contains(refused(registry, "test.u16", "99"), "outside the range"));

  CHECK(set(registry, "test.u32", "4000000000"));
  CHECK(u32.get() == 4'000'000'000u);
  CHECK(contains(refused(registry, "test.u32", "4000000001"), "outside the range"));
  CHECK(contains(refused(registry, "test.u32", "0"), "outside the range"));

  CHECK(set(registry, "test.f32", "2.5"));
  CHECK(f32.get() == 2.5f);
  CHECK(set(registry, "test.f32", "-1.5"));
  CHECK(contains(refused(registry, "test.f32", "2.51"), "outside the range -1.5 to 2.5"));
  CHECK(contains(refused(registry, "test.f32", "-1.51"), "outside the range -1.5 to 2.5"));
  CHECK(f32.get() == -1.5f);

  CHECK(set(registry, "test.f64", "2.5"));
  CHECK(f64.get() == 2.5);
  CHECK(contains(refused(registry, "test.f64", "2.5000001"), "outside the range"));
  CHECK(contains(refused(registry, "test.f64", "-1.5000001"), "outside the range"));
}

TEST_CASE("text_with_spaces_tabs_or_line_ends_around_it_is_read_without_them_except_for_a_string") {
  Registry registry;
  Cvar<bool> flag = registry.define<bool>("test.flag", false);
  Cvar<Mode> mode = registry.define<Mode>("test.mode", Mode::Fast);
  Cvar<std::int32_t> count = registry.define<std::int32_t>("test.count", 0);
  Cvar<std::string> title = registry.define<std::string>("test.title", "");

  CHECK(set(registry, "test.flag", " \ttrue\r\n"));
  CHECK(flag.get());
  CHECK(set(registry, "test.flag", "\n0 "));
  CHECK(!flag.get());
  CHECK(set(registry, "test.mode", "\t Slow\r\n "));
  CHECK(mode.get() == Mode::Slow);
  CHECK(set(registry, "test.mode", " \"Off\" "));
  CHECK(mode.get() == Mode::Off);
  CHECK(set(registry, "test.count", "\t7\n"));
  CHECK(count.get() == 7);
  CHECK(set(registry, "test.title", " \"quoted\" "));
  CHECK(title.get() == "quoted");
  CHECK(set(registry, "test.title", "\t raw \n"));
  CHECK(title.get() == "\t raw \n");
}

TEST_CASE("a_command_line_value_for_a_read_only_cvar_that_is_defined_later_is_dropped_with_a_warning") {
  Captured log;
  Registry registry;
  CHECK(registry.applyAssignments("test.fixed=5").ok());
  Cvar<std::int32_t> fixed = registry.define<std::int32_t>("test.fixed", 1, Meta("").asReadOnly());
  CHECK(fixed.get() == 1);
  CHECK(contains(log.text(), "command line: test.fixed: it is read only"));
  CHECK(registry.undefinedNames(Layer::Override).empty());
  CHECK(registry.info("test.fixed")->source == Layer::Default);
}

TEST_CASE("a_document_may_have_exactly_as_many_names_as_the_limit_and_one_more_is_refused") {
  Registry registry;
  CHECK(registry.loadDocument(Layer::User, R"({"a.a": 1, "a.b": 2})", {.maxEntries = 2}).ok());
  CHECK(registry.undefinedNames(Layer::User) == std::vector<std::string>{"a.a", "a.b"});
  CHECK(registry.loadDocument(Layer::User, "{}", {.maxEntries = 0}).ok());
  CHECK(!registry.loadDocument(Layer::User, R"({"a.a": 1})", {.maxEntries = 0}).ok());
  // The members the format keeps for itself count too: they are in the document.
  CHECK(!registry.loadDocument(Layer::User, R"({"$version": 1, "a.a": 1})", {.maxEntries = 1}).ok());
}

TEST_CASE("loading_a_document_again_forgets_the_names_that_were_waiting_and_are_no_longer_in_it") {
  Registry registry;
  CHECK(registry.loadDocument(Layer::User, R"({"test.later": 1, "test.sooner": 2})").ok());
  CHECK(registry.undefinedNames(Layer::User) == std::vector<std::string>{"test.later", "test.sooner"});
  CHECK(registry.loadDocument(Layer::User, R"({"test.later": 3})").ok());
  CHECK(registry.undefinedNames(Layer::User) == std::vector<std::string>{"test.later"});
  Cvar<std::int32_t> later = registry.define<std::int32_t>("test.later", 0);
  CHECK(later.get() == 3);
  CHECK(registry.loadDocument(Layer::User, "{}").ok());
  CHECK(registry.undefinedNames(Layer::User).empty());

  // The command line's own text waits in a place of its own; a document for that layer replaces it too.
  CHECK(registry.applyAssignments("test.a=1;test.c=3").ok());
  CHECK(registry.loadDocument(Layer::Override, R"({"test.b": 2})").ok());
  CHECK(registry.undefinedNames(Layer::Override) == std::vector<std::string>{"test.b"});
  CHECK(registry.applyAssignments("test.d=4;test.a=1").ok());
  CHECK(registry.undefinedNames(Layer::Override) == std::vector<std::string>{"test.a", "test.b", "test.d"});
}

TEST_CASE("an_assignment_is_cut_at_its_first_equals_sign_and_a_string_value_loses_only_the_spaces_around_it") {
  Registry registry;
  Cvar<std::string> title = registry.define<std::string>("test.title", "");
  CHECK(registry.applyAssignments("test.title = hello ").ok());
  CHECK(title.get() == "hello");
  CHECK(registry.applyAssignments("test.title=a=b").ok());
  CHECK(title.get() == "a=b");
  CHECK(registry.applyAssignments("test.title=\" kept \"").ok());
  CHECK(title.get() == " kept ");
  CHECK(registry.applyAssignments("test.title=").ok());
  CHECK(title.get().empty());
  // The same for a name that waits.
  CHECK(registry.applyAssignments("test.later = x=y ").ok());
  Cvar<std::string> later = registry.define<std::string>("test.later", "");
  CHECK(later.get() == "x=y");
}

TEST_CASE("only_so_many_names_wait_on_the_command_line_and_one_that_waits_may_be_given_again") {
  Registry registry;
  std::string list;
  for (int i = 0; i < 10000; ++i) {
    list += "test.n" + std::to_string(i) + "=1;";
  }
  CHECK(registry.applyAssignments(list).ok());
  CHECK(registry.undefinedNames(Layer::Override).size() == 10000);
  Report report = registry.applyAssignments("test.extra=1");
  CHECK(!report.ok());
  REQUIRE(report.lines.size() == 1);
  CHECK(contains(report.lines[0], "too many names"));
  CHECK(registry.undefinedNames(Layer::Override).size() == 10000);
  CHECK(registry.applyAssignments("test.n5=2").ok());
  CHECK(registry.undefinedNames(Layer::Override).size() == 10000);
  Cvar<std::int32_t> n5 = registry.define<std::int32_t>("test.n5", 0);
  CHECK(n5.get() == 2);
  CHECK(registry.applyAssignments("test.extra=1").ok());
}

TEST_CASE("a_range_on_a_32_bit_integer_is_read_in_all_its_width") {
  Registry registry;
  Cvar<std::int32_t> small = registry.define<std::int32_t>("test.small", 50, Meta("").withRange(0, 100));
  Cvar<std::int32_t> big = registry.define<std::int32_t>("test.big", 50000, Meta("").withRange(40000, 100000));

  // 65636 is 100 plus 65536: cut to 16 bits it would look like an acceptable 100.
  CHECK(contains(refused(registry, "test.small", "65636"), "outside the range 0 to 100"));
  CHECK(contains(refused(registry, "test.small", "-65436"), "outside the range 0 to 100"));
  CHECK(small.get() == 50);
  // And 70000 is 4464 in 16 bits, which would look too small.
  CHECK(set(registry, "test.big", "70000"));
  CHECK(big.get() == 70000);
  CHECK(contains(refused(registry, "test.big", "39999"), "outside the range 40000 to 100000"));
}

TEST_CASE("a_document_for_any_layer_lands_in_that_layer_and_one_loaded_before_the_definition_waits_there") {
  Registry registry;
  Cvar<std::int32_t> early = registry.define<std::int32_t>("test.early", 1);
  CHECK(registry.loadDocument(Layer::Base, R"({"test.early": 2})").ok());
  CHECK(early.get() == 2);
  CHECK(registry.info("test.early")->source == Layer::Base);
  CHECK(registry.loadDocument(Layer::Override, R"({"test.early": 4})").ok());
  CHECK(early.get() == 4);
  CHECK(registry.info("test.early")->source == Layer::Override);
  // Nothing was written to the user's layer by either.
  CHECK(registry.dumpLayer(Layer::User) == "{\n  \"$version\": 1\n}\n");
  CHECK(registry.reset("test.early", Layer::Override).value());
  CHECK(early.get() == 2);
  CHECK(registry.info("test.early")->source == Layer::Base);

  // Values that wait for a cvar that is not defined yet keep their layer too.
  CHECK(registry.loadDocument(Layer::Base, R"({"test.late": 5})").ok());
  CHECK(registry.loadDocument(Layer::Override, R"({"test.late": 7})").ok());
  Cvar<std::int32_t> late = registry.define<std::int32_t>("test.late", 1);
  CHECK(late.get() == 7);
  CHECK(registry.info("test.late")->source == Layer::Override);
  CHECK(registry.reset("test.late", Layer::Override).value());
  CHECK(late.get() == 5);
  CHECK(registry.info("test.late")->source == Layer::Base);
}

TEST_CASE("a_number_in_a_message_is_written_as_a_person_would_not_with_an_exponent") {
  CHECK(formatNumber(0.0) == "0");
  CHECK(formatNumber(-0.0) == "0");
  CHECK(formatNumber(7.0) == "7");
  CHECK(formatNumber(-250.0) == "-250");
  CHECK(formatNumber(100000.0) == "100000");
  CHECK(formatNumber(1e9) == "1000000000");
  CHECK(formatNumber(-1e15) == "-1000000000000000");
  CHECK(formatNumber(9007199254740991.0) == "9007199254740991");
  CHECK(formatNumber(-9007199254740991.0) == "-9007199254740991");
  CHECK(formatNumber(0.5) == "0.5");
  CHECK(formatNumber(-1.5) == "-1.5");
  CHECK(formatNumber(2.5000001) == "2.5000001");
  CHECK(formatNumber(1e20) == "1e+20");
  CHECK(formatNumber(std::numeric_limits<double>::infinity()) == "inf");
  CHECK(formatNumber(std::numeric_limits<double>::quiet_NaN()) == "nan");
}

TEST_CASE("a_refused_number_and_its_range_are_written_in_full") {
  Registry registry;
  Cvar<std::int32_t> entries = registry.define<std::int32_t>("test.entries", 5, Meta("").withRange(1, 100000));
  CHECK(*registry.set("test.entries", "100000") == true);
  CHECK(entries.get() == 100000);
  CHECK(refused(registry, "test.entries", "100001") ==
        "test.entries: 100001 is outside the range 1 to 100000");
  CHECK(refused(registry, "test.entries", "2000000000") ==
        "test.entries: 2000000000 is outside the range 1 to 100000");
  Cvar<std::int32_t> floor = registry.define<std::int32_t>("test.floor", 100000, Meta("").withRange(100000, 200000));
  CHECK(refused(registry, "test.floor", "99999") == "test.floor: 99999 is outside the range 100000 to 200000");
  CHECK(floor.get() == 100000);
}
