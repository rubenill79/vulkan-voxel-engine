// The column rules and the generator (Docs/adr/014-generation-graph.md, sections A and B): a document is checked against a palette (every refusal names its
// place), and a column of blocks is a pure function of its place and the seed. The columns are held, block for block, to a plain reference written here from
// the same rules (one cell at a time, one field call for each sample, none of the batching), over places that break careless code: negative origins, a
// billion away, widths from 1 to 64, caves down a column that crosses the gather's batch size, a sea, a cap, a cover, and a surface clamped at both ends.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <functional>
#include <limits>
#include <map>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "Gen/Generator.hpp"
#include "Gen/Graph.hpp"
#include "Gen/Rules.hpp"
#include "Jobs/JobSystem.hpp"
#include "Math/Hash.hpp"
#include "Math/Integer.hpp"
#include "Assert/Assert.hpp"
#include "Memory/Arena.hpp"
#include "Support/CanaryResource.hpp"
#include "Support/CountingResource.hpp"
#include "Support/GenFixtures.hpp"

namespace {

using gen::ColumnRequest;
using gen::ColumnRules;
using gen::GraphFile;
using gen_test::node;

using gen_test::palette;
using gen_test::s3Document;
using gen_test::s3Rules;
using enum gen_test::Block;

gen::Generator compiledGenerator(GraphFile const &document) {
  auto result = gen::compileGenerator(document, palette());
  REQUIRE_MESSAGE(result.has_value(), (result.has_value() ? std::string() : result.error().text()));
  return std::move(*result);
}

/** The blocks of a column as the sink sees them: `width * width * height` ids, the empty block where nothing was named, and how often each was named. */
struct Column {
  int width = 0;
  int height = 0;
  std::vector<std::uint32_t> blocks;
  std::vector<std::uint8_t> named;
  gen::ColumnStats stats;

  Column(int widthIn, int heightIn, std::uint32_t empty)
      : width(widthIn), height(heightIn), blocks(static_cast<std::size_t>(widthIn) * widthIn * heightIn, empty), named(blocks.size(), 0) {}

  std::size_t at(int x, int y, int z) const { return (static_cast<std::size_t>(y) * width + x) * height + z; }
  void set(int x, int y, int z, std::uint32_t block) {
    REQUIRE(x >= 0);
    REQUIRE(x < width);
    REQUIRE(y >= 0);
    REQUIRE(y < width);
    REQUIRE(z >= 0);
    REQUIRE(z < height);
    blocks[at(x, y, z)] = block;
    named[at(x, y, z)] = static_cast<std::uint8_t>(std::min<int>(named[at(x, y, z)] + 1, 255));
  }
};

Column generated(gen::Generator const &generator, ColumnRequest const &request, memory::Arena &arena) {
  Column column(request.width, generator.height, generator.empty);
  column.stats = gen::generateColumn(generator, request, [&column](int x, int y, int z, std::uint32_t block) { column.set(x, y, z, block); }, arena);
  return column;
}

Column generated(gen::Generator const &generator, ColumnRequest const &request) { return generated(generator, request, memory::threadScratch()); }

/** The fields of a reference run: what the graph's nodes are, written as the plain functions they are. */
struct Fields {
  std::function<float(double, double, std::uint32_t)> surface;
  std::function<float(double, double, double, std::uint32_t)> carve;
};

Fields s3Fields() { return {gen_test::terrainHeight, gen_test::terrainCave}; }

/**
 * The rules applied one cell at a time, with the same order of writes as the generator's (the ground up, the sea, then the cap or the cover), as plainly as
 * the ADR's section A says them: no batch, no gather, the field called for each sample.
 */
Column reference(ColumnRules const &rules, gen::Palette const &names, Fields const &fields, ColumnRequest const &request) {
  auto const id = [&names](std::string const &name) { return *names.find(name); };
  Column column(request.width, static_cast<int>(rules.height), id(rules.empty));
  column.stats.lowest = static_cast<int>(rules.height);
  column.stats.highest = 0;
  column.stats.caveBlocks = 0;
  for (int y = 0; y < request.width; ++y) {
    for (int x = 0; x < request.width; ++x) {
      std::int64_t const worldX = request.originX + x;
      std::int64_t const worldY = request.originY + y;
      float const field = fields.surface(static_cast<double>(worldX), static_cast<double>(worldY), request.seed);
      std::int64_t const surface = std::clamp(math::floorToInt64(field), rules.surface.lowest, rules.surface.highest);
      column.stats.lowest = std::min(column.stats.lowest, static_cast<int>(surface));
      column.stats.highest = std::max(column.stats.highest, static_cast<int>(surface));
      gen::Profile const *profile = &rules.profiles.back();
      for (gen::Profile const &candidate : rules.profiles) {
        if ((!candidate.from || surface >= *candidate.from) && (!candidate.to || surface <= *candidate.to)) {
          profile = &candidate;
          break;
        }
      }
      for (std::int64_t z = 0; z <= surface; ++z) {
        std::uint32_t block = z == surface ? id(profile->top) : z > surface - rules.soilDepth ? id(profile->soil) : id(rules.base);
        if (rules.carve && z >= rules.carve->lowest && z <= surface - rules.carve->margin &&
            fields.carve(static_cast<double>(worldX), static_cast<double>(worldY), static_cast<double>(z), request.seed) > rules.carve->threshold) {
          block = id(rules.empty);
          ++column.stats.caveBlocks;
        }
        column.set(x, y, static_cast<int>(z), block);
      }
      if (rules.sea) {
        for (std::int64_t z = surface + 1; z <= rules.sea->level; ++z) {
          column.set(x, y, static_cast<int>(z), id(rules.sea->block));
        }
      }
      if (profile->cap) {
        column.set(x, y, static_cast<int>(surface + 1), id(*profile->cap));
      } else if (profile->cover) {
        std::uint32_t const bits = math::hash(worldX, worldY, request.seed + profile->cover->seed);
        if (((bits >> 8) % profile->cover->oneIn) == 0u) {
          column.set(x, y, static_cast<int>(surface + 1), id(profile->cover->block));
        }
      }
    }
  }
  return column;
}

/** Block for block, and the stats; says where the first difference is. */
void expectSame(Column const &got, Column const &want) {
  REQUIRE(got.blocks.size() == want.blocks.size());
  std::size_t different = 0;
  std::size_t first = 0;
  for (std::size_t i = 0; i < got.blocks.size(); ++i) {
    if (got.blocks[i] != want.blocks[i] || got.named[i] != want.named[i]) {
      if (different == 0) {
        first = i;
      }
      ++different;
    }
  }
  CAPTURE(different);
  CAPTURE(first);
  CHECK(different == 0);
  CHECK(got.stats.lowest == want.stats.lowest);
  CHECK(got.stats.highest == want.stats.highest);
  CHECK(got.stats.caveBlocks == want.stats.caveBlocks);
}

/** A document with a constant surface and S3's caves, for the rules that want a known surface. */
GraphFile flatDocument(float surface, ColumnRules const &rules) {
  GraphFile document = gen_test::terrainGraph();
  for (gen::Node &each : document.nodes) {
    if (each.name == "height") {
      each = node("height", "f32.const", {}, {{"value", static_cast<double>(surface)}});
    }
  }
  document.columns = rules;
  return document;
}

Fields flatFields(float surface) {
  return {[surface](double, double, std::uint32_t) { return surface; }, gen_test::terrainCave};
}

std::string refusalOf(GraphFile const &document) {
  auto result = gen::compileGenerator(document, palette());
  REQUIRE_FALSE(result.has_value());
  return result.error().text();
}

bool mentions(std::string const &text, std::string const &fragment) { return text.find(fragment) != std::string::npos; }

} // namespace

// --- the document, checked ---

TEST_CASE("the_s3_document_compiles_and_its_names_are_the_palettes_ids") {
  gen::Generator const generator = compiledGenerator(s3Document());
  CHECK(generator.height == 128);
  CHECK(generator.base == Stone);
  CHECK(generator.empty == Air);
  CHECK(generator.soilDepth == 4);
  CHECK(generator.surfaceLowest == 2);
  CHECK(generator.surfaceHighest == 124);
  REQUIRE(generator.profiles.size() == 3);
  CHECK(generator.profiles[0].top == Sand);
  CHECK(generator.profiles[0].to == 37);
  CHECK(generator.profiles[1].cap == Snow);
  CHECK(generator.profiles[1].hasCap);
  CHECK(generator.profiles[1].from == 92);
  CHECK(generator.profiles[2].soil == Dirt);
  CHECK(generator.profiles[2].coverBlock == TallGrass);
  CHECK(generator.profiles[2].coverMask == 7u);
  CHECK(generator.profiles[2].coverSeed == 3u);
  CHECK(generator.carves);
  CHECK(generator.carveThreshold == 0.2f);
  CHECK(generator.carveLowest == 3);
  CHECK(generator.carveMargin == 4);
  CHECK(generator.hasSea);
  CHECK(generator.seaLevel == 36);
  CHECK(generator.seaBlock == Water);
  CHECK(generator.program.entries.size() == 2);
  CHECK(generator.program.entries[generator.surfaceEntry].name == "height");
  CHECK(generator.program.entries[generator.carveEntry].name == "cave");
}

TEST_CASE("a_document_with_no_carving_and_no_sea_makes_one_entry_and_no_gather") {
  ColumnRules rules = s3Rules();
  rules.carve.reset();
  rules.sea.reset();
  gen::Generator const generator = compiledGenerator(flatDocument(60.0f, rules));
  CHECK_FALSE(generator.carves);
  CHECK_FALSE(generator.hasSea);
  CHECK(generator.program.entries.size() == 1);
}

namespace {

struct Refusal {
  char const *what;
  std::function<void(GraphFile &)> change;
  char const *fragment;
};

} // namespace

TEST_CASE("every_refusal_of_the_rules_names_its_place_and_says_what_is_wrong") {
  std::vector<Refusal> const refusals = {
      {"no rules", [](GraphFile &d) { d.columns.reset(); }, "$.columns: the document has no column rules"},
      {"height 0", [](GraphFile &d) { d.columns->height = 0; }, "$.columns.height: is 0, not from 1 to 1024"},
      {"height over", [](GraphFile &d) { d.columns->height = 1025; }, "$.columns.height: is 1025, not from 1 to 1024"},
      {"negative soil", [](GraphFile &d) { d.columns->soilDepth = -1; }, "$.columns.soilDepth: is -1"},
      {"soil over the height", [](GraphFile &d) { d.columns->soilDepth = 129; }, "$.columns.soilDepth: is 129, not from 0 to 128"},
      {"unknown base", [](GraphFile &d) { d.columns->base = "granite"; }, "$.columns.base: \"granite\" is not a block of the palette"},
      {"unknown empty", [](GraphFile &d) { d.columns->empty = "vacuum"; }, "$.columns.empty: \"vacuum\" is not a block of the palette"},
      {"lowest below 0", [](GraphFile &d) { d.columns->surface.lowest = -1; }, "$.columns.surface.lowest: is -1, not from 0 to 127"},
      {"lowest at the height", [](GraphFile &d) { d.columns->surface.lowest = 128; }, "$.columns.surface.lowest: is 128, not from 0 to 127"},
      {"highest under lowest", [](GraphFile &d) { d.columns->surface.highest = 1; }, "$.columns.surface.highest: is 1, not from 2 to 126"},
      {"highest leaves no room", [](GraphFile &d) { d.columns->surface.highest = 127; }, "$.columns.surface.highest: is 127, not from 2 to 126"},
      {"no profile", [](GraphFile &d) { d.columns->profiles.clear(); }, "$.columns.profiles: there is no profile"},
      {"65 profiles", [](GraphFile &d) { d.columns->profiles.assign(65, d.columns->profiles.back()); }, "$.columns.profiles: 65 profiles, over the limit of 64"},
      {"a range that holds nothing", [](GraphFile &d) { d.columns->profiles[0].from = 50; }, "$.columns.profiles[0]: starts at 50 and ends at 37"},
      {"the last profile has a range", [](GraphFile &d) { d.columns->profiles[2].from = 3; }, "$.columns.profiles[2]: is the last profile and has a range"},
      {"the last profile has a range to", [](GraphFile &d) { d.columns->profiles[2].to = 3; }, "$.columns.profiles[2]: is the last profile and has a range"},
      {"unknown top", [](GraphFile &d) { d.columns->profiles[1].top = "slate"; }, "$.columns.profiles[1].top: \"slate\" is not a block of the palette"},
      {"unknown soil", [](GraphFile &d) { d.columns->profiles[0].soil = "clay"; }, "$.columns.profiles[0].soil: \"clay\" is not a block of the palette"},
      {"unknown cap", [](GraphFile &d) { d.columns->profiles[1].cap = "ice"; }, "$.columns.profiles[1].cap: \"ice\" is not a block of the palette"},
      {"a cap and a cover", [](GraphFile &d) { d.columns->profiles[2].cap = "snow"; }, "$.columns.profiles[2]: has a cap and a cover"},
      {"unknown cover", [](GraphFile &d) { d.columns->profiles[2].cover->block = "flowers"; },
       "$.columns.profiles[2].cover.block: \"flowers\" is not a block of the palette"},
      {"oneIn 0", [](GraphFile &d) { d.columns->profiles[2].cover->oneIn = 0; }, "$.columns.profiles[2].cover.oneIn: is 0, not a power of two from 1 to 65536"},
      {"oneIn 6", [](GraphFile &d) { d.columns->profiles[2].cover->oneIn = 6; }, "$.columns.profiles[2].cover.oneIn: is 6"},
      {"oneIn over", [](GraphFile &d) { d.columns->profiles[2].cover->oneIn = 131072; }, "$.columns.profiles[2].cover.oneIn: is 131072"},
      {"nan threshold", [](GraphFile &d) { d.columns->carve->threshold = std::numeric_limits<float>::quiet_NaN(); }, "$.columns.carve.threshold: is not a finite number"},
      {"infinite threshold", [](GraphFile &d) { d.columns->carve->threshold = std::numeric_limits<float>::infinity(); },
       "$.columns.carve.threshold: is not a finite number"},
      {"carve lowest below 0", [](GraphFile &d) { d.columns->carve->lowest = -2; }, "$.columns.carve.lowest: is -2, not from 0 to 128"},
      {"carve margin over", [](GraphFile &d) { d.columns->carve->margin = 129; }, "$.columns.carve.margin: is 129, not from 0 to 128"},
      {"sea level over", [](GraphFile &d) { d.columns->sea->level = 128; }, "$.columns.sea.level: is 128, not from 0 to 127"},
      {"sea level below 0", [](GraphFile &d) { d.columns->sea->level = -1; }, "$.columns.sea.level: is -1, not from 0 to 127"},
      {"unknown sea block", [](GraphFile &d) { d.columns->sea->block = "lava"; }, "$.columns.sea.block: \"lava\" is not a block of the palette"},
      {"no node for the surface", [](GraphFile &d) { d.columns->surface.field = "elevation"; }, "$.columns.surface.field: there is no node named \"elevation\""},
      {"no node for the caves", [](GraphFile &d) { d.columns->carve->field = "hollows"; }, "$.columns.carve.field: there is no node named \"hollows\""},
  };
  for (Refusal const &refusal : refusals) {
    CAPTURE(refusal.what);
    GraphFile document = s3Document();
    refusal.change(document);
    std::string const text = refusalOf(document);
    CAPTURE(text);
    CHECK(mentions(text, refusal.fragment));
  }
}

TEST_CASE("a_field_that_is_not_a_float_is_refused_with_the_rules_place_or_the_graphs") {
  // `x` is an F64 position: not a height. Whoever says so, the document is refused and the node is named.
  GraphFile document = s3Document();
  document.columns->surface.field = "x";
  std::string const text = refusalOf(document);
  CAPTURE(text);
  CHECK(mentions(text, "\"x\""));
}

TEST_CASE("a_name_in_a_message_is_clipped_so_a_huge_name_cannot_make_a_page_of_text") {
  GraphFile document = s3Document();
  document.columns->base = std::string(100000, 'q');
  document.columns->profiles[0].top = "line one\nline two";
  std::string const text = refusalOf(document);
  CHECK(text.size() < 2000);
  CHECK(text.find("line one\nline two") == std::string::npos);
  CHECK(mentions(text, "line one?line two"));
  CHECK(mentions(text, "..."));
}

TEST_CASE("the_graphs_problems_and_the_rules_problems_are_reported_together_graph_first") {
  GraphFile document = s3Document();
  document.nodes[3].op = "f64.scalee";
  document.columns->height = 0;
  std::string const text = refusalOf(document);
  CAPTURE(text);
  auto const graphAt = text.find("f64.scalee");
  auto const rulesAt = text.find("$.columns.height");
  REQUIRE(graphAt != std::string::npos);
  REQUIRE(rulesAt != std::string::npos);
  CHECK(graphAt < rulesAt);
}

TEST_CASE("many_problems_are_the_first_twenty_and_a_count_of_the_rest") {
  GraphFile document = s3Document();
  document.columns->profiles.assign(64, document.columns->profiles.back());
  for (gen::Profile &profile : document.columns->profiles) {
    profile.top = "nothing";
    profile.soil = "nothing";
  }
  auto result = gen::compileGenerator(document, palette());
  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().problems.size() == 20);
  CHECK(result.error().omitted > 0);
  CHECK(mentions(result.error().text(), "more"));
  // Exactly 64 profiles are the most there may be, so the only problems are the two unknown blocks of each: 128 in all, 20 of them said.
  CHECK(result.error().omitted == 128 - 20);
}

namespace {

/** The s3 document with `count` profiles that each name two blocks that the palette does not have. */
GraphFile withBrokenProfiles(std::size_t count) {
  GraphFile document = s3Document();
  document.columns->profiles.assign(count, document.columns->profiles.back());
  for (gen::Profile &profile : document.columns->profiles) {
    profile.top = "nothing";
    profile.soil = "nothing";
  }
  return document;
}

std::size_t problemsIn(GraphFile const &document) {
  auto result = gen::compileGenerator(document, palette());
  REQUIRE_FALSE(result.has_value());
  return result.error().problems.size() + result.error().omitted;
}

} // namespace

TEST_CASE("one_profile_over_the_limit_is_one_problem_and_the_profiles_beyond_the_limit_are_not_read") {
  GraphFile document = withBrokenProfiles(65);
  document.columns->profiles.back().top = "beyond";
  auto result = gen::compileGenerator(document, palette());
  REQUIRE_FALSE(result.has_value());
  // The limit's own sentence, then the 64 that are read (two each); the 65th is not looked at, so its block is never named.
  CHECK(result.error().problems.size() + result.error().omitted == 1 + 128);
  CHECK(result.error().text().find("over the limit of 64") != std::string::npos);
  CHECK(result.error().text().find("beyond") == std::string::npos);
  // And 64 are accepted by the limit (they are refused here only for their blocks): the sentence is not said.
  auto atTheLimit = gen::compileGenerator(withBrokenProfiles(64), palette());
  REQUIRE_FALSE(atTheLimit.has_value());
  CHECK(atTheLimit.error().text().find("over the limit") == std::string::npos);
}

TEST_CASE("the_count_of_problems_not_said_adds_up_the_graphs_and_the_rules") {
  GraphFile graphOnly = s3Document();
  graphOnly.nodes[3].op = "f64.scalee";
  GraphFile rulesOnly = withBrokenProfiles(64);
  GraphFile both = withBrokenProfiles(64);
  both.nodes[3].op = "f64.scalee";
  std::size_t const graphProblems = problemsIn(graphOnly);
  std::size_t const rulesProblems = problemsIn(rulesOnly);
  REQUIRE(graphProblems >= 1);
  REQUIRE(rulesProblems > 20); // so that the rules alone already have problems that are not said
  auto result = gen::compileGenerator(both, palette());
  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().problems.size() == 20);
  CHECK(result.error().problems.size() + result.error().omitted == graphProblems + rulesProblems);
}

// --- the columns, against the plain reference ---

TEST_CASE("columns_of_the_s3_rules_are_the_plain_references_block_for_block") {
  GraphFile const document = s3Document();
  gen::Generator const generator = compiledGenerator(document);
  struct Place {
    std::int64_t x;
    std::int64_t y;
    int width;
  };
  // The origin, a chunk to the left and below it, a few hundred kilometres away on each side, a billion away, a whole 64 wide, and the smallest.
  for (Place const &place : {Place{0, 0, 16}, Place{-16, -16, 16}, Place{4096, -32, 16}, Place{-999'984, 123'456, 16}, Place{1'000'000'000, -1'000'000'000, 16},
                             Place{-70, 90, 64}, Place{5, 5, 1}, Place{-1, -1, 2}, Place{300, 300, 33}, Place{0, 0, 5}}) {
    for (std::uint32_t const seed : {0u, 1337u, 0xFFFFFFF0u}) {
      ColumnRequest request;
      request.originX = place.x;
      request.originY = place.y;
      request.width = place.width;
      request.seed = seed;
      CAPTURE(place.x);
      CAPTURE(place.y);
      CAPTURE(place.width);
      CAPTURE(seed);
      expectSame(generated(generator, request), reference(*document.columns, palette(), s3Fields(), request));
    }
  }
}

TEST_CASE("a_world_of_columns_has_the_variety_the_tests_depend_on") {
  // The tests above would pass on a world of flat grass: say that this one has beaches, snow, caves, a sea and tufts, so that they hold what they are for.
  gen::Generator const generator = compiledGenerator(s3Document());
  std::map<std::uint32_t, std::size_t> counts;
  std::uint32_t caves = 0;
  for (std::int64_t chunk = 0; chunk < 24; ++chunk) {
    ColumnRequest request;
    request.originX = chunk * 16 * 7;
    request.originY = -chunk * 16 * 3;
    request.seed = 1337u;
    Column const column = generated(generator, request);
    caves += column.stats.caveBlocks;
    for (std::uint32_t const block : column.blocks) {
      ++counts[block];
    }
  }
  for (std::uint32_t const block : {Stone, Grass, Dirt, Sand, Snow, Water, TallGrass, Air}) {
    CAPTURE(block);
    CHECK(counts[block] > 0);
  }
  CHECK(caves > 0);
}

TEST_CASE("a_block_is_named_at_most_once_except_where_a_cap_or_a_cover_goes_over_the_sea_or_the_air") {
  gen::Generator const generator = compiledGenerator(s3Document());
  for (std::int64_t chunk = 0; chunk < 12; ++chunk) {
    ColumnRequest request;
    request.originX = chunk * 16 * 5;
    request.originY = chunk * 16 * 2 - 50;
    request.seed = 1337u;
    Column const column = generated(generator, request);
    for (int y = 0; y < 16; ++y) {
      for (int x = 0; x < 16; ++x) {
        for (int z = 0; z < column.height; ++z) {
          std::size_t const index = column.at(x, y, z);
          if (column.named[index] > 1) {
            // Twice: the sea at the surface plus one, and then the cap or the cover over it. No more than twice, and only there.
            CHECK(column.named[index] == 2);
            CHECK((column.blocks[index] == Snow || column.blocks[index] == TallGrass));
          }
        }
      }
    }
  }
}

TEST_CASE("the_rules_without_caves_or_a_sea_or_a_cover_are_still_the_plain_reference") {
  for (int variant = 0; variant < 8; ++variant) {
    ColumnRules rules = s3Rules();
    if ((variant & 1) != 0) {
      rules.carve.reset();
    }
    if ((variant & 2) != 0) {
      rules.sea.reset();
    }
    if ((variant & 4) != 0) {
      for (gen::Profile &profile : rules.profiles) {
        profile.cover.reset();
        profile.cap.reset();
      }
    }
    GraphFile document = gen_test::terrainGraph();
    document.columns = rules;
    gen::Generator const generator = compiledGenerator(document);
    CAPTURE(variant);
    for (std::int64_t chunk = 0; chunk < 6; ++chunk) {
      ColumnRequest request;
      request.originX = chunk * 16 - 40;
      request.originY = chunk * 48;
      request.seed = 99u + static_cast<std::uint32_t>(chunk);
      expectSame(generated(generator, request), reference(rules, palette(), s3Fields(), request));
    }
  }
}

TEST_CASE("the_numbers_of_the_rules_move_the_blocks_as_they_say") {
  // Each knob of the carving, the soil and the cover changed on its own: the reference reads the same numbers, and the world must follow, block for block.
  struct Knob {
    char const *what;
    std::function<void(ColumnRules &)> change;
  };
  std::vector<Knob> const knobs = {
      {"threshold 0.05", [](ColumnRules &r) { r.carve->threshold = 0.05f; }},
      {"threshold -0.3", [](ColumnRules &r) { r.carve->threshold = -0.3f; }},
      {"threshold 0.9", [](ColumnRules &r) { r.carve->threshold = 0.9f; }},
      {"carve lowest 0", [](ColumnRules &r) { r.carve->lowest = 0; }},
      {"carve lowest 40", [](ColumnRules &r) { r.carve->lowest = 40; }},
      {"margin 0", [](ColumnRules &r) { r.carve->margin = 0; }},
      {"margin 30", [](ColumnRules &r) { r.carve->margin = 30; }},
      {"soil 0", [](ColumnRules &r) { r.soilDepth = 0; }},
      {"soil 1", [](ColumnRules &r) { r.soilDepth = 1; }},
      {"soil 128", [](ColumnRules &r) { r.soilDepth = 128; }},
      {"cover one in one", [](ColumnRules &r) { r.profiles[2].cover->oneIn = 1; }},
      {"cover one in 65536", [](ColumnRules &r) { r.profiles[2].cover->oneIn = 65536; }},
      {"cover seed", [](ColumnRules &r) { r.profiles[2].cover->seed = 0xFFFFFFFFu; }},
      {"sea at 0", [](ColumnRules &r) { r.sea->level = 0; }},
      {"sea at 127", [](ColumnRules &r) { r.sea->level = 127; }},
      {"surface 20 to 60", [](ColumnRules &r) { r.surface.lowest = 20; r.surface.highest = 60; }},
      {"surface exactly one", [](ColumnRules &r) { r.surface.lowest = 70; r.surface.highest = 70; }},
      {"a shorter world", [](ColumnRules &r) { r.height = 100; r.surface.highest = 98; r.sea->level = 36; }},
      {"a taller world", [](ColumnRules &r) { r.height = 300; r.surface.highest = 298; }},
  };
  for (Knob const &knob : knobs) {
    CAPTURE(knob.what);
    ColumnRules rules = s3Rules();
    knob.change(rules);
    GraphFile document = gen_test::terrainGraph();
    document.columns = rules;
    gen::Generator const generator = compiledGenerator(document);
    for (std::int64_t chunk = 0; chunk < 3; ++chunk) {
      ColumnRequest request;
      request.originX = chunk * 16 + 8;
      request.originY = chunk * -16 - 8;
      request.seed = 1337u;
      expectSame(generated(generator, request), reference(rules, palette(), s3Fields(), request));
    }
  }
}

TEST_CASE("the_profile_is_chosen_by_the_surface_level_at_the_edges_of_its_range") {
  // A flat world at each level around the edges of S3's ranges (to 37, from 92): the first matching profile, and the last for the rest.
  for (float const surface : {2.0f, 36.0f, 37.0f, 37.9f, 38.0f, 91.0f, 91.99f, 92.0f, 124.0f}) {
    CAPTURE(surface);
    ColumnRules const rules = s3Rules();
    gen::Generator const generator = compiledGenerator(flatDocument(surface, rules));
    ColumnRequest request;
    request.originX = -8;
    request.originY = 24;
    request.width = 8;
    request.seed = 7u;
    Column const got = generated(generator, request);
    expectSame(got, reference(rules, palette(), flatFields(surface), request));
    // And the top block says which profile it was.
    auto const level = static_cast<int>(std::floor(surface));
    std::uint32_t const top = got.blocks[got.at(0, 0, level)];
    if (level <= 37) {
      CHECK(top == Sand);
    } else if (level >= 92) {
      CHECK(top == Stone);
    } else {
      CHECK(top == Grass);
    }
  }
}

TEST_CASE("a_surface_beyond_the_rules_range_is_clamped_to_it") {
  ColumnRules const rules = s3Rules();
  // Far above and far below: the highest (124) and the lowest (2) surface.
  for (float const surface : {1000.0f, 124.7f, 125.0f, -5.0f, 1.0f, 0.0f, -1.0e29f, 1.0e29f}) {
    CAPTURE(surface);
    gen::Generator const generator = compiledGenerator(flatDocument(surface, rules));
    ColumnRequest request;
    request.width = 4;
    Column const got = generated(generator, request);
    int const expected = surface > 124.0f ? 124 : surface < 2.0f ? 2 : static_cast<int>(surface);
    CHECK(got.stats.lowest == expected);
    CHECK(got.stats.highest == expected);
    expectSame(got, reference(rules, palette(), flatFields(surface), request));
  }
}

TEST_CASE("a_column_whose_carving_points_cross_the_gathers_batch_gives_the_plain_reference") {
  // A tall world (1000 blocks, a surface at 990) with caves: about 980 points a column, so 4 columns fill a gather's 4096 and a 16 x 16 footprint is
  // 64 batches, each ending where a column ends and the next beginning a new one.
  ColumnRules rules = s3Rules();
  rules.height = 1000;
  rules.surface = {"height", 10, 990};
  rules.sea->level = 40;
  gen::Generator const generator = compiledGenerator(flatDocument(990.0f, rules));
  for (int const width : {1, 4, 5, 16}) {
    CAPTURE(width);
    ColumnRequest request;
    request.originX = -3;
    request.originY = 11;
    request.width = width;
    request.seed = 5u;
    Column const got = generated(generator, request);
    CHECK(got.stats.caveBlocks > 0);
    expectSame(got, reference(rules, palette(), flatFields(990.0f), request));
  }
}

TEST_CASE("the_tallest_world_the_rules_allow_with_the_widest_column_still_fits_the_gather") {
  ColumnRules rules = s3Rules();
  rules.height = 1024;
  rules.surface = {"height", 2, 1022};
  rules.carve->margin = 0;
  rules.sea.reset();
  gen::Generator const generator = compiledGenerator(flatDocument(1022.0f, rules));
  ColumnRequest request;
  request.width = 3;
  request.seed = 2u;
  expectSame(generated(generator, request), reference(rules, palette(), flatFields(1022.0f), request));
}

TEST_CASE("generating_a_column_gives_the_scratch_back_and_asks_a_private_arena_for_nothing_the_second_time") {
  gen::Generator const generator = compiledGenerator(s3Document());
  ColumnRequest request;
  request.originX = 160;
  request.seed = 1337u;
  std::size_t const used = memory::threadScratch().usedBytes();
  Column const first = generated(generator, request);
  CHECK(memory::threadScratch().usedBytes() == used);

  support::CountingResource upstream;
  memory::ArenaOptions options;
  options.upstream = &upstream;
  memory::Arena arena(options);
  Column const a = generated(generator, request, arena);
  CHECK(arena.usedBytes() == 0);
  std::uint64_t const after = upstream.allocations.load();
  CHECK(after > 0);
  Column const b = generated(generator, request, arena);
  CHECK(arena.usedBytes() == 0);
  CHECK(upstream.allocations.load() == after);
  CHECK(a.blocks == first.blocks);
  CHECK(b.blocks == first.blocks);
}

TEST_CASE("a_column_is_the_same_whatever_else_was_generated_before_it_and_in_whatever_order") {
  gen::Generator const generator = compiledGenerator(s3Document());
  std::vector<ColumnRequest> requests;
  for (int i = 0; i < 12; ++i) {
    ColumnRequest request;
    request.originX = (i % 4) * 16 - 16;
    request.originY = (i / 4) * 16 - 16;
    request.seed = 1337u;
    requests.push_back(request);
  }
  std::vector<Column> inOrder;
  for (ColumnRequest const &request : requests) {
    inOrder.push_back(generated(generator, request));
  }
  for (int i = static_cast<int>(requests.size()) - 1; i >= 0; --i) {
    CHECK(generated(generator, requests[static_cast<std::size_t>(i)]).blocks == inOrder[static_cast<std::size_t>(i)].blocks);
  }
}

namespace {

constexpr int goldenChunksAcross = 6;

std::uint64_t worldHash(gen::Generator const &generator, std::size_t workers) {
  std::vector<std::uint64_t> hashes(goldenChunksAcross * goldenChunksAcross);
  jobs::JobSystem pool(workers);
  pool.parallelFor(hashes.size(), 1, [&](std::size_t first, std::size_t last) noexcept {
    for (std::size_t i = first; i < last; ++i) {
      ColumnRequest request;
      request.originX = static_cast<std::int64_t>(i % goldenChunksAcross) * 16 - 48;
      request.originY = static_cast<std::int64_t>(i / goldenChunksAcross) * 16 - 48;
      request.seed = 1337u;
      math::Hasher64 hasher;
      gen::generateColumn(generator, request, [&hasher](int x, int y, int z, std::uint32_t block) {
        hasher.add(static_cast<std::uint8_t>(x));
        hasher.add(static_cast<std::uint8_t>(y));
        hasher.add(static_cast<std::uint16_t>(z));
        hasher.add(block);
      });
      hashes[i] = hasher.digest();
    }
  });
  math::Hasher64 total;
  for (std::uint64_t const hash : hashes) {
    total.add(hash);
  }
  return total.digest();
}

// What every worker count must give for S3's rules, seed 1337, the 6 x 6 chunks around the origin (the order of the sink's calls included). This is the
// document's own output pinned in Core's tests; the pinned hash of the whole S3 slice, against the hand-written generator, is the spike's CTest entry.
constexpr std::uint64_t goldenWorldHash = 0x0116c8a8447902ecull;

} // namespace

TEST_CASE("the_world_around_the_origin_is_the_same_at_any_number_of_workers") {
  gen::Generator const generator = compiledGenerator(s3Document());
  std::uint64_t const reference = worldHash(generator, 0);
  for (std::size_t const workers : {std::size_t{1}, std::size_t{2}, std::size_t{4}, std::size_t{16}}) {
    CAPTURE(workers);
    CHECK(worldHash(generator, workers) == reference);
  }
  MESSAGE(std::format("golden world hash: 0x{:016x}", reference));
  CHECK(reference == goldenWorldHash);
}

// --- the places where the rules and the batching meet an edge, which a random world rarely reaches ---

namespace {

/** The terrain graph with `height` and `cave` made constants: a flat world whose caves are everywhere (above the threshold) or nowhere. */
GraphFile constantFieldsDocument(float surface, float cave, ColumnRules const &rules) {
  GraphFile document = flatDocument(surface, rules);
  for (gen::Node &each : document.nodes) {
    if (each.name == "cave") {
      each = node("cave", "f32.const", {}, {{"value", static_cast<double>(cave)}});
    }
  }
  return document;
}

int columnFailures = 0;
void countColumnFailure(assertion::Failure const &) { ++columnFailures; }

} // namespace

TEST_CASE("the_caves_reach_exactly_from_the_lowest_level_to_the_margin_below_the_surface") {
  // Caves everywhere: the blocks that are carved are the ones from `lowest` to `surface - margin`, both ends in, and a surface that leaves room for exactly one
  // block (`surface - margin == lowest`) carves that one.
  for (std::int64_t const lowest : {0, 1, 3}) {
    for (std::int64_t const margin : {0, 1, 4}) {
      ColumnRules rules = s3Rules();
      rules.surface.lowest = 0;
      rules.carve->lowest = lowest;
      rules.carve->margin = margin;
      rules.carve->threshold = 0.5f;
      // A column of one cell as well as of four: a surface that leaves room for exactly one block then gathers exactly one point for the field, the edge of "is there
      // anything to evaluate".
      for (int const width : {1, 2}) {
        for (int surface = 0; surface <= lowest + margin + 3; ++surface) {
          CAPTURE(lowest);
          CAPTURE(margin);
          CAPTURE(surface);
          CAPTURE(width);
          gen::Generator const generator = compiledGenerator(constantFieldsDocument(static_cast<float>(surface), 1.0f, rules));
          ColumnRequest request;
          request.originX = 5;
          request.originY = -3;
          request.width = width;
          request.seed = 9u;
          Fields const fields{[surface](double, double, std::uint32_t) { return static_cast<float>(surface); }, [](double, double, double, std::uint32_t) { return 1.0f; }};
          Column const got = generated(generator, request);
          expectSame(got, reference(rules, palette(), fields, request));
          std::int64_t const last = surface - margin;
          std::uint32_t const expected = last >= lowest ? static_cast<std::uint32_t>(last - lowest + 1) : 0u;
          CHECK(got.stats.caveBlocks == expected * static_cast<std::uint32_t>(width * width));
        }
      }
    }
  }
}

TEST_CASE("a_surface_that_depends_on_the_height_sees_height_zero_whatever_the_arena_held_before") {
  // The surface is evaluated at z = 0. The column makes that array itself, so a graph that reads `position.z` for its surface shows whether it was set.
  GraphFile document = flatDocument(0.0f, s3Rules());
  document.nodes.push_back(node("surfaceZ", "position.z"));
  document.nodes.push_back(node("surfaceZf", "f64.to_f32", {{"in", "surfaceZ"}}));
  document.nodes.push_back(node("c20", "f32.const", {}, {{"value", 20.0}}));
  for (gen::Node &each : document.nodes) {
    if (each.name == "height") {
      each = node("height", "f32.add", {{"a", "surfaceZf"}, {"b", "c20"}});
    }
  }
  gen::Generator const generator = compiledGenerator(document);
  memory::Arena arena;
  // Dirty the arena, with a column that is wider, so that the memory the next one is given holds numbers that are not zero.
  ColumnRequest wide;
  wide.originX = 1000;
  wide.originY = 1000;
  wide.width = 32;
  wide.seed = 3u;
  (void)generated(compiledGenerator(s3Document()), wide, arena);
  ColumnRequest request;
  request.originX = 40;
  request.originY = 41;
  request.width = 4;
  request.seed = 5u;
  Column const got = generated(generator, request, arena);
  CHECK(got.stats.lowest == 20);
  CHECK(got.stats.highest == 20);
}

TEST_CASE("a_width_outside_one_to_sixty_four_is_a_failed_assert_and_then_the_nearest_width") {
  gen::Generator const generator = compiledGenerator(s3Document());
  columnFailures = 0;
  assertion::ScopedHandler const handler{&countColumnFailure};
  struct Seen {
    int widest = -1;
    std::size_t calls = 0;
    std::vector<std::uint8_t> cells = std::vector<std::uint8_t>(64 * 64, 0);
    int outside = 0;
  };
  auto const walk = [&generator](int width) {
    Seen seen;
    ColumnRequest request;
    request.width = width;
    request.originX = -500;
    request.originY = 700;
    request.seed = 11u;
    (void)gen::generateColumn(generator, request, [&seen](int x, int y, int, std::uint32_t) {
      ++seen.calls;
      if (x < 0 || x >= 64 || y < 0 || y >= 64) {
        ++seen.outside;
        return;
      }
      seen.widest = std::max({seen.widest, x, y});
      seen.cells[static_cast<std::size_t>(y) * 64 + static_cast<std::size_t>(x)] = 1;
    });
    return seen;
  };
  auto const columnsOf = [](Seen const &seen) { return static_cast<std::size_t>(std::count(seen.cells.begin(), seen.cells.end(), std::uint8_t{1})); };

  Seen const none = walk(0);
  CHECK(none.outside == 0);
  CHECK(columnsOf(none) == 1);
  CHECK(none.widest == 0);
  Seen const negative = walk(-7);
  CHECK(columnsOf(negative) == 1);
  Seen const huge = walk(100);
  CHECK(huge.outside == 0);
  CHECK(columnsOf(huge) == 64 * 64);
  CHECK(huge.widest == 63);
  Seen const edge = walk(65);
  CHECK(columnsOf(edge) == 64 * 64);
#ifndef NDEBUG
  CHECK(columnFailures == 4); // each of the four: the assertion is a debug build's
#endif
  columnFailures = 0;
  Seen const widest = walk(64);
  Seen const one = walk(1);
  CHECK(columnsOf(widest) == 64 * 64);
  CHECK(columnsOf(one) == 1);
  CHECK(columnFailures == 0);
}

TEST_CASE("a_column_writes_nothing_past_the_end_of_the_arrays_it_takes_from_the_arena") {
  // As for the evaluator (`evaluate_writes_nothing_past_the_end_of_a_register_in_any_op`): every request of the arena is a block of its own with slack after it.
  // The first requests of a column are, in order, the x, y and z of its cells (doubles), the surface field (floats) and the surface levels (64-bit integers), and
  // with caves the gathered x, y and z and the carving field.
  gen::Generator const generator = compiledGenerator(s3Document());
  constexpr int width = 6;
  constexpr std::size_t cells = static_cast<std::size_t>(width) * width;
  constexpr std::size_t slack = 32;
  std::size_t const capacity = std::min(std::max(gen::gatherPoints, static_cast<std::size_t>(generator.height)), cells * static_cast<std::size_t>(generator.height));
  support::CanaryResource upstream;
  memory::ArenaOptions options;
  options.blockBytes = 1;
  options.upstream = &upstream;
  options.poisonFreed = false;
  memory::Arena arena(options);
  ColumnRequest request;
  request.originX = 12;
  request.originY = -40;
  request.width = width;
  request.seed = 1337u;
  (void)gen::generateColumn(generator, request, [](int, int, int, std::uint32_t) {}, arena);
  std::vector<std::size_t> const wanted = {cells * 8, cells * 8, cells * 8, cells * 4, cells * 8, capacity * 8, capacity * 8, capacity * 8, capacity * 4};
  REQUIRE(upstream.blocks.size() >= wanted.size());
  for (std::size_t i = 0; i < wanted.size(); ++i) {
    CAPTURE(i);
    CHECK(upstream.blocks[i].size == wanted[i] + slack);
    CHECK(support::CanaryResource::tailIntact(upstream.blocks[i], slack));
  }
}

TEST_CASE("a_document_that_breaks_the_height_is_checked_against_a_height_of_one_and_not_the_number_it_gave") {
  // The checks that come after a bad height are made against the smallest height there is, so what they say is the same for any bad number.
  for (std::int64_t const bad : {std::int64_t{0}, std::int64_t{-5}, std::int64_t{100000}}) {
    CAPTURE(bad);
    GraphFile document = s3Document();
    document.columns->height = bad;
    document.columns->soilDepth = 4;
    document.columns->surface.lowest = 2;
    document.columns->surface.highest = 124;
    std::string const text = refusalOf(document);
    CAPTURE(text);
    CHECK(mentions(text, "$.columns.height: "));
    CHECK(mentions(text, "$.columns.soilDepth: is 4, not from 0 to 1"));
    CHECK(mentions(text, "$.columns.surface.lowest: is 2, not from 0 to 0"));
    CHECK(mentions(text, "$.columns.surface.highest: is 124, not from 0 to -1"));
  }
}

TEST_CASE("a_highest_surface_is_held_to_zero_and_up_when_the_lowest_is_itself_refused") {
  GraphFile document = s3Document();
  document.columns->surface.lowest = 500; // not from 0 to 127
  document.columns->surface.highest = -3;
  std::string const text = refusalOf(document);
  CAPTURE(text);
  CHECK(mentions(text, "$.columns.surface.lowest: is 500, not from 0 to 127"));
  CHECK(mentions(text, "$.columns.surface.highest: is -3, not from 0 to 126"));
}

TEST_CASE("the_defaults_of_the_rules_are_the_documented_numbers") {
  // A document that leaves a field out gets these, so they are part of the format (and of every file that relies on them).
  ColumnRules const rules;
  CHECK(rules.height == 128);
  CHECK(rules.base == "stone");
  CHECK(rules.empty == "air");
  CHECK(rules.soilDepth == 4);
  CHECK(rules.surface.field == "height");
  CHECK(rules.surface.lowest == 2);
  CHECK(rules.surface.highest == 124);
  CHECK_FALSE(rules.carve.has_value());
  CHECK_FALSE(rules.sea.has_value());
  gen::CoverRule const cover;
  CHECK(cover.oneIn == 8u);
  CHECK(cover.seed == 0u);
  gen::CarveRule const carve;
  CHECK(carve.threshold == 0.2f);
  CHECK(carve.lowest == 3);
  CHECK(carve.margin == 4);
  gen::SeaRule const sea;
  CHECK(sea.level == 36);
  CHECK(sea.block == "water");
}

TEST_CASE("a_block_is_carved_only_where_the_field_is_greater_than_the_threshold_and_not_where_it_is_equal") {
  ColumnRules rules = s3Rules();
  rules.carve->threshold = 0.5f;
  for (float const cave : {0.25f, 0.5f, 0.5000001f, 0.75f}) {
    CAPTURE(cave);
    gen::Generator const generator = compiledGenerator(constantFieldsDocument(40.0f, cave, rules));
    ColumnRequest request;
    request.width = 2;
    request.seed = 3u;
    Fields const fields{[](double, double, std::uint32_t) { return 40.0f; }, [cave](double, double, double, std::uint32_t) { return cave; }};
    Column const got = generated(generator, request);
    expectSame(got, reference(rules, palette(), fields, request));
    CHECK((got.stats.caveBlocks > 0) == (cave > 0.5f));
  }
}

TEST_CASE("a_request_that_names_nothing_is_the_sixteen_wide_column_at_the_origin_of_world_zero") {
  ColumnRequest const request;
  CHECK(request.originX == 0);
  CHECK(request.originY == 0);
  CHECK(request.width == 16);
  CHECK(request.seed == 0u);
  // And what a request that names nothing generates is what the same request spelled out generates.
  gen::Generator const generator = compiledGenerator(s3Document());
  ColumnRequest spelled;
  spelled.originX = 0;
  spelled.originY = 0;
  spelled.width = 16;
  spelled.seed = 0u;
  expectSame(generated(generator, request), generated(generator, spelled));
  gen::ColumnStats const stats;
  CHECK(stats.highest == 0);
  CHECK(stats.caveBlocks == 0u);
}
