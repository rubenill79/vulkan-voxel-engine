#include <cstdio>

#include "Check.hpp"

namespace test {

std::vector<Case> &cases() {
  static std::vector<Case> list;
  return list;
}

int &failures() {
  static int count = 0;
  return count;
}

} // namespace test

int main() {
  // Unbuffered, so that a crash inside a test still leaves the name of that test on the screen.
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  int failedCases = 0;
  for (test::Case const &testCase : test::cases()) {
    int const failuresBefore = test::failures();
    std::printf("[ RUN  ] %s\n", testCase.name);
    testCase.run();
    bool const failed = test::failures() != failuresBefore;
    std::printf("[ %s ] %s\n", failed ? "FAIL" : " OK ", testCase.name);
    failedCases += failed ? 1 : 0;
  }
  std::printf("%zu tests, %d failed\n", test::cases().size(), failedCases);
  return failedCases == 0 ? 0 : 1;
}
