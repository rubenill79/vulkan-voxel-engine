// The scan of deterministic code for the calls that Docs/adr/002-determinism.md bans (its "Verification" item 6, a debt until ADR 014's generation
// graph paid it): the C library's and glm's math functions, the standard library's random engines and distributions, `std::hash`, `std::reduce` and
// containers whose order is unspecified. A scan is only worth something if it can find what it looks for, so its rules are tested first on text that
// has each banned call (and on text that looks like one and is not), and only then run over the sources.

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>

#ifndef ENGINE_SOURCE_DIR
#error "ENGINE_SOURCE_DIR is the repository's root: Tests/CMakeLists.txt defines it"
#endif

namespace {

/** What the scan looks for, and where. */
struct ScanOptions {
  /**
   * An unqualified call (`pow(a, b)`) counts too. Off for the math layer and the universe, where the engine's own `exp` and `log` are defined and
   * called inside `namespace math`; on for code that has none of its own.
   */
  bool unqualified = false;
  /** Also the containers and algorithms whose order is unspecified (`std::sort`, `std::unordered_map`...). */
  bool unordered = false;
};

struct Finding {
  std::size_t line = 0;
  std::string what;
  bool operator==(Finding const &) const = default;
};

/** Comments, string literals and character literals replaced by spaces (line ends kept, so that lines still count). */
std::string stripped(std::string_view text) {
  std::string out(text);
  std::size_t i = 0;
  auto const blank = [&out](std::size_t from, std::size_t to) {
    for (std::size_t k = from; k < to && k < out.size(); ++k) {
      if (out[k] != '\n') {
        out[k] = ' ';
      }
    }
  };
  while (i < text.size()) {
    char const c = text[i];
    if (c == '/' && i + 1 < text.size() && text[i + 1] == '/') {
      std::size_t end = text.find('\n', i);
      end = end == std::string_view::npos ? text.size() : end;
      blank(i, end);
      i = end;
    } else if (c == '/' && i + 1 < text.size() && text[i + 1] == '*') {
      std::size_t end = text.find("*/", i + 2);
      end = end == std::string_view::npos ? text.size() : end + 2;
      blank(i, end);
      i = end;
    } else if (c == 'R' && i + 1 < text.size() && text[i + 1] == '"' && (i == 0 || !(std::isalnum(static_cast<unsigned char>(text[i - 1])) != 0 || text[i - 1] == '_'))) {
      std::size_t const open = text.find('(', i + 2);
      if (open == std::string_view::npos) {
        blank(i, text.size());
        break;
      }
      std::string const closing = ")" + std::string(text.substr(i + 2, open - (i + 2))) + "\"";
      std::size_t end = text.find(closing, open);
      end = end == std::string_view::npos ? text.size() : end + closing.size();
      blank(i, end);
      i = end;
    } else if (c == '"') {
      std::size_t k = i + 1;
      while (k < text.size() && text[k] != '"' && text[k] != '\n') {
        k += text[k] == '\\' ? 2 : 1;
      }
      std::size_t const end = std::min(k + 1, text.size());
      blank(i, end);
      i = end;
    } else if (c == '\'' && !(i > 0 && (std::isalnum(static_cast<unsigned char>(text[i - 1])) != 0 || text[i - 1] == '_'))) {
      // (A quote after a letter or digit is a digit separator, `1'000'000`, not a character literal.)
      std::size_t k = i + 1;
      while (k < text.size() && text[k] != '\'' && text[k] != '\n') {
        k += text[k] == '\\' ? 2 : 1;
      }
      std::size_t const end = std::min(k + 1, text.size());
      blank(i, end);
      i = end;
    } else {
      ++i;
    }
  }
  return out;
}

bool isIdentifierCharacter(char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_'; }

/** The calls of the C library's `<cmath>` and glm's equivalents: the engine's own are in `math::`. */
std::set<std::string_view> const &mathFunctions() {
  static std::set<std::string_view> const names = {"sin",   "cos",  "tan",  "asin", "acos", "atan",  "atan2", "sinh",  "cosh",  "tanh",   "asinh",   "acosh",
                                                    "atanh", "exp",  "exp2", "expm1", "log",  "log2",  "log10", "log1p", "pow",   "cbrt",   "hypot",   "erf",
                                                    "erfc",  "tgamma", "lgamma", "fmod", "remainder", "remquo", "sincos", "rand", "srand"};
  return names;
}

/** Types and algorithms that are not the same on every standard library (or whose order is unspecified). */
std::set<std::string_view> const &alwaysBannedNames() {
  static std::set<std::string_view> const names = {"mt19937",       "mt19937_64",      "minstd_rand",  "minstd_rand0",           "random_device",   "default_random_engine",
                                                    "ranlux24",      "ranlux48",        "knuth_b",      "uniform_int_distribution", "uniform_real_distribution", "normal_distribution",
                                                    "bernoulli_distribution", "binomial_distribution", "poisson_distribution", "exponential_distribution",
                                                    "lognormal_distribution", "discrete_distribution", "shuffle", "random_shuffle", "reduce", "transform_reduce", "hash"};
  return names;
}

std::set<std::string_view> const &unorderedNames() {
  static std::set<std::string_view> const names = {"sort", "unordered_map", "unordered_set", "unordered_multimap", "unordered_multiset"};
  return names;
}

/** The banned things in `text`: each with the line it is on. */
std::vector<Finding> scan(std::string_view text, ScanOptions const &options = {}) {
  std::string const code = stripped(text);
  std::vector<Finding> findings;
  std::size_t line = 1;
  std::size_t i = 0;
  while (i < code.size()) {
    if (code[i] == '\n') {
      ++line;
      ++i;
      continue;
    }
    if (std::isdigit(static_cast<unsigned char>(code[i])) != 0) {
      // A number is skipped whole, with its suffix, exponent and digit separators, so that `1e5f` and `0x1f` are not read as an identifier that starts in
      // the middle of them.
      while (i < code.size() && (isIdentifierCharacter(code[i]) || code[i] == '\'' || code[i] == '.')) {
        ++i;
      }
      continue;
    }
    if (!isIdentifierCharacter(code[i])) {
      ++i;
      continue;
    }
    std::size_t const begin = i;
    while (i < code.size() && isIdentifierCharacter(code[i])) {
      ++i;
    }
    std::string_view const name(code.data() + begin, i - begin);

    // What comes before: `std::`, `glm::`, another qualifier, a leading `::`, a member access or nothing.
    std::size_t before = begin;
    while (before > 0 && (code[before - 1] == ' ' || code[before - 1] == '\t')) {
      --before;
    }
    bool qualified = false;
    std::string qualifier;
    bool member = false;
    if (before >= 2 && code[before - 1] == ':' && code[before - 2] == ':') {
      qualified = true;
      std::size_t q = before - 2;
      while (q > 0 && (code[q - 1] == ' ' || code[q - 1] == '\t')) {
        --q;
      }
      std::size_t const qualifierEnd = q;
      while (q > 0 && isIdentifierCharacter(code[q - 1])) {
        --q;
      }
      qualifier = code.substr(q, qualifierEnd - q);
    } else if (before >= 1 && (code[before - 1] == '.' || (code[before - 1] == '>' && before >= 2 && code[before - 2] == '-'))) {
      member = true;
    }
    std::size_t after = i;
    while (after < code.size() && (code[after] == ' ' || code[after] == '\t')) {
      ++after;
    }
    bool const call = after < code.size() && code[after] == '(';
    bool const standard = qualified && (qualifier == "std" || qualifier == "glm" || qualifier.empty());

    auto const report = [&](std::string const &what) { findings.push_back({line, what}); };
    if (mathFunctions().contains(name) && call && !member) {
      if (standard) {
        report((qualifier.empty() ? "::" : qualifier + "::") + std::string(name));
      } else if (!qualified && options.unqualified) {
        report(std::string(name));
      }
    } else if (alwaysBannedNames().contains(name) && standard && !member) {
      report((qualifier.empty() ? "::" : qualifier + "::") + std::string(name));
    } else if (options.unordered && unorderedNames().contains(name) && standard && !member) {
      report((qualifier.empty() ? "::" : qualifier + "::") + std::string(name));
    }
  }
  return findings;
}

std::string readFile(std::filesystem::path const &path) {
  std::ifstream file(path, std::ios::binary);
  std::ostringstream text;
  text << file.rdbuf();
  return text.str();
}

/** Every `.hpp` and `.cpp` under `directory`, sorted by name. */
std::vector<std::filesystem::path> sourcesUnder(std::filesystem::path const &directory) {
  std::vector<std::filesystem::path> paths;
  if (!std::filesystem::exists(directory)) {
    return paths;
  }
  for (auto const &entry : std::filesystem::recursive_directory_iterator(directory)) {
    if (entry.is_regular_file() && (entry.path().extension() == ".hpp" || entry.path().extension() == ".cpp")) {
      paths.push_back(entry.path());
    }
  }
  std::sort(paths.begin(), paths.end());
  return paths;
}

std::string describe(std::vector<Finding> const &findings) {
  std::string text;
  for (Finding const &finding : findings) {
    text += "line " + std::to_string(finding.line) + ": " + finding.what + "; ";
  }
  return text;
}

} // namespace

// --- the scan's own rules, on text ---

TEST_CASE("the_scan_finds_each_kind_of_banned_call") {
  struct Sample {
    char const *text;
    char const *what;
  };
  Sample const samples[] = {
      {"float f = std::pow(a, b);", "std::pow"},
      {"float f = std::exp(a);", "std::exp"},
      {"float f = std::exp (a);", "std::exp"},
      {"auto v = glm::pow(a, b);", "glm::pow"},
      {"auto v = glm::exp(a);", "glm::exp"},
      {"double s = ::sin(x);", "::sin"},
      {"double s = std::atan2(y, x);", "std::atan2"},
      {"double s = std::log2(x);", "std::log2"},
      {"std::normal_distribution<float> distribution;", "std::normal_distribution"},
      {"std::uniform_real_distribution<double> d(0, 1);", "std::uniform_real_distribution"},
      {"std::mt19937 engine(seed);", "std::mt19937"},
      {"std::random_device device;", "std::random_device"},
      {"int r = std::rand();", "std::rand"},
      {"auto h = std::hash<int>{}(3);", "std::hash"},
      {"float t = std::reduce(v.begin(), v.end());", "std::reduce"},
      {"std::shuffle(v.begin(), v.end(), engine);", "std::shuffle"},
  };
  for (Sample const &sample : samples) {
    CAPTURE(sample.text);
    std::vector<Finding> const findings = scan(sample.text);
    REQUIRE(findings.size() == 1);
    CHECK(findings[0].what == sample.what);
    CHECK(findings[0].line == 1);
  }
}

TEST_CASE("the_scan_finds_unqualified_calls_only_when_asked_to") {
  CHECK(scan("float f = pow(a, b);").empty());
  ScanOptions strict;
  strict.unqualified = true;
  std::vector<Finding> const findings = scan("float f = pow(a, b);\nfloat g = sin(c);\n", strict);
  REQUIRE(findings.size() == 2);
  CHECK(findings[0] == Finding{1, "pow"});
  CHECK(findings[1] == Finding{2, "sin"});
  // The same with a definition of the name that is not a call to the C library's: a member, a qualified engine function.
  CHECK(scan("v.pow(2); p->exp(3); math::pow(a, b); detail::exp(a); math::log(c);", strict).empty());
}

TEST_CASE("the_scan_finds_the_unordered_things_only_when_asked_to") {
  CHECK(scan("std::sort(v.begin(), v.end());").empty());
  CHECK(scan("std::unordered_map<int, int> table;").empty());
  ScanOptions strict;
  strict.unordered = true;
  CHECK(scan("std::sort(v.begin(), v.end());", strict).size() == 1);
  CHECK(scan("std::unordered_map<int, int> table;", strict).size() == 1);
  CHECK(scan("std::unordered_set<int> table;", strict).size() == 1);
  CHECK(scan("std::stable_sort(v.begin(), v.end());", strict).empty());
  CHECK(scan("std::map<int, int> table;", strict).empty());
}

TEST_CASE("the_scan_does_not_mistake_what_only_looks_like_a_banned_call") {
  ScanOptions strict;
  strict.unqualified = true;
  strict.unordered = true;
  char const *const innocent[] = {
      "float f = math::pow(a, b);",
      "float f = math::exp(a) + math::log(b);",
      "float f = std::fabs(a) + std::floor(b) + std::sqrt(c) + std::fma(a, b, c);",
      "float f = std::isfinite(a) ? 1.0f : 0.0f;",
      "// float f = std::pow(a, b);",
      "/* std::exp(a) */ float f = 1.0f;",
      "/* a block\n   of std::pow(a, b)\n   comment */ int x = 1;",
      "char const *s = \"std::pow(a, b)\";",
      "char const *s = \"a \\\" quote and std::exp(a)\";",
      "char c = '\"'; int x = 1;",
      "auto s = R\"(std::pow(a, b))\";",
      "auto s = R\"x(std::pow(a, b))x\";",
      "int power = 1; int expected = 2; float logical = 3.0f;",
      "float my_pow = 1.0f; float expo(float);",
      "int big = 1'000'000; float f = 1e5f; double d = 0x1f;",
      "x.reduce(); y->hash(); z.sort();",
      "std::string text = \"hash\"; auto hashed = 1;",
  };
  for (char const *text : innocent) {
    CAPTURE(text);
    std::vector<Finding> const findings = scan(text, strict);
    CHECK_MESSAGE(findings.empty(), describe(findings));
  }
}

TEST_CASE("the_scan_counts_lines_through_comments_and_strings") {
  char const *const text = "// one\n/* two\nthree */\nchar const *s = \"four\";\nfloat f = std::pow(a, b);\n";
  std::vector<Finding> const findings = scan(text);
  REQUIRE(findings.size() == 1);
  CHECK(findings[0].line == 5);
  // And a banned call that follows a comment on its own line, and one that follows a digit separator.
  std::vector<Finding> const more = scan("int big = 1'000; /* c */ float f = std::exp(a); int y = 2'000;\n");
  REQUIRE(more.size() == 1);
  CHECK(more[0].line == 1);
}

TEST_CASE("the_scan_gives_each_banned_call_of_a_line_and_nothing_twice") {
  std::vector<Finding> const findings = scan("float f = std::pow(a, std::exp(b)) + glm::pow(c, d);\n");
  REQUIRE(findings.size() == 3);
  CHECK(findings[0].what == "std::pow");
  CHECK(findings[1].what == "std::exp");
  CHECK(findings[2].what == "glm::pow");
}

// --- the real scan ---

TEST_CASE("the_generation_graph_uses_none_of_the_calls_adr_002_bans") {
  std::filesystem::path const root(ENGINE_SOURCE_DIR);
  std::vector<std::filesystem::path> files = sourcesUnder(root / "Core" / "Include" / "Gen");
  std::vector<std::filesystem::path> const sources = sourcesUnder(root / "Core" / "Src" / "Gen");
  files.insert(files.end(), sources.begin(), sources.end());
  // The scan is only a scan if it reads the files: a mistyped path would read none and pass.
  REQUIRE(files.size() >= 18);
  ScanOptions strict;
  strict.unqualified = true;
  strict.unordered = true;
  std::set<std::string> names;
  for (std::filesystem::path const &file : files) {
    names.insert(file.filename().string());
    std::string const text = readFile(file);
    REQUIRE(!text.empty());
    std::vector<Finding> const findings = scan(text, strict);
    CHECK_MESSAGE(findings.empty(), file.string() << ": " << describe(findings));
  }
  for (char const *expected : {"Graph.hpp", "Ops.hpp", "Program.hpp", "Evaluate.hpp", "Ops.cpp", "Program.cpp", "Evaluate.cpp", "Generator.hpp", "Generator.cpp", "Tile.cpp", "TileMesh.cpp"}) {
    CHECK_MESSAGE(names.contains(expected), expected);
  }
}

TEST_CASE("the_planets_far_terrain_uses_none_of_the_calls_adr_002_bans") {
  // ADR 015: the mapping, the sampler, the mesh and the selection are deterministic code (a sample point decides a hash and a picture), under the same scan as the graph.
  std::filesystem::path const root(ENGINE_SOURCE_DIR);
  std::vector<std::filesystem::path> files = sourcesUnder(root / "Core" / "Include" / "Planet");
  std::vector<std::filesystem::path> const sources = sourcesUnder(root / "Core" / "Src" / "Planet");
  files.insert(files.end(), sources.begin(), sources.end());
  REQUIRE(files.size() >= 16);
  ScanOptions strict;
  strict.unqualified = true;
  strict.unordered = true;
  std::set<std::string> names;
  for (std::filesystem::path const &file : files) {
    names.insert(file.filename().string());
    std::string const text = readFile(file);
    REQUIRE(!text.empty());
    std::vector<Finding> const findings = scan(text, strict);
    CHECK_MESSAGE(findings.empty(), file.string() << ": " << describe(findings));
  }
  for (char const *expected : {"Mapping.hpp", "Mapping.cpp", "Planet.hpp", "Planet.cpp", "Sampler.hpp", "Sampler.cpp", "Bounds.hpp", "Bounds.cpp", "Mesh.hpp", "Mesh.cpp", "Select.hpp", "Select.cpp", "Residency.hpp", "Residency.cpp", "Stream.hpp", "Stream.cpp"}) {
    CHECK_MESSAGE(names.contains(expected), expected);
  }
}

TEST_CASE("the_made_sky_and_the_catalogue_use_none_of_the_calls_adr_002_bans") {
  // ADR 021: the catalogue's order, the cooked form, the CSV and the procedural sky are deterministic code (a sky from a seed is the same on every machine); the photometry and the colour
  // of a star are made for a picture and are not under the scan.
  std::filesystem::path const root(ENGINE_SOURCE_DIR);
  ScanOptions strict;
  strict.unqualified = true;
  strict.unordered = true;
  for (char const *name : {"Catalogue.hpp", "Procedural.hpp", "CatalogueFile.hpp"}) {
    std::string const text = readFile(root / "Core" / "Include" / "Stars" / name);
    REQUIRE(!text.empty());
    std::vector<Finding> const findings = scan(text, strict);
    CHECK_MESSAGE(findings.empty(), name << ": " << describe(findings));
  }
  for (char const *name : {"Catalogue.cpp", "Procedural.cpp", "CatalogueFile.cpp"}) {
    std::string const text = readFile(root / "Core" / "Src" / "Stars" / name);
    REQUIRE(!text.empty());
    std::vector<Finding> const findings = scan(text, strict);
    CHECK_MESSAGE(findings.empty(), name << ": " << describe(findings));
  }
}

TEST_CASE("the_math_layer_and_the_universe_use_no_standard_library_math_functions") {
  // Their own `exp`, `log` and the rest are defined and called inside `namespace math`, so only the qualified calls are looked for here: `std::`,
  // `glm::` and a leading `::`, and the random engines and distributions.
  std::filesystem::path const root(ENGINE_SOURCE_DIR);
  std::vector<std::filesystem::path> files;
  for (char const *directory : {"Core/Include/Math", "Core/Src/Math", "Core/Include/Universe", "Core/Src/Universe"}) {
    std::vector<std::filesystem::path> const found = sourcesUnder(root / directory);
    files.insert(files.end(), found.begin(), found.end());
  }
  REQUIRE(files.size() >= 15);
  for (std::filesystem::path const &file : files) {
    std::vector<Finding> const findings = scan(readFile(file));
    CHECK_MESSAGE(findings.empty(), file.string() << ": " << describe(findings));
  }
}
