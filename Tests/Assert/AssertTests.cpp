#include <format>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <doctest/doctest.h>
#include "Assert/Assert.hpp"

namespace {

// A handler is a plain function pointer, so what it saw is kept here.
std::mutex seenMutex;
int seenCount = 0;
assertion::Kind seenKind = assertion::Kind::Assert;
std::string seenExpression;
std::string seenMessage;
std::string seenFile;
unsigned seenLine = 0;

void recordFailure(assertion::Failure const &failure) {
  std::lock_guard lock(seenMutex);
  ++seenCount;
  seenKind = failure.kind;
  seenExpression = std::string(failure.expression);
  seenMessage = std::string(failure.message);
  seenFile = failure.location.file_name();
  seenLine = failure.location.line();
}

void forgetFailures() {
  std::lock_guard lock(seenMutex);
  seenCount = 0;
  seenExpression.clear();
  seenMessage.clear();
  seenFile.clear();
  seenLine = 0;
}

int failures() {
  std::lock_guard lock(seenMutex);
  return seenCount;
}

void otherHandler(assertion::Failure const &) {}

// noinline so that the stack of a failure has a frame with this name in it.
[[gnu::noinline]] std::string stackFromAnInnerFunction() {
  std::string stack = assertion::stackTrace();
  stack += '\n'; // keeps the call from being a tail call, which would leave this function out of the stack
  return stack;
}

} // namespace

TEST_CASE("a_check_that_holds_does_nothing_and_never_builds_its_message") {
  assertion::ScopedHandler const handler(&recordFailure);
  forgetFailures();
  int messagesBuilt = 0;
  ENGINE_CHECK(1 + 1 == 2);
  ENGINE_CHECK(true, (++messagesBuilt, "never seen"));
  ENGINE_ASSERT(true, (++messagesBuilt, "never seen"));
  CHECK(failures() == 0);
  CHECK(messagesBuilt == 0);
}

TEST_CASE("a_failed_check_reports_the_expression_the_message_and_the_line") {
  assertion::ScopedHandler const handler(&recordFailure);
  forgetFailures();
  int const index = 7;
  int const size = 5;
  unsigned const line = __LINE__ + 1;
  ENGINE_CHECK(index < size, std::format("index {} of {}", index, size));
  REQUIRE(failures() == 1);
  CHECK(seenKind == assertion::Kind::Check);
  CHECK(seenExpression == "index < size");
  CHECK(seenMessage == "index 7 of 5");
  CHECK(seenLine == line);
  CHECK(seenFile.find("AssertTests.cpp") != std::string::npos);
}

TEST_CASE("a_failure_without_a_message_has_an_empty_one") {
  assertion::ScopedHandler const handler(&recordFailure);
  forgetFailures();
  ENGINE_CHECK(false);
  REQUIRE(failures() == 1);
  CHECK(seenExpression == "false");
  CHECK(seenMessage.empty());
}

TEST_CASE("a_check_is_active_in_every_build_and_an_assert_only_without_NDEBUG") {
  assertion::ScopedHandler const handler(&recordFailure);
  forgetFailures();
  int evaluated = 0;
  ENGINE_CHECK((++evaluated, false));
  CHECK(failures() == 1);
  CHECK(evaluated == 1);
  CHECK(seenKind == assertion::Kind::Check);

  forgetFailures();
  evaluated = 0;
  ENGINE_ASSERT((++evaluated, false), "a programmer's mistake");
#ifdef NDEBUG
  // Gone: not even evaluated.
  CHECK(failures() == 0);
  CHECK(evaluated == 0);
#else
  REQUIRE(failures() == 1);
  CHECK(evaluated == 1);
  CHECK(seenKind == assertion::Kind::Assert);
  CHECK(seenMessage == "a programmer's mistake");
#endif
}

TEST_CASE("a_handler_that_returns_lets_the_program_carry_on") {
  assertion::ScopedHandler const handler(&recordFailure);
  forgetFailures();
  int reached = 0;
  for (int i = 0; i < 3; ++i) {
    ENGINE_CHECK(i < 0, "always fails");
    ++reached;
  }
  CHECK(reached == 3);
  CHECK(failures() == 3);
}

TEST_CASE("scoped_handlers_nest_and_put_the_previous_one_back") {
  assertion::Handler const outside = assertion::handler();
  {
    assertion::ScopedHandler const outer(&recordFailure);
    CHECK(assertion::handler() == &recordFailure);
    {
      assertion::ScopedHandler const inner(&otherHandler);
      CHECK(assertion::handler() == &otherHandler);
    }
    CHECK(assertion::handler() == &recordFailure);
  }
  CHECK(assertion::handler() == outside);
}

TEST_CASE("the_default_handler_is_the_terminating_one_and_setting_null_brings_it_back") {
  assertion::ScopedHandler const scope(&recordFailure);
  assertion::Handler const previous = assertion::setHandler(nullptr);
  CHECK(previous == &recordFailure);
  CHECK(assertion::handler() == &assertion::terminate);
  // The scope puts &recordFailure back as it ends; setting it here too makes the order of the two plain.
  assertion::setHandler(previous);
  CHECK(assertion::handler() == &recordFailure);
}

TEST_CASE("the_description_names_the_expression_the_message_the_place_and_has_a_stack") {
  assertion::Failure const failure{assertion::Kind::Check, "a == b", "they must match",
                                   std::source_location::current()};
  std::string const text = assertion::describe(failure);
  CHECK(text.find("ENGINE_CHECK failed: a == b") != std::string::npos);
  CHECK(text.find("they must match") != std::string::npos);
  CHECK(text.find("AssertTests.cpp:" + std::to_string(failure.location.line())) != std::string::npos);
  CHECK(text.find("stack trace:") != std::string::npos);
  CHECK(text.back() == '\n');

  assertion::Failure const asserted{assertion::Kind::Assert, "x", {}, std::source_location::current()};
  CHECK(assertion::describe(asserted).find("ENGINE_ASSERT failed: x") != std::string::npos);
}

TEST_CASE("a_stack_trace_names_the_function_that_asked_for_it") {
  std::string const stack = stackFromAnInnerFunction();
  CHECK_FALSE(stack.empty());
  if (!assertion::stackTraceAvailable()) {
    MESSAGE("skipped: this build has no std::stacktrace");
    return;
  }
  // The frames of the assertion machinery are not in it; the caller's are, innermost first.
  CHECK(stack.find("stackFromAnInnerFunction") != std::string::npos);
  CHECK(stack.find("assertion::stackTrace") == std::string::npos);
  CHECK(stack.starts_with("   0: "));
}

TEST_CASE("failures_from_several_threads_are_all_seen") {
  assertion::ScopedHandler const handler(&recordFailure);
  forgetFailures();
  constexpr int threads = 4;
  constexpr int perThread = 500;
  std::vector<std::thread> pool;
  for (int t = 0; t < threads; ++t) {
    pool.emplace_back([] {
      for (int i = 0; i < perThread; ++i) {
        ENGINE_CHECK(i < 0, "from a thread");
      }
    });
  }
  for (std::thread &thread : pool) {
    thread.join();
  }
  CHECK(failures() == threads * perThread);
}

namespace {

// The macros are expressions that work where an assert did: inside a constexpr function, on the path that holds.
constexpr int divideEvenly(int a, int b) {
  ENGINE_ASSERT(b != 0, "division by zero");
  ENGINE_CHECK(a % b == 0, "not an even division");
  return a / b;
}

static_assert(divideEvenly(12, 4) == 3);

} // namespace

TEST_CASE("the_macros_work_inside_constexpr_functions") { CHECK(divideEvenly(20, 5) == 4); }
