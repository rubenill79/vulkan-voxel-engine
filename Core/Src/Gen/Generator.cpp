#include "Gen/Generator.hpp"

#include <cmath>
#include <format>
#include <set>
#include <string_view>

namespace gen {

namespace {

constexpr std::size_t maxReported = 20;
constexpr std::int64_t mostHeight = 1'024;
constexpr std::size_t mostProfiles = 64;
constexpr std::uint32_t mostOneIn = 65'536;

/** What checking a document's rules remembers, and the problems it found (the first twenty and a count). */
struct Checker {
  Diagnostics diagnostics;
  Palette const &palette;

  void report(std::string text) {
    if (diagnostics.problems.size() < maxReported) {
      diagnostics.problems.push_back(std::move(text));
    } else {
      ++diagnostics.omitted;
    }
  }

  /** The id of a block, or a sentence that names where the name was written. */
  std::uint32_t block(std::string const &path, std::string const &name) {
    std::optional<std::uint32_t> const id = palette.find(name);
    if (!id) {
      report(std::format("{}: \"{}\" is not a block of the palette", path, clip(name)));
      return 0;
    }
    return *id;
  }

  /** `value` must be in [`low`, `high`]. */
  bool inRange(std::string const &path, std::int64_t value, std::int64_t low, std::int64_t high) {
    if (value < low || value > high) {
      report(std::format("{}: is {}, not from {} to {}", path, value, low, high));
      return false;
    }
    return true;
  }
};

} // namespace

std::expected<Generator, Diagnostics> compileGenerator(GraphFile const &document, Palette const &palette, Limits const &limits) {
  Checker checker{{}, palette};
  Generator generator;
  if (!document.columns) {
    checker.report("$.columns: the document has no column rules, so it makes fields and not blocks");
  }
  ColumnRules const rules = document.columns.value_or(ColumnRules{});

  // The sizes first: every other number is held against the height.
  bool const heightGood = checker.inRange("$.columns.height", rules.height, 1, mostHeight);
  std::int64_t const height = heightGood ? rules.height : 1;
  if (checker.inRange("$.columns.soilDepth", rules.soilDepth, 0, height)) {
    generator.soilDepth = static_cast<int>(rules.soilDepth);
  }
  generator.height = static_cast<int>(height);
  generator.base = checker.block("$.columns.base", rules.base);
  generator.empty = checker.block("$.columns.empty", rules.empty);

  bool const lowestGood = checker.inRange("$.columns.surface.lowest", rules.surface.lowest, 0, height - 1);
  // The cap or the cover sits one above the surface, so the highest surface leaves room for it.
  bool const highestGood = checker.inRange("$.columns.surface.highest", rules.surface.highest, lowestGood ? rules.surface.lowest : 0, height - 2);
  generator.surfaceLowest = lowestGood ? rules.surface.lowest : 0;
  generator.surfaceHighest = highestGood ? rules.surface.highest : 0;

  // The profiles.
  if (rules.profiles.empty()) {
    checker.report("$.columns.profiles: there is no profile, and the last one is what every surface falls back to");
  } else if (rules.profiles.size() > mostProfiles) {
    checker.report(std::format("$.columns.profiles: {} profiles, over the limit of {}", rules.profiles.size(), mostProfiles));
  }
  for (std::size_t i = 0; i < rules.profiles.size() && i < mostProfiles; ++i) {
    Profile const &profile = rules.profiles[i];
    std::string const path = std::format("$.columns.profiles[{}]", i);
    ResolvedProfile resolved;
    if (profile.from) {
      resolved.from = *profile.from;
    }
    if (profile.to) {
      resolved.to = *profile.to;
    }
    if (profile.from && profile.to && *profile.from > *profile.to) {
      checker.report(std::format("{}: starts at {} and ends at {}, so no surface is in it", path, *profile.from, *profile.to));
    }
    if (i + 1 == rules.profiles.size() && (profile.from || profile.to)) {
      checker.report(std::format("{}: is the last profile and has a range, so a surface outside it has none: the last one must have no `from` and no `to`", path));
    }
    resolved.top = checker.block(path + ".top", profile.top);
    resolved.soil = checker.block(path + ".soil", profile.soil);
    if (profile.cap && profile.cover) {
      checker.report(std::format("{}: has a cap and a cover, and only one of them may be there", path));
    }
    if (profile.cap) {
      resolved.hasCap = true;
      resolved.cap = checker.block(path + ".cap", *profile.cap);
    }
    if (profile.cover) {
      CoverRule const &cover = *profile.cover;
      resolved.hasCover = true;
      resolved.coverBlock = checker.block(path + ".cover.block", cover.block);
      resolved.coverSeed = cover.seed;
      if (cover.oneIn < 1 || cover.oneIn > mostOneIn || (cover.oneIn & (cover.oneIn - 1)) != 0) {
        checker.report(std::format("{}.cover.oneIn: is {}, not a power of two from 1 to {}", path, cover.oneIn, mostOneIn));
      } else {
        resolved.coverMask = cover.oneIn - 1;
      }
    }
    generator.profiles.push_back(resolved);
  }

  // The carving and the sea.
  if (rules.carve) {
    CarveRule const &carve = *rules.carve;
    generator.carves = true;
    if (!std::isfinite(carve.threshold)) {
      checker.report("$.columns.carve.threshold: is not a finite number");
    }
    generator.carveThreshold = carve.threshold;
    generator.carveLowest = carve.lowest;
    generator.carveMargin = carve.margin;
    checker.inRange("$.columns.carve.lowest", carve.lowest, 0, height);
    checker.inRange("$.columns.carve.margin", carve.margin, 0, height);
  }
  if (rules.sea) {
    generator.hasSea = true;
    generator.seaLevel = rules.sea->level;
    checker.inRange("$.columns.sea.level", rules.sea->level, 0, height - 1);
    generator.seaBlock = checker.block("$.columns.sea.block", rules.sea->block);
  }

  // The fields the rules name must be nodes of the graph: said here with the rules' own path, and the graph is compiled for whichever exist (so that
  // its own problems are reported in the same run).
  std::set<std::string_view> names;
  for (Node const &node : document.nodes) {
    names.insert(node.name);
  }
  std::vector<std::string> outputs;
  auto const field = [&](std::string const &path, std::string const &name) {
    if (!names.contains(name)) {
      checker.report(std::format("{}: there is no node named \"{}\"", path, clip(name)));
      return;
    }
    outputs.push_back(name);
  };
  field("$.columns.surface.field", rules.surface.field);
  if (rules.carve) {
    field("$.columns.carve.field", rules.carve->field);
  }

  std::expected<Program, Diagnostics> program = compile(document, outputs, limits);
  if (!program) {
    // The graph's own problems come first: they are the more basic ones.
    Diagnostics merged = std::move(program.error());
    for (std::string &problem : checker.diagnostics.problems) {
      if (merged.problems.size() < maxReported) {
        merged.problems.push_back(std::move(problem));
      } else {
        ++merged.omitted;
      }
    }
    merged.omitted += checker.diagnostics.omitted;
    return std::unexpected(std::move(merged));
  }
  if (!checker.diagnostics.problems.empty()) {
    return std::unexpected(std::move(checker.diagnostics));
  }

  // No problem, so both fields exist: the entries are in the order of `outputs`, the ground and then the carving field.
  generator.program = std::move(*program);
  generator.surfaceEntry = 0;
  generator.carveEntry = 1;
  return generator;
}

} // namespace gen
