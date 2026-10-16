#include <string>
#include <string_view>

#include <doctest/doctest.h>
#include "VFS/Path.hpp"

namespace {

using namespace std::string_view_literals;
using vfs::isValidPath;
using vfs::isValidUtf8;
using vfs::nameProblem;
using vfs::pathProblem;

} // namespace

TEST_CASE("ordinary_paths_are_valid") {
  for (std::string_view const path : {
           "a"sv,
           "a.txt"sv,
           "Textures/grass.png"sv,
           "Data/blocks.ini"sv,
           "a/b/c/d.e.f"sv,
           ".hidden"sv,
           "x..y"sv,
           "a b"sv,
           "UPPER/lower/MiXed.Png"sv,
           "caf\xC3\xA9/\xC3\xA7.png"sv,
           "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E/\xE3\x83\x95\xE3\x82\xA1\xE3\x82\xA4\xE3\x83\xAB.txt"sv,
           "\xF0\x9F\x98\x80.png"sv,
       }) {
    CAPTURE(path);
    CHECK(isValidPath(path));
    CHECK(pathProblem(path).empty());
  }
}

TEST_CASE("names_that_only_look_like_reserved_ones_are_valid") {
  // The device names are exactly CON, PRN, AUX, NUL, COM1-9 and LPT1-9, before any dot. Near misses are fine.
  for (std::string_view const path : {"console.txt"sv, "com"sv, "com0"sv, "com10"sv, "lpt"sv, "lpt0"sv, "auxiliary"sv,
                                      "con1"sv, "nul1"sv, "prn2.txt"sv, "xcon"sv, "a/conx/b"sv}) {
    CAPTURE(path);
    CHECK(isValidPath(path));
  }
}

TEST_CASE("paths_that_are_not_well_formed_are_refused") {
  for (std::string_view const path : {
           ""sv,
           "/a"sv,
           "a/"sv,
           "/"sv,
           "a//b"sv,
           "."sv,
           ".."sv,
           "a/./b"sv,
           "a/../b"sv,
           "../x"sv,
           "a/.."sv,
       }) {
    CAPTURE(path);
    CHECK_FALSE(isValidPath(path));
    CHECK_FALSE(pathProblem(path).empty());
  }
}

TEST_CASE("paths_with_characters_a_system_cannot_store_are_refused") {
  for (std::string_view const path : {
           "a\\b"sv,
           "C:/x"sv,
           "C:\\x"sv,
           "a:b"sv,
           "a*"sv,
           "a?"sv,
           "a<b"sv,
           "a>b"sv,
           "a|b"sv,
           "a\"b"sv,
           "tab\there"sv,
           "line\nbreak"sv,
           "nul\0byte"sv,
           "del\x7f"sv,
       }) {
    CAPTURE(path);
    CHECK_FALSE(isValidPath(path));
  }
}

TEST_CASE("names_ending_in_a_dot_or_a_space_are_refused") {
  for (std::string_view const path : {"trailing."sv, "trailing "sv, "dir./file"sv, "dir /file"sv, "a/b."sv}) {
    CAPTURE(path);
    CHECK_FALSE(isValidPath(path));
  }
}

TEST_CASE("the_names_windows_reserves_are_refused_in_any_case_and_with_any_extension") {
  for (std::string_view const path : {
           "con"sv,    "CON"sv,        "Con.txt"sv, "aux.tar.gz"sv, "PRN"sv,       "nul"sv,       "Nul.png"sv,
           "com1"sv,   "COM9.txt"sv,   "lpt5"sv,    "Lpt1.log"sv,   "sub/con/f"sv, "x/COM3.ini"sv,
       }) {
    CAPTURE(path);
    CHECK_FALSE(isValidPath(path));
  }
}

TEST_CASE("a_path_that_is_not_utf8_is_refused") {
  for (std::string_view const path : {"bad\xFF"sv, "\xC0\x80"sv, "a/\x80/b"sv, "trunc\xE2\x82"sv}) {
    CAPTURE(path);
    CHECK_FALSE(isValidPath(path));
  }
}

TEST_CASE("every_refusal_says_why") {
  CHECK(pathProblem("") == "the path is empty");
  CHECK(pathProblem("/a") == "the path starts with '/'");
  CHECK(pathProblem("a/") == "the path ends with '/'");
  CHECK(pathProblem("a//b") == "a name is empty");
  CHECK(pathProblem("a/../b") == "'.' and '..' are not allowed");
  CHECK(pathProblem("a\\b") == "a name contains one of < > : \" / \\ | ? *");
  CHECK(pathProblem("a\tb") == "a name contains a control character");
  CHECK(pathProblem("x.") == "a name ends with a space or a dot");
  CHECK(pathProblem("con").starts_with("a name is one that Windows reserves"));
  CHECK(pathProblem("\xFF") == "a name is not valid UTF-8");
  CHECK(pathProblem(std::string(256, 'a')) == "a name is longer than 255 bytes");
  CHECK(pathProblem("fine/path.txt").empty());
}

TEST_CASE("a_name_is_at_most_255_bytes_not_characters") {
  CHECK(nameProblem(std::string(255, 'a')).empty());
  CHECK_FALSE(nameProblem(std::string(256, 'a')).empty());
  CHECK_FALSE(nameProblem(std::string(100000, 'a')).empty());

  // The limit is in bytes: Linux holds 255 of them, so a name of 85 three-byte characters (255 bytes) is fine and one
  // more character (258 bytes) is not, though Windows would take it.
  std::string euros;
  for (int i = 0; i < 85; ++i) {
    euros += "\xE2\x82\xAC";
  }
  REQUIRE(euros.size() == 255);
  CHECK(nameProblem(euros).empty());
  CHECK_FALSE(nameProblem(euros + "\xE2\x82\xAC").empty());

  // It is each name that is limited, not the path: a path of many names can be longer than 255.
  std::string path;
  for (int i = 0; i < 10; ++i) {
    path += (i == 0 ? "" : "/") + std::string(100, 'd');
  }
  CHECK(path.size() > 255);
  CHECK(pathProblem(path).empty());
  CHECK_FALSE(pathProblem(path + "/" + std::string(256, 'f')).empty());
}

TEST_CASE("a_name_is_one_step_of_a_path") {
  CHECK(nameProblem("grass.png").empty());
  CHECK_FALSE(nameProblem("").empty());
  CHECK_FALSE(nameProblem("a/b").empty()); // a '/' makes it a path, not a name
  CHECK_FALSE(nameProblem("..").empty());
}

TEST_CASE("utf8_is_checked_strictly") {
  for (std::string_view const text : {
           ""sv,
           "ascii"sv,
           "\xC2\x80"sv,             // U+0080, the first two-byte character
           "\xC3\xA9"sv,             // e acute
           "\xE2\x82\xAC"sv,         // euro sign
           "\xED\x9F\xBF"sv,         // U+D7FF, just below the surrogates
           "\xEE\x80\x80"sv,         // U+E000, just above them
           "\xF0\x9F\x98\x80"sv,     // an emoji
           "\xF4\x8F\xBF\xBF"sv,     // U+10FFFF, the last character
           "a\xC3\xA9z"sv,
       }) {
    CAPTURE(text);
    CHECK(isValidUtf8(text));
  }

  for (std::string_view const text : {
           "\x80"sv,                  // a continuation byte alone
           "\xBF"sv,
           "\xC0\x80"sv,              // overlong NUL
           "\xC1\xBF"sv,              // overlong DEL
           "\xC3"sv,                  // cut short
           "\xC3\x28"sv,              // lead byte, then not a continuation
           "\xE0\x80\x80"sv,          // overlong, three bytes
           "\xE0\x9F\xBF"sv,
           "\xED\xA0\x80"sv,          // U+D800, a surrogate
           "\xED\xBF\xBF"sv,          // U+DFFF, a surrogate
           "\xE2\x82"sv,              // cut short
           "\xF0\x80\x80\x80"sv,      // overlong, four bytes
           "\xF0\x8F\xBF\xBF"sv,
           "\xF4\x90\x80\x80"sv,      // U+110000, past the last character
           "\xF5\x80\x80\x80"sv,
           "\xF0\x9F\x98"sv,          // cut short
           "\xFF"sv,
           "\xFE"sv,
       }) {
    CAPTURE(text);
    CHECK_FALSE(isValidUtf8(text));
  }
}
