#include <filesystem>
#include <string>
#include <thread>

#include <doctest/doctest.h>
#include "Platform/Directories.hpp"
#include "Platform/Thread.hpp"

TEST_CASE("a_thread_has_no_name_until_it_is_given_one_and_keeps_it_to_itself") {
  std::string beforeNaming;
  std::string afterNaming;
  std::string seenByAnotherThread;
  std::thread worker([&] {
    beforeNaming = std::string(platform::currentThreadName());
    platform::setCurrentThreadName("my-worker");
    afterNaming = std::string(platform::currentThreadName());
    std::thread other([&] { seenByAnotherThread = std::string(platform::currentThreadName()); });
    other.join();
    platform::setCurrentThreadName("renamed");
    afterNaming += "/" + std::string(platform::currentThreadName());
  });
  worker.join();
  CHECK(beforeNaming.empty());
  CHECK(afterNaming == "my-worker/renamed");
  CHECK(seenByAnotherThread.empty());
}

TEST_CASE("a_thread_name_over_31_bytes_is_cut") {
  std::string remembered;
  std::thread worker([&] {
    platform::setCurrentThreadName("a-name-that-is-much-longer-than-the-limit-of-any-system");
    remembered = std::string(platform::currentThreadName());
  });
  worker.join();
  CHECK(remembered == "a-name-that-is-much-longer-than");
  CHECK(remembered.size() == 31);
}

TEST_CASE("the_state_directory_is_absolute_named_after_the_application_and_not_created") {
  namespace fs = std::filesystem;
  std::string const name = "engine-tests-state-directory-that-does-not-exist";
  fs::path const path = platform::userStateDirectory(name);
  CHECK(path.is_absolute());
  CHECK(path.filename() == name);
  CHECK(path.has_parent_path());
  CHECK_FALSE(fs::exists(path));
}

TEST_CASE("the_state_directory_keeps_a_name_outside_ascii_as_it_is") {
  std::string const name = "Fábrica-工厂"; // the source file is UTF-8
  std::filesystem::path const path = platform::userStateDirectory(name);
  std::u8string const expected(reinterpret_cast<char8_t const *>(name.data()), name.size());
  CHECK(path.filename().u8string() == expected);
}
