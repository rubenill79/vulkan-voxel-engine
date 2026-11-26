#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <vector>

#include <doctest/doctest.h>
#include <glm/glm.hpp>

#include "Gen/Evaluate.hpp"
#include "Math/Random.hpp"
#include "Memory/Arena.hpp"
#include "Planet/Bounds.hpp"
#include "Planet/Sampler.hpp"
#include "Planet/Select.hpp"
#include "Support/PlanetFixtures.hpp"

// The selection of Docs/adr/015-far-terrain-on-a-sphere.md, section E: leaves that partition the sphere, no hole while tiles are missing, monotone in the camera's
// distance, culling that is conservative against dense sampling of the true terrain, hysteresis, a cap, and the counts of a descent.

namespace {

planet::Shape earth() {
  planet::Shape shape;
  shape.radius = 6371000.0;
  shape.lowestHeight = -3000.0;
  shape.highestHeight = 4000.0;
  shape.seaLevel = 0.0;
  shape.steepestSlope = 0.05;
  shape.cells = 64;
  shape.finestLevel = 18;
  return shape;
}

glm::dvec3 normalized(glm::dvec3 const &v) { return v / glm::length(v); }

/** A camera `height` metres above the surface in `direction` (from the planet's centre), looking along `forward` with `up` made at right angles to it. */
planet::SelectionCamera cameraAt(planet::Shape const &shape, glm::dvec3 const &direction, double height, glm::dvec3 forward) {
  planet::SelectionCamera camera;
  camera.position = direction * (shape.radius + height);
  camera.forward = normalized(forward);
  glm::dvec3 const helper = std::fabs(camera.forward.z) < 0.9 ? glm::dvec3(0.0, 0.0, 1.0) : glm::dvec3(1.0, 0.0, 0.0);
  camera.up = normalized(glm::cross(glm::cross(camera.forward, helper), camera.forward));
  return camera;
}

/** The area of a tile in units of a level-`finest` tile: a level-0 face is `4^finest`. */
std::uint64_t area(planet::TileKey key, unsigned finest = 18) { return std::uint64_t{1} << (2 * (finest - key.level)); }

std::uint64_t totalArea(std::vector<planet::TileKey> const &keys) {
  std::uint64_t sum = 0;
  for (planet::TileKey const key : keys) {
    sum += area(key);
  }
  return sum;
}

bool anyHoldsAnother(std::vector<planet::TileKey> const &keys) {
  std::set<planet::TileKey> const set(keys.begin(), keys.end());
  for (planet::TileKey const key : keys) {
    for (planet::TileKey at = key; at.level > 0;) {
      at = planet::parentOf(at);
      if (set.contains(at)) {
        return true;
      }
    }
  }
  return false;
}

/**
 * A relief bound that is tight for every tile: each tile's own samples are taken to span +-50 m, which is what a tile's samples give on terrain that is not a cliff. Without a
 * lookup the planet's whole range (7 km here) is every tile's bound, a sphere whose radius is 3.5 km at the finest level, and every tile within 3.5 km of the camera is then
 * as near as can be and is split down to the cells (14,571 leaves at 1 m, with the cap of 20,000 reached at times): the worst case, which `reliefBound` falls back to only for
 * tiles with no ancestor whose samples are known (the six faces, at the very start).
 */
planet::ReliefLookup tightRelief() {
  return [](planet::TileKey) { return std::optional<planet::Relief>(planet::Relief{-50.0f, 50.0f}); };
}

planet::SelectionOptions noCulling() {
  planet::SelectionOptions options;
  options.cullHorizon = false;
  options.cullFrustum = false;
  return options;
}

glm::dvec3 randomDirection(math::Stream &stream) {
  for (;;) {
    glm::dvec3 const v(stream.nextDouble() * 2.0 - 1.0, stream.nextDouble() * 2.0 - 1.0, stream.nextDouble() * 2.0 - 1.0);
    double const length = glm::length(v);
    if (length > 0.1 && length <= 1.0) {
      return v / length;
    }
  }
}

} // namespace

TEST_CASE("planet_the_leaves_partition_every_face_exactly_once_from_one_metre_to_one_au") {
  planet::Shape const shape = earth();
  math::Stream stream(61);
  for (double const height : {1.0, 10.0, 1.0e3, 1.0e5, 1.0e7, 1.5e11}) {
    for (int n = 0; n < 12; ++n) {
      glm::dvec3 const direction = randomDirection(stream);
      planet::SelectionCamera camera = cameraAt(shape, direction, height, n % 2 == 0 ? -direction : randomDirection(stream));
      camera.verticalFov = 0.3 + stream.nextDouble() * 1.5;
      planet::Selection const selection = planet::selectTiles(shape, camera, noCulling(), tightRelief());
      CAPTURE(height);
      CAPTURE(n);
      CHECK(totalArea(selection.leaves) == 6 * area(planet::TileKey{0, 0, 0, 0}));
      CHECK(!anyHoldsAnother(selection.leaves));
      CHECK(selection.stats.leaves == selection.leaves.size());
      CHECK(selection.stats.culledHorizon == 0);
      CHECK(selection.stats.culledFrustum == 0);
      // (A narrow lens with no culling asks for its resolution all the way round the camera, which can pass the cap: the partition holds all the same, and says so here.)
      CHECK(selection.leaves.size() <= planet::SelectionOptions{}.maxTiles);
      CHECK((selection.stats.capped || selection.leaves.size() < planet::SelectionOptions{}.maxTiles));
      CHECK(std::is_sorted(selection.leaves.begin(), selection.leaves.end()));
      for (planet::TileKey const leaf : selection.leaves) {
        CHECK(planet::isValid(leaf));
        CHECK(leaf.level <= shape.finestLevel);
      }
    }
  }
}

TEST_CASE("planet_the_leaves_partition_the_sphere_at_a_cubes_edges_and_corners") {
  planet::Shape const shape = earth();
  std::vector<glm::dvec3> directions;
  for (int sx : {-1, 1}) {
    for (int sy : {-1, 1}) {
      for (int sz : {-1, 1}) {
        directions.push_back(normalized(glm::dvec3(sx, sy, sz)));
      }
      directions.push_back(normalized(glm::dvec3(sx, sy, 0)));
      directions.push_back(normalized(glm::dvec3(sx, 0, sy)));
      directions.push_back(normalized(glm::dvec3(0, sx, sy)));
    }
  }
  CHECK(directions.size() == 8 + 12); // eight corners and the middle of each of the twelve edges
  for (glm::dvec3 const &direction : directions) {
    for (double const height : {2.0, 300.0, 4.0e4, 3.0e6}) {
      planet::Selection const selection = planet::selectTiles(shape, cameraAt(shape, direction, height, -direction), noCulling(), tightRelief());
      CAPTURE(height);
      CHECK(totalArea(selection.leaves) == 6 * area(planet::TileKey{0, 0, 0, 0}));
      CHECK(!anyHoldsAnother(selection.leaves));
    }
  }
}

TEST_CASE("planet_a_nearer_camera_never_selects_a_coarser_tile_at_the_same_place") {
  planet::Shape const shape = earth();
  math::Stream stream(62);
  for (int n = 0; n < 20; ++n) {
    glm::dvec3 const target = randomDirection(stream);
    unsigned previousLevel = 0;
    for (double distance = 1.0e7; distance > 1.0; distance *= 0.8) {
      planet::Selection const selection = planet::selectTiles(shape, cameraAt(shape, target, distance, -target), noCulling(), tightRelief());
      std::set<planet::TileKey> const leaves(selection.leaves.begin(), selection.leaves.end());
      std::optional<unsigned> level;
      for (unsigned l = 0; l <= shape.finestLevel; ++l) {
        if (leaves.contains(planet::keyAt(target, l))) {
          level = l;
          break;
        }
      }
      REQUIRE(level.has_value());
      CAPTURE(distance);
      CAPTURE(n);
      CHECK(*level >= previousLevel);
      previousLevel = *level;
    }
    // At the end, a metre from the ground, the tile under the camera is the finest there is.
    CHECK(previousLevel == shape.finestLevel);
  }
}

TEST_CASE("planet_a_planet_seen_from_orbit_is_the_six_faces_cut_by_the_horizon_and_the_view") {
  planet::Shape const shape = earth();
  glm::dvec3 const direction = normalized(glm::dvec3(0.3, -0.5, 0.8));
  planet::SelectionCamera const camera = cameraAt(shape, direction, 1.0e7, -direction);
  planet::Selection const all = planet::selectTiles(shape, camera, noCulling(), tightRelief());
  planet::Selection const culled = planet::selectTiles(shape, camera, planet::SelectionOptions{}, tightRelief());
  CHECK(culled.stats.culledHorizon > 0);
  CHECK(culled.leaves.size() < all.leaves.size());
  // Culling removes whole leaves and nothing else: every leaf that is left is one of the others.
  std::set<planet::TileKey> const everything(all.leaves.begin(), all.leaves.end());
  for (planet::TileKey const leaf : culled.leaves) {
    CHECK(everything.contains(leaf));
  }
  CHECK(culled.stats.visited >= all.stats.leaves / 4);
  // And the near side is whole: the leaf under the camera is there.
  std::set<planet::TileKey> const kept(culled.leaves.begin(), culled.leaves.end());
  bool underCamera = false;
  for (unsigned l = 0; l <= shape.finestLevel; ++l) {
    underCamera = underCamera || kept.contains(planet::keyAt(direction, l));
  }
  CHECK(underCamera);
}

TEST_CASE("planet_a_camera_looking_away_from_the_planet_draws_nothing") {
  planet::Shape const shape = earth();
  glm::dvec3 const direction = normalized(glm::dvec3(1.0, 2.0, -0.5));
  planet::Selection const away = planet::selectTiles(shape, cameraAt(shape, direction, 1000.0, direction), planet::SelectionOptions{}, tightRelief());
  CHECK(away.leaves.empty());
  CHECK(away.stats.culledFrustum + away.stats.culledHorizon > 0);
  // Looking at it from the same place draws something.
  CHECK(!planet::selectTiles(shape, cameraAt(shape, direction, 1000.0, -direction), planet::SelectionOptions{}, tightRelief()).leaves.empty());
}

TEST_CASE("planet_the_horizon_test_culls_the_far_side_and_keeps_what_can_be_seen") {
  planet::Shape const shape = earth();
  glm::dvec3 const camera(0.0, 0.0, 2.0 * shape.radius);
  CHECK(planet::belowHorizon(shape, camera, planet::BoundingSphere{glm::dvec3(0.0, 0.0, -shape.radius), 1000.0}));
  CHECK(!planet::belowHorizon(shape, camera, planet::BoundingSphere{glm::dvec3(0.0, 0.0, shape.radius), 1000.0}));
  // At the limb: a point at the horizon's own angle is not culled (cos = R / 2R = 0.5, so 60 degrees from the camera's direction).
  double const limb = std::acos(0.5);
  CHECK(!planet::belowHorizon(shape, camera, planet::BoundingSphere{glm::dvec3(std::sin(limb), 0.0, std::cos(limb)) * shape.radius, 10.0}));
  // Well past it, it is.
  double const past = limb + 0.2;
  CHECK(planet::belowHorizon(shape, camera, planet::BoundingSphere{glm::dvec3(std::sin(past), 0.0, std::cos(past)) * shape.radius, 10.0}));
  // A mountain on the far side whose top reaches round the limb: a tall sphere is not culled where a flat one is.
  CHECK(!planet::belowHorizon(shape, camera, planet::BoundingSphere{glm::dvec3(std::sin(past), 0.0, std::cos(past)) * (shape.radius + 4.0e6), 4.0e6}));
  // A sphere that holds the planet's centre is never culled, nor a camera inside the core.
  CHECK(!planet::belowHorizon(shape, camera, planet::BoundingSphere{glm::dvec3(0.0, 0.0, -1000.0), 1.0e7}));
  CHECK(!planet::belowHorizon(shape, glm::dvec3(0.0, 0.0, 1000.0), planet::BoundingSphere{glm::dvec3(0.0, 0.0, -shape.radius), 1000.0}));
}

TEST_CASE("planet_the_frustum_test_culls_what_is_outside_the_four_side_planes") {
  planet::SelectionCamera camera;
  camera.position = glm::dvec3(0.0);
  camera.forward = glm::dvec3(0.0, 0.0, -1.0);
  camera.up = glm::dvec3(0.0, 1.0, 0.0);
  camera.verticalFov = 1.0471975511965976; // 60 degrees
  camera.aspect = 2.0;
  // Straight ahead: not culled. Behind: culled. Far to each side, above and below: culled; just inside the edges: not.
  CHECK(!planet::outsideFrustum(camera, planet::BoundingSphere{glm::dvec3(0.0, 0.0, -100.0), 1.0}));
  CHECK(planet::outsideFrustum(camera, planet::BoundingSphere{glm::dvec3(0.0, 0.0, 100.0), 1.0}));
  double const tanV = std::tan(0.5 * camera.verticalFov);
  double const tanH = 2.0 * tanV;
  CHECK(!planet::outsideFrustum(camera, planet::BoundingSphere{glm::dvec3(99.0 * tanH, 0.0, -100.0), 1.0}));
  CHECK(planet::outsideFrustum(camera, planet::BoundingSphere{glm::dvec3(102.0 * tanH, 0.0, -100.0), 1.0}));
  CHECK(planet::outsideFrustum(camera, planet::BoundingSphere{glm::dvec3(-102.0 * tanH, 0.0, -100.0), 1.0}));
  CHECK(!planet::outsideFrustum(camera, planet::BoundingSphere{glm::dvec3(0.0, 99.0 * tanV, -100.0), 1.0}));
  CHECK(planet::outsideFrustum(camera, planet::BoundingSphere{glm::dvec3(0.0, 102.0 * tanV, -100.0), 1.0}));
  CHECK(planet::outsideFrustum(camera, planet::BoundingSphere{glm::dvec3(0.0, -102.0 * tanV, -100.0), 1.0}));
  // A big sphere that straddles an edge is kept; one that holds the camera is kept whatever way the camera looks.
  CHECK(!planet::outsideFrustum(camera, planet::BoundingSphere{glm::dvec3(110.0 * tanH, 0.0, -100.0), 30.0}));
  CHECK(!planet::outsideFrustum(camera, planet::BoundingSphere{glm::dvec3(0.0, 0.0, 5.0), 10.0}));
  // The aspect decides the width: the same place is inside at 2 and outside at 1.
  planet::BoundingSphere const wide{glm::dvec3(1.5 * tanV * 100.0, 0.0, -100.0), 1.0};
  CHECK(!planet::outsideFrustum(camera, wide));
  camera.aspect = 1.0;
  CHECK(planet::outsideFrustum(camera, wide));
}

TEST_CASE("planet_the_cap_stops_the_splitting_and_the_leaves_still_partition_the_sphere") {
  planet::Shape const shape = earth();
  glm::dvec3 const direction = normalized(glm::dvec3(-0.2, 0.7, 0.4));
  planet::SelectionOptions options = noCulling();
  options.maxTiles = 400;
  planet::Selection const capped = planet::selectTiles(shape, cameraAt(shape, direction, 5.0, -direction), options, tightRelief());
  CHECK(capped.stats.capped);
  CHECK(capped.leaves.size() <= 400);
  CHECK(capped.leaves.size() >= 6);
  CHECK(totalArea(capped.leaves) == 6 * area(planet::TileKey{0, 0, 0, 0}));
  CHECK(!anyHoldsAnother(capped.leaves));
  // A cap below the six faces leaves the six faces.
  options.maxTiles = 2;
  planet::Selection const tiny = planet::selectTiles(shape, cameraAt(shape, direction, 5.0, -direction), options, tightRelief());
  CHECK(tiny.leaves.size() == 6);
  // And a cap that is not reached is not reported.
  options.maxTiles = 100000;
  CHECK(!planet::selectTiles(shape, cameraAt(shape, direction, 5.0, -direction), options, tightRelief()).stats.capped);
}

TEST_CASE("planet_hysteresis_keeps_a_split_tile_split_while_the_camera_hovers_at_its_threshold") {
  planet::Shape const shape = earth();
  glm::dvec3 const direction = normalized(glm::dvec3(0.1, 0.2, 0.97));
  planet::SelectionOptions plain = noCulling();
  plain.hysteresis = 1.0;
  planet::SelectionOptions sticky = noCulling();
  sticky.hysteresis = 0.8;
  // A height where moving away by 12% changes the plain selection: some cell's pixels pass the threshold between the two.
  std::optional<double> hover;
  for (double height = 100.0; height < 1.0e5 && !hover; height *= 1.05) {
    auto const a = planet::selectTiles(shape, cameraAt(shape, direction, height, -direction), plain, tightRelief());
    auto const b = planet::selectTiles(shape, cameraAt(shape, direction, height * 1.12, -direction), plain, tightRelief());
    if (a.leaves != b.leaves) {
      hover = height;
    }
  }
  REQUIRE(hover.has_value());
  auto const changes = [&](planet::SelectionOptions const &options, bool usePrevious) {
    std::vector<planet::TileKey> previous;
    std::size_t changed = 0;
    for (int step = 0; step < 10; ++step) {
      double const height = *hover * (step % 2 == 0 ? 1.0 : 1.12);
      planet::Selection const selection =
          planet::selectTiles(shape, cameraAt(shape, direction, height, -direction), options, tightRelief(), usePrevious ? std::span<planet::TileKey const>(previous) : std::span<planet::TileKey const>());
      if (step > 0 && selection.leaves != previous) {
        ++changed;
      }
      previous = selection.leaves;
    }
    return changed;
  };
  std::size_t const without = changes(plain, false);
  std::size_t const with = changes(sticky, true);
  CHECK(without == 9); // it changes at every step
  CHECK(with == 0);    // and with the hysteresis it stays where the first look left it
  // The hysteresis does not make the tile finer than it must be at first sight: the first selection is the plain one.
  CHECK(planet::selectTiles(shape, cameraAt(shape, direction, *hover, -direction), sticky, tightRelief()).leaves == planet::selectTiles(shape, cameraAt(shape, direction, *hover, -direction), plain, tightRelief()).leaves);
}

namespace {

/** The relief the tiles' own samples give, made on demand for the fixture planet (a map is the cache). */
struct Known {
  planet_test::TestPlanet const &planet;
  memory::Arena arena;
  std::map<planet::TileKey, planet::Relief> cache;

  std::optional<planet::Relief> operator()(planet::TileKey key) {
    auto found = cache.find(key);
    if (found == cache.end()) {
      planet::TileSamples const samples = planet::sampleTile(planet.program, planet.height, planet.shape, key, arena);
      found = cache.emplace(key, planet::Relief{samples.lowest, samples.highest}).first;
    }
    return found->second;
  }
};

} // namespace

TEST_CASE("planet_culling_never_drops_a_point_of_the_true_terrain_that_can_be_seen") {
  // The property of ADR 015 section E: for random cameras, no point of the terrain that is inside the view and not hidden by the planet's core lies in a tile that was dropped.
  // The relief comes from the tiles' own samples, so this tests the widening against the real terrain.
  planet_test::TestPlanet planet = planet_test::makeTestPlanet(16);
  planet.shape.finestLevel = 12;
  Known known{planet, memory::Arena{}, {}};
  math::Stream stream(63);
  memory::Arena arena;
  std::size_t checkedPoints = 0;
  std::size_t visibleTiles = 0;
  for (double const height : {120.0, 5.0e3, 2.0e5, 3.0e6, 1.0e8}) {
    for (int n = 0; n < 2; ++n) {
      glm::dvec3 const direction = randomDirection(stream);
      // Looking at the planet from a slant, so that the horizon and the view's edges both cut something.
      glm::dvec3 const aim = -direction + randomDirection(stream) * (n == 0 ? 0.4 : 0.9);
      planet::SelectionCamera camera = cameraAt(planet.shape, direction, height, aim);
      planet::Selection const selection = planet::selectTiles(planet.shape, camera, planet::SelectionOptions{}, [&known](planet::TileKey key) { return known(key); });
      std::set<planet::TileKey> const leaves(selection.leaves.begin(), selection.leaves.end());
      visibleTiles += selection.leaves.size();

      // 6,000 random points of the planet's surface, evaluated by the graph.
      std::vector<double> xs(6000);
      std::vector<double> ys(6000);
      std::vector<double> zs(6000);
      std::vector<glm::dvec3> directions(6000);
      for (std::size_t p = 0; p < xs.size(); ++p) {
        directions[p] = randomDirection(stream);
        xs[p] = planet.shape.radius * directions[p].x;
        ys[p] = planet.shape.radius * directions[p].y;
        zs[p] = planet.shape.radius * directions[p].z;
      }
      gen::Batch batch;
      batch.count = xs.size();
      batch.x = xs.data();
      batch.y = ys.data();
      batch.z = zs.data();
      batch.seed = planet.shape.seed;
      std::vector<float> heights(xs.size());
      gen::evaluate(planet.program, planet.height, batch, heights, arena);

      double const core = planet.shape.radius + static_cast<double>(planet::fullRelief(planet.shape).lowest);
      double const tanV = std::tan(0.5 * camera.verticalFov);
      double const tanH = tanV * camera.aspect;
      glm::dvec3 const right = normalized(glm::cross(camera.forward, camera.up));
      glm::dvec3 const up = glm::cross(right, camera.forward);
      for (std::size_t p = 0; p < xs.size(); ++p) {
        glm::dvec3 const point = directions[p] * (planet.shape.radius + static_cast<double>(planet::shownHeight(planet.shape, heights[p])));
        glm::dvec3 const relative = point - camera.position;
        double const z = glm::dot(relative, camera.forward);
        if (z <= 0.0 || std::fabs(glm::dot(relative, right)) > z * tanH || std::fabs(glm::dot(relative, up)) > z * tanV) {
          continue; // outside the view
        }
        // Hidden by the core: the nearest point of the segment to the centre is inside it.
        double const along = std::clamp(glm::dot(-camera.position, relative) / glm::dot(relative, relative), 0.0, 1.0);
        if (glm::length(camera.position + relative * along) < core) {
          continue;
        }
        ++checkedPoints;
        bool inALeaf = false;
        for (unsigned l = 0; l <= planet.shape.finestLevel && !inALeaf; ++l) {
          inALeaf = leaves.contains(planet::keyAt(directions[p], l));
        }
        CAPTURE(height);
        CAPTURE(n);
        CHECK(inALeaf);
      }
    }
  }
  CHECK(checkedPoints > 500);
  CHECK(visibleTiles > 50);
}

TEST_CASE("planet_the_counts_of_a_descent_stay_inside_the_adrs_estimate") {
  // ADR 015's estimate for 64 cells and 4 pixels a cell was at most about 1,342 tiles from orbit to 2 m. This is the real selection's count, with a tight relief bound for
  // every tile (the whole range as the bound is the worst case and gives 14,571 at 1 m), for a camera that looks at the ground and one that looks at the horizon.
  planet::Shape const shape = earth();
  glm::dvec3 const direction = normalized(glm::dvec3(0.6, 0.3, 0.74));
  std::size_t most = 0;
  for (double const height : {1.0e7, 1.0e6, 1.0e5, 1.0e4, 1.0e3, 100.0, 10.0, 2.0}) {
    for (int look = 0; look < 2; ++look) {
      glm::dvec3 const east = normalized(glm::cross(direction, glm::dvec3(0.0, 0.0, 1.0)));
      glm::dvec3 const forward = look == 0 ? -direction : normalized(east + direction * 0.02);
      planet::Selection const selection = planet::selectTiles(shape, cameraAt(shape, direction, height, forward), planet::SelectionOptions{}, tightRelief());
      CAPTURE(height);
      CAPTURE(look);
      CHECK(!selection.stats.capped);
      if (look == 0) {
        CHECK(!selection.leaves.empty());
      }
      // (Looking at the horizon from 10,000 km up sees none of the planet: it is 23 degrees from straight down and the view reaches 60.)
      most = std::max(most, selection.leaves.size());
    }
  }
  // Measured with the tight bound: 1,277 leaves at most (at 2 to 10 m looking at the horizon), 8 straight down at 2 m; the ADR's estimate was about 1,342.
  CHECK(most <= 1342);
  CHECK(most >= 1000);
}

TEST_CASE("planet_the_cover_draws_a_ready_ancestor_where_a_leaf_is_missing_and_never_twice") {
  planet::Shape const shape = earth();
  math::Stream stream(64);
  glm::dvec3 const direction = normalized(glm::dvec3(0.5, -0.2, 0.84));
  planet::Selection const selection = planet::selectTiles(shape, cameraAt(shape, direction, 300.0, -direction), noCulling(), tightRelief());
  std::vector<planet::TileKey> const &wanted = selection.leaves;
  std::uint64_t const whole = 6 * area(planet::TileKey{0, 0, 0, 0});

  // Everything ready: the cover is the leaves.
  planet::Cover const all = planet::coverWithReady(wanted, [](planet::TileKey) { return true; });
  CHECK(all.draw == wanted);
  CHECK(all.standIns == 0);
  CHECK(all.holes == 0);

  // Only the six faces ready: the cover is the six faces, and every leaf is a stand-in's.
  planet::Cover const coarse = planet::coverWithReady(wanted, [](planet::TileKey key) { return key.level == 0; });
  CHECK(coarse.draw.size() == 6);
  CHECK(coarse.standIns == 6);
  CHECK(coarse.holes == 0);

  // A random half of every tile ready, and the faces too: whatever is ready, the picture has no hole and no overlap.
  for (int n = 0; n < 40; ++n) {
    std::set<planet::TileKey> readySet;
    for (planet::TileKey const leaf : wanted) {
      for (planet::TileKey at = leaf;; at = planet::parentOf(at)) {
        if (at.level == 0 || stream.below(100u) < 40u) {
          readySet.insert(at);
        }
        if (at.level == 0) {
          break;
        }
      }
    }
    auto const ready = [&readySet](planet::TileKey key) { return readySet.contains(key); };
    planet::Cover const cover = planet::coverWithReady(wanted, ready);
    CHECK(cover.holes == 0);
    CHECK(totalArea(cover.draw) == whole);
    CHECK(!anyHoldsAnother(cover.draw));
    CHECK(std::is_sorted(cover.draw.begin(), cover.draw.end()));
    for (planet::TileKey const key : cover.draw) {
      CHECK(ready(key));
    }
    // A leaf that is ready and has no stand-in above it is drawn as itself.
    for (planet::TileKey const leaf : wanted) {
      if (!ready(leaf)) {
        continue;
      }
      bool covered = false;
      for (planet::TileKey at = leaf; at.level > 0 && !covered;) {
        at = planet::parentOf(at);
        covered = std::find(cover.draw.begin(), cover.draw.end(), at) != cover.draw.end();
      }
      CHECK((covered || std::find(cover.draw.begin(), cover.draw.end(), leaf) != cover.draw.end()));
    }
  }

  // With a face missing, the leaves under it are holes and the rest is unchanged.
  planet::TileKey const missing{static_cast<std::uint8_t>(wanted.front().face), 0, 0, 0};
  planet::Cover const holey = planet::coverWithReady(wanted, [&missing](planet::TileKey key) { return key.level == 0 && key != missing; });
  std::size_t under = 0;
  for (planet::TileKey const leaf : wanted) {
    under += leaf.face == missing.face ? 1 : 0;
  }
  CHECK(holey.holes == under);
  CHECK(holey.draw.size() == 5);
  CHECK(totalArea(holey.draw) == whole - area(missing));
}

namespace {

/** A selection of a camera 30 m over the surface at a point of the planet, looking along the ground: some thousand leaves at several levels. */
planet::Selection nearSelection(planet::Shape const &shape, glm::dvec3 const &direction) {
  planet::SelectionCamera const camera = cameraAt(shape, direction, 30.0, glm::cross(direction, glm::dvec3(0.0, 0.0, 1.0)));
  return planet::selectTiles(shape, camera, planet::SelectionOptions{}, tightRelief(), {});
}

} // namespace

TEST_CASE("planet_wanted_tiles_hold_the_leaves_their_ancestors_and_the_base_set_once_each") {
  planet::Shape const shape = earth();
  glm::dvec3 const direction = normalized(glm::dvec3(0.3, -0.5, 0.8));
  planet::Selection const selection = nearSelection(shape, direction);
  REQUIRE(selection.leaves.size() > 50);
  glm::dvec3 const position = direction * (shape.radius + 30.0);

  for (unsigned const ancestors : {0u, 1u, 4u, 40u}) {
    std::vector<planet::TileKey> const wanted = planet::wantedTiles(shape, selection.leaves, ancestors, 1, position);
    std::set<planet::TileKey> const set(wanted.begin(), wanted.end());
    CHECK(set.size() == wanted.size()); // none twice
    for (planet::TileKey const leaf : selection.leaves) {
      CHECK(set.contains(leaf));
      planet::TileKey at = leaf;
      for (unsigned depth = 1; depth <= ancestors && at.level > 0; ++depth) {
        at = planet::parentOf(at);
        CHECK(set.contains(at));
      }
    }
    for (unsigned face = 0; face < planet::faceCount; ++face) {
      planet::TileKey const root{static_cast<std::uint8_t>(face), 0, 0, 0};
      CHECK(set.contains(root));
      for (unsigned quadrant = 0; quadrant < 4; ++quadrant) {
        CHECK(set.contains(planet::childOf(root, quadrant)));
      }
    }
    // Nothing else: every key is a leaf, an ancestor within the levels asked for, or one of the 30 tiles of the base set.
    std::size_t strangers = 0;
    for (planet::TileKey const key : wanted) {
      bool known = key.level <= 1;
      for (planet::TileKey const leaf : selection.leaves) {
        planet::TileKey at = leaf;
        for (unsigned depth = 0; !known && depth <= ancestors; ++depth) {
          known = at == key;
          if (at.level == 0) {
            break;
          }
          at = planet::parentOf(at);
        }
        if (known) {
          break;
        }
      }
      strangers += known ? 0 : 1;
    }
    CHECK(strangers == 0);
  }
  // With no ancestors and no base set beyond the faces' roots the list is the leaves and six roots.
  std::vector<planet::TileKey> const bare = planet::wantedTiles(shape, selection.leaves, 0, 0, position);
  std::set<planet::TileKey> expected(selection.leaves.begin(), selection.leaves.end());
  for (unsigned face = 0; face < planet::faceCount; ++face) {
    expected.insert(planet::TileKey{static_cast<std::uint8_t>(face), 0, 0, 0});
  }
  CHECK(std::set<planet::TileKey>(bare.begin(), bare.end()) == expected);
  // No leaves at all: the base set alone.
  CHECK(planet::wantedTiles(shape, {}, 4, 1, position).size() == 6 * (1 + 4));
  CHECK(planet::wantedTiles(shape, {}, 4, 2, position).size() == 6 * (1 + 4 + 16));
}

TEST_CASE("planet_wanted_tiles_come_coarsest_first_and_nearest_first_and_the_same_every_time") {
  planet::Shape const shape = earth();
  glm::dvec3 const direction = normalized(glm::dvec3(-0.6, 0.1, 0.7));
  planet::Selection const selection = nearSelection(shape, direction);
  glm::dvec3 const position = direction * (shape.radius + 30.0);
  std::vector<planet::TileKey> const wanted = planet::wantedTiles(shape, selection.leaves, 4, 1, position);
  REQUIRE(wanted.size() > 100);
  CHECK(wanted == planet::wantedTiles(shape, selection.leaves, 4, 1, position));

  double previous = 0.0;
  for (std::size_t n = 0; n < wanted.size(); ++n) {
    double const distance = glm::length(planet::tileCentreDirection(wanted[n], shape.cells) * shape.radius - position);
    if (n > 0) {
      CHECK(wanted[n - 1].level <= wanted[n].level);
      if (wanted[n - 1].level == wanted[n].level) {
        CHECK(previous <= distance);
      }
    }
    previous = distance;
  }
  // The nearest tile of the finest level in the list is under the camera, and it is listed before the farthest of its level.
  planet::TileKey nearest{};
  double nearestDistance = 1.0e30;
  std::uint8_t finest = 0;
  for (planet::TileKey const key : wanted) {
    finest = std::max(finest, key.level);
  }
  for (planet::TileKey const key : wanted) {
    if (key.level != finest) {
      continue;
    }
    double const distance = glm::length(planet::tileCentreDirection(key, shape.cells) * shape.radius - position);
    if (distance < nearestDistance) {
      nearestDistance = distance;
      nearest = key;
    }
  }
  std::size_t const first = static_cast<std::size_t>(std::find_if(wanted.begin(), wanted.end(), [finest](planet::TileKey key) { return key.level == finest; }) - wanted.begin());
  CHECK(wanted[first] == nearest);
}

// The frustum test is a distance: a sphere is outside when it lies wholly beyond one of the four side planes, which is `dot(centre, outward normal) > radius` with the normal of unit
// length. The test writes that out apart from the code (the planes' normals made from the half angles with `std::tan`, not from the code's `1 + tan^2` trick) and compares the two on
// random spheres, whose centres are mostly within a radius or two of a plane's surface, where a normal of the wrong length gives the wrong answer. It found that the first test of the
// frustum (a sphere well inside and one well outside each plane) does not see the length of the normal at all.
TEST_CASE("planet_the_frustum_test_is_the_distance_to_the_four_planes_for_spheres_that_straddle_them") {
  math::Stream stream(65);
  std::size_t outsideCount = 0;
  std::size_t insideCount = 0;
  std::size_t nearMisses = 0;
  for (int n = 0; n < 4000; ++n) {
    planet::SelectionCamera camera;
    camera.position = glm::dvec3(0.0);
    glm::dvec3 const forward = randomDirection(stream);
    glm::dvec3 up = randomDirection(stream);
    up = normalized(up - forward * glm::dot(up, forward));
    camera.forward = forward;
    camera.up = up;
    camera.verticalFov = 0.3 + 2.4 * stream.nextDouble(); // 17 to 155 degrees
    camera.aspect = 0.5 + 2.0 * stream.nextDouble();
    glm::dvec3 const right = glm::cross(forward, up);
    double const tanV = std::tan(0.5 * camera.verticalFov);
    double const tanH = tanV * camera.aspect;
    // The four planes' outward unit normals: the right one leans away from forward by the half angle, and so on.
    glm::dvec3 const normals[4] = {normalized(right - forward * tanH), normalized(-right - forward * tanH), normalized(up - forward * tanV), normalized(-up - forward * tanV)};
    // A sphere whose centre is near a plane's surface (within two radii of it, on either side) and anywhere along it.
    double const radius = 0.5 + 99.5 * stream.nextDouble();
    std::size_t const plane = static_cast<std::size_t>(stream.below(4u));
    glm::dvec3 const along = randomDirection(stream);
    glm::dvec3 const onPlane = normalized(along - normals[plane] * glm::dot(along, normals[plane]));
    double const distanceFromPlane = (stream.nextDouble() * 4.0 - 2.0) * radius;
    glm::dvec3 const centre = onPlane * (50.0 + 500.0 * stream.nextDouble()) + normals[plane] * distanceFromPlane;
    if (glm::length(centre) <= radius) {
      continue; // the camera inside the sphere: never outside, by the code's own rule
    }
    double farthest = -1.0e300;
    for (glm::dvec3 const &normal : normals) {
      farthest = std::max(farthest, glm::dot(centre, normal));
    }
    double const margin = farthest - radius;
    if (std::abs(margin) < 1.0e-9 * radius) {
      continue; // on the boundary to the last digits: either answer is right
    }
    bool const expected = margin > 0.0;
    bool const got = planet::outsideFrustum(camera, planet::BoundingSphere{centre, radius});
    CHECK_MESSAGE(got == expected, "sphere at distance ", farthest, " from the farthest plane, radius ", radius, ", fov ", camera.verticalFov, ", aspect ", camera.aspect);
    outsideCount += expected ? 1u : 0u;
    insideCount += expected ? 0u : 1u;
    // Counted for the test's own sake: how many were within a radius of the plane on the outside (where a normal that is too short would have culled a sphere that straddles it).
    nearMisses += (margin > 0.0 && margin < 0.5 * radius) || (margin < 0.0 && margin > -0.5 * radius) ? 1u : 0u;
  }
  CHECK(outsideCount > 500);
  CHECK(insideCount > 500);
  CHECK(nearMisses > 500);
}

// A square field of 90 degrees has the plane x = z, whose normal is 1.4142 long in the equation's own scale: the sphere below touches it (its centre is 0.85 from it, the radius 1) and
// must be kept, and the one 1.2 farther is clear of it and culled. The same on the other three planes and with the field at 60 degrees. A direct case for the band that the random test
// covers by numbers.
TEST_CASE("planet_a_sphere_that_touches_a_side_plane_is_kept_and_one_that_clears_it_is_culled") {
  planet::SelectionCamera camera;
  camera.position = glm::dvec3(0.0);
  camera.forward = glm::dvec3(0.0, 0.0, -1.0);
  camera.up = glm::dvec3(0.0, 1.0, 0.0);
  camera.verticalFov = 1.5707963267948966;
  camera.aspect = 1.0;
  // The plane x = 10 at z = -10 is 1.4142 times the equation's value away from a point at (11.2, 0, -10): 1.2 / 1.4142 = 0.85 of a radius of 1.
  for (glm::dvec3 const &direction : {glm::dvec3(1.0, 0.0, 0.0), glm::dvec3(-1.0, 0.0, 0.0), glm::dvec3(0.0, 1.0, 0.0), glm::dvec3(0.0, -1.0, 0.0)}) {
    glm::dvec3 const centre = glm::dvec3(direction.x * 11.2, direction.y * 11.2, -10.0);
    CHECK_MESSAGE(!planet::outsideFrustum(camera, planet::BoundingSphere{centre, 1.0}), "a sphere that touches the plane is kept, direction ", direction.x, ", ", direction.y);
    glm::dvec3 const clear = glm::dvec3(direction.x * 11.5, direction.y * 11.5, -10.0);
    CHECK_MESSAGE(planet::outsideFrustum(camera, planet::BoundingSphere{clear, 1.0}), "a sphere that clears the plane is culled, direction ", direction.x, ", ", direction.y);
  }
}

// The relief bound of a tile with no samples of its own comes from the nearest ancestor that has them, widened by that ancestor's own margin: found by the mutation pass, since
// every other test gave the lookup an answer for every tile (or for none), so a search that stopped at the parent, or never went up, passed.
TEST_CASE("planet_the_relief_bound_comes_from_the_nearest_ancestor_that_has_samples") {
  planet::Shape const shape = earth();
  planet::TileKey const key{3, 5, 10, 7};
  std::vector<planet::TileKey> chain = {key};
  while (chain.back().level > 0) {
    chain.push_back(planet::parentOf(chain.back()));
  }
  REQUIRE(chain.size() == 6);
  auto const widened = [&](planet::TileKey at, planet::Relief samples) { return planet::widenedRelief(shape, planet::cellSize(shape, at), samples); };
  auto const same = [](planet::Relief a, planet::Relief b) { return a.lowest == b.lowest && a.highest == b.highest; };
  auto const knownAt = [&](std::map<planet::TileKey, planet::Relief> const &table, std::vector<planet::TileKey> &asked) {
    return planet::ReliefLookup([&table, &asked](planet::TileKey at) -> std::optional<planet::Relief> {
      asked.push_back(at);
      auto const found = table.find(at);
      if (found == table.end()) {
        return std::nullopt;
      }
      return found->second;
    });
  };

  // Nothing known anywhere: the planet's whole range, and every level from the tile to the face was asked, nearest first.
  {
    std::vector<planet::TileKey> asked;
    std::map<planet::TileKey, planet::Relief> const none;
    planet::Relief const got = planet::reliefBound(shape, key, knownAt(none, asked));
    CHECK(same(got, planet::fullRelief(shape)));
    CHECK(asked == chain);
  }
  // No lookup at all is the same.
  CHECK(same(planet::reliefBound(shape, key, planet::ReliefLookup{}), planet::fullRelief(shape)));

  // Its own samples win, and the lookup is not asked about anything above.
  {
    std::vector<planet::TileKey> asked;
    std::map<planet::TileKey, planet::Relief> const table = {{chain[0], planet::Relief{-20.0f, 35.0f}}, {chain[2], planet::Relief{-900.0f, 900.0f}}};
    planet::Relief const got = planet::reliefBound(shape, key, knownAt(table, asked));
    CHECK(same(got, widened(chain[0], planet::Relief{-20.0f, 35.0f})));
    REQUIRE(asked.size() == 1);
    CHECK(asked[0] == key);
  }
  // Only a grandparent's, two levels up: the search goes past the parent, and the margin is the grandparent's own.
  {
    std::vector<planet::TileKey> asked;
    std::map<planet::TileKey, planet::Relief> const table = {{chain[2], planet::Relief{-120.0f, 340.0f}}, {chain[4], planet::Relief{-2000.0f, 2500.0f}}};
    planet::Relief const got = planet::reliefBound(shape, key, knownAt(table, asked));
    CHECK(same(got, widened(chain[2], planet::Relief{-120.0f, 340.0f})));
    CHECK(!same(got, widened(chain[0], planet::Relief{-120.0f, 340.0f})));
    CHECK(asked == std::vector<planet::TileKey>(chain.begin(), chain.begin() + 3));
  }
  // Only the face's (level 0) samples are known: the search reaches the top, where the loop must still look and then stop.
  {
    std::vector<planet::TileKey> asked;
    std::map<planet::TileKey, planet::Relief> const table = {{chain[5], planet::Relief{-700.0f, 1500.0f}}};
    planet::Relief const got = planet::reliefBound(shape, key, knownAt(table, asked));
    CHECK(same(got, widened(chain[5], planet::Relief{-700.0f, 1500.0f})));
    CHECK(asked == chain);
  }
  // And a face with nothing known above it is asked once.
  {
    std::vector<planet::TileKey> asked;
    std::map<planet::TileKey, planet::Relief> const none;
    planet::TileKey const face{4, 0, 0, 0};
    CHECK(same(planet::reliefBound(shape, face, knownAt(none, asked)), planet::fullRelief(shape)));
    CHECK(asked == std::vector<planet::TileKey>{face});
  }
}

// The horizon is the planet's core: its radius plus the lowest height anything is shown at (the sea's level where there is a sea above the lowest ground), so that a sphere is
// culled only when the core hides every point of it. A camera at two radii sees the core out to acos(core / distance) from its own direction and a point of height r sees as
// far again, acos(core / r); a sphere whose nearest point sits exactly there is kept and one a little past it is culled, for each shape (a core taken as `radius - lowest` or
// `radius + 2 lowest` moves both). Found by the mutation pass: the only shape the tests had had a sea at 0, whose core is the radius whatever the lowest height is.
TEST_CASE("planet_the_horizon_is_the_core_at_the_lowest_shown_height_and_the_edge_of_it_is_exact") {
  struct Case {
    double lowest;
    bool hasSea;
    double sea;
  };
  for (Case const c : {Case{-3000.0, false, 0.0}, Case{-500.0, false, 0.0}, Case{-100.0, false, 0.0}, Case{-3000.0, true, -200.0}, Case{-3000.0, true, 0.0}}) {
    CAPTURE(c.lowest);
    CAPTURE(c.hasSea);
    CAPTURE(c.sea);
    planet::Shape shape = earth();
    shape.lowestHeight = c.lowest;
    shape.hasSea = c.hasSea;
    shape.seaLevel = c.sea;
    REQUIRE(!planet::checkShape(shape).has_value());
    double const shown = c.hasSea ? std::max(c.lowest, c.sea) : c.lowest;
    double const core = shape.radius + shown;
    glm::dvec3 const camera(0.0, 0.0, 2.0 * shape.radius);
    double const radius = 10.0;
    double const highest = shape.radius + radius; // the sphere's centre is on the planet's radius, so its top is `radius` above it
    double const seeing = std::acos(core / camera.z) + std::acos(core / highest);
    auto const sphereAt = [&](double apart) { return planet::BoundingSphere{glm::dvec3(std::sin(apart), 0.0, std::cos(apart)) * shape.radius, radius}; };
    CHECK(!planet::belowHorizon(shape, camera, sphereAt(seeing)));
    CHECK(!planet::belowHorizon(shape, camera, sphereAt(seeing - 1.0e-3)));
    CHECK(planet::belowHorizon(shape, camera, sphereAt(seeing + 1.0e-4)));
    CHECK(planet::belowHorizon(shape, camera, sphereAt(seeing + 1.0e-3)));
  }
}

// A camera whose `up` is not square to `forward`, or not a unit vector, has the frustum that its squared axes have: found by the mutation pass, since every other test gave the
// frustum test a camera made with exact axes, so a right vector that was not divided by its length (or not at all) went unseen.
TEST_CASE("planet_a_cameras_up_that_is_not_square_to_forward_or_not_a_unit_gives_the_frustum_of_its_squared_axes") {
  math::Stream stream(66);
  std::size_t culled = 0;
  std::size_t kept = 0;
  std::size_t tested = 0;
  for (int n = 0; n < 3000; ++n) {
    planet::SelectionCamera loose;
    loose.position = glm::dvec3(0.0);
    loose.forward = randomDirection(stream);
    loose.up = randomDirection(stream) * (0.5 + 2.5 * stream.nextDouble());
    glm::dvec3 const across = glm::cross(loose.forward, loose.up);
    if (glm::length(across) < 0.2 * glm::length(loose.up)) {
      continue; // nearly along forward: the right is not well defined
    }
    loose.verticalFov = 0.3 + 2.4 * stream.nextDouble();
    loose.aspect = 0.5 + 2.0 * stream.nextDouble();
    planet::SelectionCamera squared = loose;
    squared.up = glm::cross(across / glm::length(across), loose.forward);
    double const radius = 0.5 + 60.0 * stream.nextDouble();
    glm::dvec3 const centre = randomDirection(stream) * (20.0 + 300.0 * stream.nextDouble());
    if (glm::length(centre) <= radius) {
      continue;
    }
    planet::BoundingSphere const sphere{centre, radius};
    bool const expected = planet::outsideFrustum(squared, sphere);
    CHECK_MESSAGE(planet::outsideFrustum(loose, sphere) == expected, "case ", n, ", radius ", radius);
    ++tested;
    if (expected) {
      ++culled;
    } else {
      ++kept;
    }
  }
  CHECK(tested > 2000);
  CHECK(culled > 300);
  CHECK(kept > 300);
}

// A camera that looks along its own `up` has no right to cross out of the two; the frustum falls back to the x axis for it, and the answers are still answers (a 0 / 0 would make
// every test false and cull nothing, even what is behind the camera).
TEST_CASE("planet_a_camera_looking_along_its_own_up_still_culls_what_is_behind_and_beside_it") {
  planet::SelectionCamera camera;
  camera.position = glm::dvec3(0.0);
  camera.forward = glm::dvec3(0.0, 1.0, 0.0);
  camera.up = glm::dvec3(0.0, 1.0, 0.0);
  camera.verticalFov = 1.5707963267948966;
  camera.aspect = 1.0;
  CHECK(!planet::outsideFrustum(camera, planet::BoundingSphere{glm::dvec3(0.0, 100.0, 0.0), 1.0}));
  CHECK(!planet::outsideFrustum(camera, planet::BoundingSphere{glm::dvec3(1.0, 100.0, 1.0), 1.0}));
  CHECK(planet::outsideFrustum(camera, planet::BoundingSphere{glm::dvec3(0.0, -100.0, 0.0), 1.0}));
  CHECK(planet::outsideFrustum(camera, planet::BoundingSphere{glm::dvec3(100.0, 0.0, 0.0), 1.0}));
  CHECK(planet::outsideFrustum(camera, planet::BoundingSphere{glm::dvec3(0.0, 0.0, 100.0), 1.0}));
}

// A camera that is exactly on the core sees no horizon (it is "in" it, and nothing is culled), and a sphere that has the planet's centre on its surface or inside has no direction
// to be compared with: neither is culled, whatever lies on the far side. A hair above the core the far side is below the horizon. Found by the mutation pass: the two `>` that say
// "in" were `>=` in survivors, and so was the `||` between them.
TEST_CASE("planet_a_camera_on_the_core_and_a_sphere_that_holds_the_centre_are_never_culled_by_the_horizon") {
  planet::Shape shape = earth();
  shape.hasSea = false;
  shape.lowestHeight = -3000.0;
  double const core = shape.radius - 3000.0;
  planet::BoundingSphere const farSide{glm::dvec3(0.0, 0.0, -shape.radius), 10.0};
  CHECK(!planet::belowHorizon(shape, glm::dvec3(0.0, 0.0, core), farSide));
  CHECK(planet::belowHorizon(shape, glm::dvec3(0.0, 0.0, core + 1.0), farSide));
  glm::dvec3 const camera(0.0, 0.0, 2.0 * shape.radius);
  CHECK(!planet::belowHorizon(shape, camera, planet::BoundingSphere{glm::dvec3(0.0, 0.0, -1000.0), 1000.0})); // the centre on its surface
  CHECK(!planet::belowHorizon(shape, camera, planet::BoundingSphere{glm::dvec3(0.0, 0.0, -500.0), 1000.0}));  // the centre inside it
  CHECK(planet::belowHorizon(shape, camera, planet::BoundingSphere{glm::dvec3(0.0, 0.0, -1000.0), 999.0}));   // one that does not hold it is on the far side
}

// The edge of the horizon for a sphere that is not small: its reach round the planet is asin(radius / distance of its centre), and the exact threshold is that plus what the camera
// and the sphere's highest point each see past the core. The smaller tests had spheres of 10 m, where `sqrt(c^2 - r^2)` and `sqrt(c^2 + r^2)` agree to twelve digits.
TEST_CASE("planet_the_horizon_edge_of_a_large_sphere_is_where_its_reach_ends") {
  planet::Shape shape = earth();
  shape.hasSea = false;
  shape.lowestHeight = -3000.0;
  double const core = shape.radius - 3000.0;
  glm::dvec3 const camera(0.0, 0.0, 2.0 * shape.radius);
  double const centreDistance = shape.radius;
  for (double const radius : {0.5 * shape.radius, 0.25 * shape.radius, 1.0e6}) {
    CAPTURE(radius);
    double const seeing = std::asin(radius / centreDistance) + std::acos(core / camera.z) + std::acos(core / (centreDistance + radius));
    REQUIRE(seeing < 3.0);
    auto const sphereAt = [&](double apart) { return planet::BoundingSphere{glm::dvec3(std::sin(apart), 0.0, std::cos(apart)) * centreDistance, radius}; };
    CHECK(!planet::belowHorizon(shape, camera, sphereAt(seeing - 5.0e-4)));
    CHECK(planet::belowHorizon(shape, camera, sphereAt(seeing + 5.0e-4)));
  }
}

// A tile of the root level that was a leaf last time was never split, so it gets no hysteresis, and a tile of the level above a leaf of the first level was: the two ends of the
// set of tiles that "were split", which the one-sided hysteresis test above reached only at the deeper levels (found by the mutation pass).
TEST_CASE("planet_hysteresis_holds_for_the_face_itself_a_root_that_was_split_stays_split_and_one_that_was_a_leaf_does_not_start") {
  planet::Shape const shape = earth();
  glm::dvec3 const direction = normalized(glm::dvec3(0.1, 0.2, 0.97));
  planet::SelectionOptions plain = noCulling();
  plain.hysteresis = 1.0;
  planet::SelectionOptions sticky = noCulling();
  sticky.hysteresis = 0.8;
  auto const hasLeaf = [](planet::Selection const &selection, planet::TileKey key) { return std::find(selection.leaves.begin(), selection.leaves.end(), key) != selection.leaves.end(); };
  // A height where the root of some face is split and, 12% farther, is a leaf: its pixels pass the threshold between the two.
  std::optional<planet::TileKey> root;
  double nearHeight = 0.0;
  for (double height = 1.0e9; height > 1.0e5 && !root; height *= 0.97) {
    planet::Selection const a = planet::selectTiles(shape, cameraAt(shape, direction, height, -direction), plain, tightRelief());
    planet::Selection const b = planet::selectTiles(shape, cameraAt(shape, direction, height * 1.12, -direction), plain, tightRelief());
    for (unsigned face = 0; face < 6 && !root; ++face) {
      planet::TileKey const candidate{static_cast<std::uint8_t>(face), 0, 0, 0};
      if (!hasLeaf(a, candidate) && hasLeaf(b, candidate)) {
        root = candidate;
        nearHeight = height;
      }
    }
  }
  REQUIRE(root.has_value());
  planet::SelectionCamera const nearCamera = cameraAt(shape, direction, nearHeight, -direction);
  planet::SelectionCamera const farCamera = cameraAt(shape, direction, nearHeight * 1.12, -direction);
  planet::Selection const nearPlain = planet::selectTiles(shape, nearCamera, plain, tightRelief());
  planet::Selection const farPlain = planet::selectTiles(shape, farCamera, plain, tightRelief());
  REQUIRE(!hasLeaf(nearPlain, *root));
  REQUIRE(hasLeaf(farPlain, *root));
  // Its face was cut into smaller tiles last time: the root is a tile that was split, and with the hysteresis it stays split 12% farther.
  CHECK(!hasLeaf(planet::selectTiles(shape, farCamera, sticky, tightRelief(), nearPlain.leaves), *root));
  // It was a leaf last time: the hysteresis does not make it split now, and it stays a leaf where the plain selection leaves it one.
  CHECK(hasLeaf(planet::selectTiles(shape, farCamera, sticky, tightRelief(), farPlain.leaves), *root));
  // A leaf three levels down marks every tile above it as split, not only its parent: the root stays split for it as well.
  std::vector<planet::TileKey> const deep = {planet::TileKey{root->face, 3, 1, 2}};
  CHECK(!hasLeaf(planet::selectTiles(shape, farCamera, sticky, tightRelief(), deep), *root));
}

// The cap is exact: `committed` is the number of leaves the selection would end with if this tile were split and everything still to be looked at became a leaf, and a split adds
// three, so the leaves of a capped selection are the largest multiple of three, from the six faces, that fits. A count that is off by one anywhere in the sum, or a cap that stops
// at "equal", moves the answer for some cap (found by the mutation pass: the old test only held it at most the cap).
TEST_CASE("planet_the_cap_counts_the_leaves_the_selection_would_end_with_so_it_stops_at_the_largest_multiple_of_three_that_fits") {
  planet::Shape const shape = earth();
  glm::dvec3 const direction = normalized(glm::dvec3(-0.2, 0.7, 0.4));
  planet::SelectionCamera const camera = cameraAt(shape, direction, 5.0, -direction);
  planet::SelectionOptions options = noCulling();
  options.maxTiles = 100000;
  planet::Selection const free = planet::selectTiles(shape, camera, options, tightRelief());
  REQUIRE(free.leaves.size() > 450);
  CHECK(!free.stats.capped);
  CHECK(planet::SelectionOptions{}.maxTiles == 20000);
  // Nothing is culled here, so a visited tile is a leaf or is split into four that are visited too: six faces and four for each split.
  CHECK((free.stats.visited - 6) % 4 == 0);
  CHECK(free.stats.visited == free.leaves.size() + (free.stats.visited - 6) / 4);
  // The statistics hold a level each, to the deepest a tile can be, and count every leaf once.
  CHECK(free.stats.perLevel.size() == static_cast<std::size_t>(planet::maxLevel) + 1);
  std::size_t inLevels = 0;
  for (std::size_t const count : free.stats.perLevel) {
    inLevels += count;
  }
  CHECK(inLevels == free.leaves.size());
  for (std::size_t const maxTiles : {6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u, 30u, 31u, 32u, 99u, 100u, 101u, 297u, 298u, 299u, 399u, 400u, 401u, 447u}) {
    options.maxTiles = maxTiles;
    planet::Selection const capped = planet::selectTiles(shape, camera, options, tightRelief());
    CHECK_MESSAGE(capped.leaves.size() == 3 * (maxTiles / 3), "cap ", maxTiles);
    CHECK(capped.stats.capped);
    CHECK(totalArea(capped.leaves) == 6 * area(planet::TileKey{0, 0, 0, 0}));
  }
}

// A ready tile of the first level under a face that stands in for its unready sibling is covered by the face, and is not drawn on top of it: the walk up to the covering
// stand-in has to look at the face itself (found by the mutation pass: the random cover test had leaves from a deep selection, with no tile of the first level among them).
TEST_CASE("planet_a_ready_tile_of_the_first_level_is_not_drawn_over_the_stand_in_of_its_face") {
  planet::TileKey const face{2, 0, 0, 0};
  std::vector<planet::TileKey> wanted;
  for (unsigned quadrant = 0; quadrant < 4; ++quadrant) {
    wanted.push_back(planet::childOf(face, quadrant));
  }
  planet::TileKey const readyChild = wanted[0];
  planet::Cover const cover = planet::coverWithReady(wanted, [&](planet::TileKey key) { return key == face || key == readyChild; });
  CHECK(cover.draw == std::vector<planet::TileKey>{face});
  CHECK(cover.standIns == 1);
  CHECK(cover.holes == 0);
  // A stand-in of the first level under the face's own stand-in is not drawn either: the leaves under the ready first-level tile are missing, and so are its three siblings.
  std::vector<planet::TileKey> deeper;
  planet::TileKey const first = planet::childOf(face, 0);
  for (unsigned quadrant = 0; quadrant < 4; ++quadrant) {
    deeper.push_back(planet::childOf(first, quadrant));
  }
  for (unsigned quadrant = 1; quadrant < 4; ++quadrant) {
    deeper.push_back(planet::childOf(face, quadrant));
  }
  planet::Cover const nested = planet::coverWithReady(deeper, [&](planet::TileKey key) { return key == face || key == first; });
  CHECK(nested.draw == std::vector<planet::TileKey>{face});
  CHECK(nested.standIns == 1);
  CHECK(nested.holes == 0);
}
