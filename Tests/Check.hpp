#pragma once

#include <cstdio>
#include <vector>

// A minimal test harness: no framework yet (choosing one is a phase 1 call in Docs/ENGINE_PLAN.md).
//
//     TEST(name_of_what_is_checked) {
//       CHECK(1 + 1 == 2);
//     }
//
// CHECK stays active in Release builds, unlike assert(), and a failed CHECK does not stop the test, so one
// run reports every failure. Tests are run in registration order by Tests/Main.cpp; the executable's exit
// code is non-zero if any check failed.

namespace test {

struct Case {
  char const *name;
  void (*run)();
};

std::vector<Case> &cases();
int &failures();

struct Registrar {
  Registrar(char const *name, void (*run)()) { cases().push_back({name, run}); }
};

} // namespace test

#define TEST(name)                                                                                                     \
  static void name();                                                                                                  \
  static ::test::Registrar const registrar_##name(#name, &name);                                                       \
  static void name()

// Variadic so that an expression with a comma outside parentheses (countView<A, B>(r)) is one argument.
#define CHECK(...)                                                                                                     \
  do {                                                                                                                 \
    if (!(__VA_ARGS__)) {                                                                                              \
      ++::test::failures();                                                                                            \
      std::fprintf(stderr, "    CHECK failed: %s  (%s:%d)\n", #__VA_ARGS__, __FILE__, __LINE__);                       \
    }                                                                                                                  \
  } while (false)
