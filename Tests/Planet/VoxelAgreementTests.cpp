#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "Gen/Evaluate.hpp"
#include "Gen/Graph.hpp"
#include "Gen/Program.hpp"
#include "Math/Random.hpp"
#include "Memory/Arena.hpp"
#include "Planet/Lattice.hpp"
#include "Planet/Mapping.hpp"
#include "Planet/Voxels.hpp"
#include "Serialization/Convert.hpp"

#ifndef ENGINE_SOURCE_DIR
#error "ENGINE_SOURCE_DIR is the repository's root: Tests/CMakeLists.txt defines it"
#endif

// The number that the plan asks of the voxel grid (Docs/adr/016-voxels-on-a-sphere.md, "What the coding has to show" 6): over the land columns of the planet scene's ground, **the voxel's top
// against the far tile's surface at the same point**, for tiles of 0.6, 1.2, 2.4 and 4.8 m spacing (levels 18 to 15 of 64 cells), on four lattices that put that ground at a face's middle, a
// face's edge, a cube's corner and 25 degrees from a face's middle. `vibe-coded`'s measurement (a flat grid, exact blocks) was "within 0.5 block for about 99% of land columns".

namespace {

struct Measure {
  double within05 = 0.0;
  double within10 = 0.0;
  double p50 = 0.0;
  double p90 = 0.0;
  double p99 = 0.0;
  double worst = 0.0;
  std::size_t columns = 0;
};

double percentile(std::vector<double> const &sorted, double fraction) {
  if (sorted.empty()) {
    return 0.0;
  }
  auto const rank = static_cast<std::size_t>(std::ceil(fraction * static_cast<double>(sorted.size())));
  return sorted[std::min(sorted.size() - 1, rank == 0 ? 0 : rank - 1)];
}

Measure measure(std::vector<double> differences) {
  Measure result;
  result.columns = differences.size();
  for (double &value : differences) {
    value = std::fabs(value);
  }
  std::sort(differences.begin(), differences.end());
  if (differences.empty()) {
    return result;
  }
  result.within05 = static_cast<double>(std::upper_bound(differences.begin(), differences.end(), 0.5) - differences.begin()) / static_cast<double>(differences.size());
  result.within10 = static_cast<double>(std::upper_bound(differences.begin(), differences.end(), 1.0) - differences.begin()) / static_cast<double>(differences.size());
  result.p50 = percentile(differences, 0.50);
  result.p90 = percentile(differences, 0.90);
  result.p99 = percentile(differences, 0.99);
  result.worst = differences.back();
  return result;
}

/** The graph at `radius * direction` for each direction, as the sampler and the chunk's surface make it. */
std::vector<float> heightsAt(gen::Program const &program, std::size_t entry, planet::Shape const &shape, std::vector<glm::dvec3> const &directions) {
  std::vector<double> xs(directions.size());
  std::vector<double> ys(directions.size());
  std::vector<double> zs(directions.size());
  for (std::size_t n = 0; n < directions.size(); ++n) {
    xs[n] = shape.radius * directions[n].x;
    ys[n] = shape.radius * directions[n].y;
    zs[n] = shape.radius * directions[n].z;
  }
  gen::Batch batch;
  batch.count = directions.size();
  batch.x = xs.data();
  batch.y = ys.data();
  batch.z = zs.data();
  batch.seed = shape.seed;
  std::vector<float> out(directions.size());
  memory::Arena arena;
  gen::evaluate(program, entry, batch, out, arena);
  return out;
}

/** The quaternion that turns the unit vector `from` to the unit vector `to` (neither opposite). */
glm::dquat turnTo(glm::dvec3 const &from, glm::dvec3 const &to) {
  glm::dvec3 const axis = glm::cross(from, to);
  return glm::normalize(glm::dquat(1.0 + glm::dot(from, to), axis.x, axis.y, axis.z));
}

struct Place {
  char const *name;
  glm::dvec3 where; // in the cube's own frame: where the ground lands on the unturned cube
};

} // namespace

TEST_CASE("planet_voxels_the_top_of_a_column_agrees_with_the_far_tiles_surface_at_every_spacing_on_every_kind_of_place") {
  std::filesystem::path const root(ENGINE_SOURCE_DIR);
  std::ifstream file(root / "Game" / "Resources" / "generators" / "planet.generator.json", std::ios::binary);
  REQUIRE(file.good());
  std::string const text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  gen::GraphFile graph;
  auto loaded = serialization::loadJson(text, graph);
  REQUIRE_MESSAGE(loaded.has_value(), "the planet document loads");
  std::vector<std::string> const outputs = {"height"};
  auto compiled = gen::compile(graph, outputs);
  REQUIRE_MESSAGE(compiled.has_value(), compiled.error().text());
  gen::Program const program = std::move(*compiled);
  std::size_t const entry = program.find("height");

  // The planet scene's defaults.
  planet::VoxelWorld world;
  world.shape.radius = 6371000.0;
  world.shape.seaLevel = 0.0;
  world.shape.hasSea = true;
  world.shape.lowestHeight = -3000.0;
  world.shape.highestHeight = 7500.0;
  world.shape.steepestSlope = 0.15;
  world.shape.seed = 1337;
  world.shape.cells = 64;
  world.shape.finestLevel = 18;

  // "Above the ground" of scenes/planet.scene.json: a point of the generator's land, 1,665 m above the sea, with mountains of 3,400 m within 80 km.
  glm::dvec3 const ground = glm::normalize(glm::dvec3(-1818649.3, 2979828.0, 5331511.8));
  Place const places[] = {
      {"a face's middle", glm::normalize(glm::dvec3(1.0, 0.0, 0.0))},
      {"a face's edge", glm::normalize(glm::dvec3(1.0, 1.0, 0.0))},
      {"a cube's corner", glm::normalize(glm::dvec3(1.0, 1.0, 1.0))},
      {"25 degrees from a face's middle", glm::normalize(glm::dvec3(1.0, 0.4663, 0.0))},
  };
  unsigned const levels[] = {18, 17, 16, 15};
  constexpr std::uint32_t cells = 64;

  math::Stream stream(46);
  for (Place const &place : places) {
    world.lattice = planet::makeLattice(world.shape.radius, turnTo(place.where, ground));
    REQUIRE(!planet::checkVoxelWorld(world).has_value());

    // Columns: random points of a 300 m disc around the ground on the tangent plane; the cell of each, its centre's direction, its top.
    std::vector<glm::dvec3> directions;
    glm::dvec3 const helper = std::fabs(ground.z) < 0.9 ? glm::dvec3(0.0, 0.0, 1.0) : glm::dvec3(1.0, 0.0, 0.0);
    glm::dvec3 const e1 = glm::normalize(glm::cross(helper, ground));
    glm::dvec3 const e2 = glm::cross(ground, e1);
    for (int n = 0; n < 2500; ++n) {
      double const x = (stream.nextDouble() * 2.0 - 1.0) * 300.0;
      double const y = (stream.nextDouble() * 2.0 - 1.0) * 300.0;
      planet::Cell const cell = planet::cellAt(world.lattice, (world.shape.radius + 1665.0) * ground + x * e1 + y * e2);
      directions.push_back(planet::cellCentreDirection(world.lattice, cell));
    }
    std::vector<float> const field = heightsAt(program, entry, world.shape, directions);
    std::vector<std::size_t> land;
    std::vector<double> top;
    for (std::size_t n = 0; n < directions.size(); ++n) {
      std::int32_t const level = planet::surfaceLevel(world, field[n]);
      if (level > 5) {
        land.push_back(n);
        top.push_back(static_cast<double>(level) + 0.5); // the voxel column's top face, above the reference radius
      }
    }
    REQUIRE(land.size() > 2000); // the ground is land all around

    for (unsigned const level : levels) {
      std::uint64_t const grid = static_cast<std::uint64_t>(cells) << level;
      // The four corners of the tile's cell under each column's centre, and the mesh's own interpolation (the triangle split of `buildTileMesh`).
      std::vector<glm::dvec3> corners;
      std::vector<double> u(land.size());
      std::vector<double> v(land.size());
      for (std::size_t m = 0; m < land.size(); ++m) {
        glm::dvec3 const d = directions[land[m]];
        planet::FacePoint const fp = planet::facePointOf(d);
        double const fa = (fp.s + 1.0) * 0.5 * static_cast<double>(grid);
        double const fb = (fp.t + 1.0) * 0.5 * static_cast<double>(grid);
        auto const ia = static_cast<std::uint64_t>(std::clamp(std::floor(fa), 0.0, static_cast<double>(grid) - 1.0));
        auto const ib = static_cast<std::uint64_t>(std::clamp(std::floor(fb), 0.0, static_cast<double>(grid) - 1.0));
        u[m] = fa - static_cast<double>(ia);
        v[m] = fb - static_cast<double>(ib);
        for (std::uint64_t const db : {0ull, 1ull}) {
          for (std::uint64_t const da : {0ull, 1ull}) {
            std::uint64_t const na = ia + da;
            std::uint64_t const nb = ib + db;
            double const s = planet::faceCoordinate(static_cast<std::uint32_t>(na / cells), static_cast<std::int32_t>(na % cells), level, cells);
            double const t = planet::faceCoordinate(static_cast<std::uint32_t>(nb / cells), static_cast<std::int32_t>(nb % cells), level, cells);
            corners.push_back(planet::faceDirection(fp.face, s, t));
          }
        }
      }
      std::vector<float> const cornerHeights = heightsAt(program, entry, world.shape, corners);
      std::vector<double> voxelAgainstTile;
      std::vector<double> tileAgainstGraph;
      for (std::size_t m = 0; m < land.size(); ++m) {
        double const h00 = cornerHeights[m * 4 + 0];
        double const h10 = cornerHeights[m * 4 + 1];
        double const h01 = cornerHeights[m * 4 + 2];
        double const h11 = cornerHeights[m * 4 + 3];
        double const a = u[m];
        double const b = v[m];
        double const surface = a + b <= 1.0 ? h00 + a * (h10 - h00) + b * (h01 - h00) : h11 + (1.0 - a) * (h01 - h11) + (1.0 - b) * (h10 - h11);
        voxelAgainstTile.push_back(top[m] - surface);
        tileAgainstGraph.push_back(surface - static_cast<double>(field[land[m]]));
      }
      Measure const against = measure(voxelAgainstTile);
      Measure const own = measure(tileAgainstGraph);
      double const spacing = world.shape.radius * 1.5707963267948966 / static_cast<double>(grid);
      MESSAGE(place.name << ", tiles of " << spacing << " m: voxel top against tile surface: " << against.within05 * 100.0 << "% within 0.5 m, " << against.within10 * 100.0
                         << "% within 1 m, |d| p50 " << against.p50 << " p90 " << against.p90 << " p99 " << against.p99 << " worst " << against.worst << "; the tile against the graph: p50 " << own.p50
                         << " p99 " << own.p99 << " worst " << own.worst << " (" << against.columns << " land columns)");
      // The bar, from the first measurement (2026-11-26: 99.68 to 99.96% within half a metre, all within 0.504 m, the tile 0.008 m from the graph at the worst). The voxel top is `floor(h) + 0.5`, so it
      // is within half a metre of the graph by construction and the tile adds its own interpolation error, which this document's relief (nothing finer than tens of metres) keeps to millimetres:
      // a document with relief finer than the tile's spacing would show more, and this measures the planet document of the scene and not the engine in general.
      CHECK(against.within05 > 0.995);
      CHECK(against.within10 == 1.0);
      CHECK(against.worst < 0.52);
      CHECK(own.p99 < 0.01);
      CHECK(own.worst < 0.02);
      CHECK(against.columns > 2000);
    }
  }
}
