#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Serialization/Type.hpp"

/**
 * @file
 * The column rules of a generator document (Docs/adr/014-generation-graph.md, section A, part 2): the small, **fixed** structure, not a language, that
 * turns fields into blocks for the voxel generator. The fields themselves are the nodes of the graph (`Gen/Graph.hpp`); these say which field is the
 * ground, what the ground is made of at each height, what is carved out of it, and where the sea is.
 *
 * Blocks are named in the document and the host passes a `Palette` that maps names to its own ids, so the document knows no block table and a name
 * that the palette does not have is a refusal that names the place (`compileGenerator`, `Gen/Generator.hpp`).
 *
 * Version 1 chooses a profile by the **surface level** (the ground's height after it is floored and clamped), where the ADR said "ranges on named
 * fields": other fields are for when something needs them.
 */
namespace gen {

/** @brief A block placed on a small share of the columns that a profile covers (grass tufts): one in `oneIn`, chosen by a hash of the column. */
struct CoverRule {
  /** The block's name in the palette. */
  std::string block;
  /** A power of two from 1 to 65,536: the test is `((hash(x, y, seed + this.seed) >> 8) & (oneIn - 1)) == 0`, the mask spike S3 uses. */
  std::uint32_t oneIn = 8;
  /** Added to the world's seed for this hash, so that two covers do not choose the same columns. */
  std::uint32_t seed = 0;
};
ENGINE_TYPE(CoverRule, "gen.CoverRule", 1, ENGINE_FIELD(block), ENGINE_FIELD(oneIn), ENGINE_FIELD(seed))

/** @brief What the ground is made of where the surface is in a range. The first profile that matches is the one used. */
struct Profile {
  /** The surface level, from here up (inclusive); absent is no lower limit. */
  std::optional<std::int64_t> from;
  /** The surface level, up to here (inclusive); absent is no upper limit. */
  std::optional<std::int64_t> to;
  /** The block at the surface. */
  std::string top;
  /** The blocks under the surface, for `soilDepth - 1` layers; below them is the base. */
  std::string soil;
  /** A block always placed on top of the surface (snow). Not with a cover. */
  std::optional<std::string> cap;
  /** A block placed on the surface now and then (grass tufts). Not with a cap. */
  std::optional<CoverRule> cover;
};
ENGINE_TYPE(Profile, "gen.Profile", 1, ENGINE_FIELD(from), ENGINE_FIELD(to), ENGINE_FIELD(top), ENGINE_FIELD(soil), ENGINE_FIELD(cap), ENGINE_FIELD(cover))

/** @brief Which field is the ground. */
struct SurfaceRule {
  /** The name of a node of the graph that gives a field (`F32`): the height, in blocks. */
  std::string field = "height";
  /** The surface level is the field's value, floored (a NaN is 0) and clamped to this range. */
  std::int64_t lowest = 2;
  std::int64_t highest = 124;
};
ENGINE_TYPE(SurfaceRule, "gen.SurfaceRule", 1, ENGINE_FIELD(field), ENGINE_FIELD(lowest), ENGINE_FIELD(highest))

/** @brief Caves: where a field is above a threshold, below the surface, the ground is taken out. */
struct CarveRule {
  /** The name of a node that gives a field (`F32`), evaluated at each block (x, y, z). */
  std::string field;
  /** A block is carved where the field is greater than this. */
  float threshold = 0.2f;
  /** Nothing is carved below this level. */
  std::int64_t lowest = 3;
  /** Nothing is carved within this many blocks of the surface (the ground's roof): a block at `z` is carved only if `z <= surface - margin`. */
  std::int64_t margin = 4;
};
ENGINE_TYPE(CarveRule, "gen.CarveRule", 1, ENGINE_FIELD(field), ENGINE_FIELD(threshold), ENGINE_FIELD(lowest), ENGINE_FIELD(margin))

/** @brief The sea: every block above the surface up to the level is this block. */
struct SeaRule {
  std::int64_t level = 36;
  std::string block = "water";
};
ENGINE_TYPE(SeaRule, "gen.SeaRule", 1, ENGINE_FIELD(level), ENGINE_FIELD(block))

/** @brief The rules of a column of the world. */
struct ColumnRules {
  /** How many blocks tall a column is. */
  std::int64_t height = 128;
  /** The block that fills the ground below the soil. */
  std::string base = "stone";
  /** The block of the empty space (and of what a cave takes out). */
  std::string empty = "air";
  /** The layers at the top of the ground that are `soil` (the surface layer is `top`): the ground is soil at `z > surface - soilDepth`. */
  std::int64_t soilDepth = 4;
  SurfaceRule surface;
  /** In order; the first whose range holds the surface level is used, and the last has no range, so that there is always one. */
  std::vector<Profile> profiles;
  std::optional<CarveRule> carve;
  std::optional<SeaRule> sea;
};
ENGINE_TYPE(ColumnRules, "gen.ColumnRules", 1, ENGINE_FIELD(height), ENGINE_FIELD(base), ENGINE_FIELD(empty), ENGINE_FIELD(soilDepth), ENGINE_FIELD(surface),
            ENGINE_FIELD(profiles), ENGINE_FIELD(carve), ENGINE_FIELD(sea))

/** @brief The host's block ids by name: what a document's names are resolved against. */
class Palette {
public:
  /** @brief Add a block. A name used twice keeps the first id (and says so by returning false). */
  bool add(std::string name, std::uint32_t id) { return ids_.emplace(std::move(name), id).second; }

  /** @brief The id of a block, if the palette has it. */
  std::optional<std::uint32_t> find(std::string_view name) const {
    auto const found = ids_.find(name);
    return found == ids_.end() ? std::nullopt : std::optional<std::uint32_t>(found->second);
  }

  std::size_t size() const { return ids_.size(); }

private:
  std::map<std::string, std::uint32_t, std::less<>> ids_;
};

} // namespace gen
