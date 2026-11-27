#include <cmath>
#include <cstdint>
#include <map>
#include <set>
#include <vector>

#include <doctest/doctest.h>

#include "Planet/EditSummary.hpp"
#include "Planet/EditTools.hpp"
#include "Support/PlanetFixtures.hpp"

// The two toys that make edits (Docs/adr/018-edits-overlay-and-far-summary.md, section F): a bowl dug into the ground and a tower raised on it. Each is the list the definition says, refuses what it cannot
// make with a reason, and gives the voxels and the far summary something to show.

namespace {

using planet::Cell;
using planet::CellEdit;

constexpr std::int32_t centreI = 150000;
constexpr std::int32_t centreJ = 150000;

} // namespace

TEST_CASE("planet_tools_a_crater_is_a_half_sphere_of_air_whose_columns_run_from_the_ground_down") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = planet_test::voxelWorldOf(testPlanet);
  constexpr std::int32_t radius = 6;
  Cell const centre{0, centreI, centreJ, 0};
  auto const edits = planet::craterEdits(testPlanet.program, testPlanet.height, world, centre, radius);
  REQUIRE(edits.has_value());

  // The columns of the disc, and in each the cells from the ground down by floor(sqrt(r^2 - d^2)) more, all air, each cell once.
  std::map<std::pair<std::int32_t, std::int32_t>, std::vector<std::int32_t>> columns;
  std::set<Cell> seen;
  for (CellEdit const &edit : *edits) {
    CHECK(edit.block == planet::blocks::air);
    CHECK(edit.cell.face == 0);
    CHECK(seen.insert(edit.cell).second);
    columns[{edit.cell.i, edit.cell.j}].push_back(edit.cell.k);
  }
  std::size_t discColumns = 0;
  std::size_t expectedCells = 0;
  for (std::int32_t dj = -radius; dj <= radius; ++dj) {
    for (std::int32_t di = -radius; di <= radius; ++di) {
      std::int32_t const room = radius * radius - (di * di + dj * dj);
      if (room < 0) {
        CHECK(!columns.contains({centreI + di, centreJ + dj}));
        continue;
      }
      ++discColumns;
      auto const depth = static_cast<std::int32_t>(std::floor(std::sqrt(static_cast<double>(room))));
      std::int32_t const ground = planet_test::groundLevelAt(testPlanet, world, 0, centreI + di, centreJ + dj);
      auto const at = columns.find({centreI + di, centreJ + dj});
      REQUIRE(at != columns.end());
      REQUIRE(at->second.size() == static_cast<std::size_t>(depth) + 1);
      for (std::size_t n = 0; n < at->second.size(); ++n) {
        CHECK(at->second[n] == ground - static_cast<std::int32_t>(n)); // from the top down
      }
      expectedCells += static_cast<std::size_t>(depth) + 1;
    }
  }
  CHECK(columns.size() == discColumns);
  CHECK(edits->size() == expectedCells);
  // A half sphere: the middle column is `radius` deeper than its ground and the rim one cell.
  CHECK(columns[{centreI, centreJ}].size() == static_cast<std::size_t>(radius) + 1);
  CHECK(columns[{centreI + radius, centreJ}].size() == 1);

  // The same list every time (a pure function of the program, the world and the numbers).
  auto const again = planet::craterEdits(testPlanet.program, testPlanet.height, world, centre, radius);
  REQUIRE(again.has_value());
  CHECK(*again == *edits);
}

TEST_CASE("planet_tools_a_tower_is_a_square_of_stone_columns_each_on_its_own_ground") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = planet_test::voxelWorldOf(testPlanet);
  auto const edits = planet::towerEdits(testPlanet.program, testPlanet.height, world, Cell{2, 90000, 40000, 0}, 2, 7);
  REQUIRE(edits.has_value());
  CHECK(edits->size() == 5u * 5u * 7u);
  std::set<Cell> seen;
  for (CellEdit const &edit : *edits) {
    CHECK(edit.block == planet::blocks::stone);
    CHECK(edit.cell.face == 2);
    CHECK(edit.cell.i >= 90000 - 2);
    CHECK(edit.cell.i <= 90000 + 2);
    CHECK(edit.cell.j >= 40000 - 2);
    CHECK(edit.cell.j <= 40000 + 2);
    std::int32_t const ground = planet_test::groundLevelAt(testPlanet, world, 2, edit.cell.i, edit.cell.j);
    CHECK(edit.cell.k > ground);
    CHECK(edit.cell.k <= ground + 7);
    CHECK(seen.insert(edit.cell).second);
  }
  // A tower of half width 0 is one column.
  auto const one = planet::towerEdits(testPlanet.program, testPlanet.height, world, Cell{2, 90000, 40000, 0}, 0, 3);
  REQUIRE(one.has_value());
  CHECK(one->size() == 3);
}

TEST_CASE("planet_tools_refuse_what_they_cannot_make_and_say_why") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = planet_test::voxelWorldOf(testPlanet);
  auto const message = [](auto const &result) { return result.has_value() ? std::string() : result.error(); };
  Cell const ok{0, centreI, centreJ, 0};
  CHECK(message(planet::craterEdits(testPlanet.program, testPlanet.height, world, ok, 0)).find("radius is from 1 to 64") != std::string::npos);
  CHECK(message(planet::craterEdits(testPlanet.program, testPlanet.height, world, ok, 65)).find("radius is from 1 to 64") != std::string::npos);
  CHECK(message(planet::craterEdits(testPlanet.program, testPlanet.height, world, ok, 64)).empty()); // the largest is made
  CHECK(message(planet::craterEdits(testPlanet.program, testPlanet.height, world, Cell{0, 5, centreJ, 0}, 6)).find("crosses the edge of face 0") != std::string::npos);
  CHECK(message(planet::craterEdits(testPlanet.program, testPlanet.height, world, Cell{0, centreI, 5, 0}, 6)).find("crosses the edge of face 0") != std::string::npos);
  auto const last = static_cast<std::int32_t>(world.lattice.cells) - 1;
  CHECK(message(planet::craterEdits(testPlanet.program, testPlanet.height, world, Cell{1, last - 3, centreJ, 0}, 6)).find("crosses the edge of face 1") != std::string::npos);
  CHECK(message(planet::craterEdits(testPlanet.program, testPlanet.height, world, Cell{1, last - 5, centreJ, 0}, 6)).find("crosses the edge of face 1") != std::string::npos); // the footprint's last column is one past the face
  CHECK(message(planet::craterEdits(testPlanet.program, testPlanet.height, world, Cell{1, last - 6, centreJ, 0}, 6)).empty());                                            // and one cell less is the face's own last
  CHECK(message(planet::craterEdits(testPlanet.program, testPlanet.height, world, Cell{6, centreI, centreJ, 0}, 6)).find("not one of the lattice's") != std::string::npos);
  CHECK(message(planet::craterEdits(testPlanet.program, testPlanet.height, world, Cell{0, -1, centreJ, 0}, 6)).find("not one of the lattice's") != std::string::npos);
  CHECK(message(planet::towerEdits(testPlanet.program, testPlanet.height, world, ok, -1, 3)).find("half width is from 0 to 64") != std::string::npos);
  CHECK(message(planet::towerEdits(testPlanet.program, testPlanet.height, world, ok, 65, 3)).find("half width is from 0 to 64") != std::string::npos);
  CHECK(message(planet::towerEdits(testPlanet.program, testPlanet.height, world, ok, 1, 0)).find("height is from 1 to 256") != std::string::npos);
  CHECK(message(planet::towerEdits(testPlanet.program, testPlanet.height, world, ok, 1, 257)).find("height is from 1 to 256") != std::string::npos);
  CHECK(message(planet::towerEdits(testPlanet.program, testPlanet.height, world, ok, 1, 256)).empty());
  CHECK(message(planet::towerEdits(testPlanet.program, testPlanet.height, world, ok, 1, 1)).empty()); // the least a tower may be: one cell high
  // A world that is not the lattice's own (a shape that fails the check) is refused with the check's words.
  planet::VoxelWorld broken = world;
  broken.shape.radius = world.shape.radius * 2.0;
  CHECK(!message(planet::craterEdits(testPlanet.program, testPlanet.height, broken, ok, 3)).empty());
}

TEST_CASE("planet_tools_what_they_make_is_dug_or_built_in_the_voxels_and_in_the_far_summary") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = planet_test::voxelWorldOf(testPlanet);
  constexpr std::int32_t radius = 10;
  Cell const centre{0, centreI + 100, centreJ + 100, 0};
  auto const crater = planet::craterEdits(testPlanet.program, testPlanet.height, world, centre, radius);
  auto const tower = planet::towerEdits(testPlanet.program, testPlanet.height, world, Cell{0, centreI + 200, centreJ + 100, 0}, 3, 12);
  REQUIRE(crater.has_value());
  REQUIRE(tower.has_value());
  planet::EditOverlay overlay(world.lattice);
  auto const first = overlay.setMany(*crater);
  auto const second = overlay.setMany(*tower);
  REQUIRE(first.has_value());
  REQUIRE(second.has_value());
  auto const snapshot = overlay.snapshot();

  // The voxels: the middle of the crater is air from the ground down by `radius`, the stone below it is the ground's own; the tower is 12 stone cells above its ground.
  std::int32_t const ground = planet_test::groundLevelAt(testPlanet, world, 0, centre.i, centre.j);
  CHECK(snapshot->at(Cell{0, centre.i, centre.j, ground}) == planet::blocks::air);
  CHECK(snapshot->at(Cell{0, centre.i, centre.j, ground - radius}) == planet::blocks::air);
  CHECK(!snapshot->at(Cell{0, centre.i, centre.j, ground - radius - 1}).has_value());
  CHECK(!snapshot->at(Cell{0, centre.i, centre.j, ground + 1}).has_value());
  std::int32_t const base = planet_test::groundLevelAt(testPlanet, world, 0, centreI + 200, centreJ + 100);
  CHECK(snapshot->at(Cell{0, centreI + 200, centreJ + 100, base + 12}) == planet::blocks::stone);
  CHECK(!snapshot->at(Cell{0, centreI + 200, centreJ + 100, base + 13}).has_value());

  // The far summary: the crater's columns are dug, the tower's built, each with its own depth and height.
  jobs::JobSystem pool(2);
  planet::EditSummaryTable table(std::make_shared<gen::Program const>(testPlanet.program), testPlanet.height, world);
  std::vector<planet::ColumnKey> columns = first->columns;
  columns.insert(columns.end(), second->columns.begin(), second->columns.end());
  auto const summary = table.update(pool, *snapshot, columns);
  REQUIRE(!summary->empty());
  float deepest = 0.0f;
  float rise = 0.0f;
  double dug = 0.0;
  double built = 0.0;
  for (planet::EditSummary::Entry const &entry : summary->entries()) {
    deepest = std::max(deepest, entry.summary.deepest);
    rise = std::max(rise, entry.summary.heightDelta);
    dug += static_cast<double>(entry.summary.dug) * 64.0;
    built += static_cast<double>(entry.summary.built) * 64.0;
  }
  CHECK(deepest == static_cast<float>(radius + 1)); // the middle column: the ground's cell and `radius` more
  CHECK(rise > 0.0f);
  std::size_t discColumns = 0;
  for (std::int32_t dj = -radius; dj <= radius; ++dj) {
    for (std::int32_t di = -radius; di <= radius; ++di) {
      discColumns += (di * di + dj * dj <= radius * radius) ? 1 : 0;
    }
  }
  CHECK(dug == doctest::Approx(static_cast<double>(discColumns)));
  CHECK(built == doctest::Approx(49.0)); // 7 x 7 columns
}

TEST_CASE("planet_tools_a_footprint_may_touch_the_first_and_last_column_of_a_face_in_i_and_in_j_and_the_least_crater_and_the_widest_tower_are_made") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = planet_test::voxelWorldOf(testPlanet);
  auto const message = [](auto const &result) { return result.has_value() ? std::string() : result.error(); };
  auto const crater = [&](Cell centre, std::int32_t radius) { return message(planet::craterEdits(testPlanet.program, testPlanet.height, world, centre, radius)); };
  auto const last = static_cast<std::int32_t>(world.lattice.cells) - 1;
  // A footprint of 6 cells reaches column 0 from cell 6 and the face's last column from `last - 6`, along i and along j, and crosses the edge from one cell beyond.
  CHECK(crater(Cell{0, 6, centreJ, 0}, 6).empty());
  CHECK(crater(Cell{0, centreI, 6, 0}, 6).empty());
  CHECK(crater(Cell{1, last - 6, centreJ, 0}, 6).empty());
  CHECK(crater(Cell{1, centreI, last - 6, 0}, 6).empty());
  CHECK(crater(Cell{0, 5, centreJ, 0}, 6).find("crosses the edge of face 0") != std::string::npos);
  CHECK(crater(Cell{0, centreI, 5, 0}, 6).find("crosses the edge of face 0") != std::string::npos);
  CHECK(crater(Cell{1, last - 5, centreJ, 0}, 6).find("crosses the edge of face 1") != std::string::npos);
  CHECK(crater(Cell{1, centreI, last - 5, 0}, 6).find("crosses the edge of face 1") != std::string::npos);
  // The smallest crater (radius 1) is made, and the widest tower (half a width of 64: 129 x 129 columns).
  Cell const ok{0, centreI, centreJ, 0};
  auto const one = planet::craterEdits(testPlanet.program, testPlanet.height, world, ok, 1);
  REQUIRE(one.has_value());
  CHECK(!one->empty());
  auto const widest = planet::towerEdits(testPlanet.program, testPlanet.height, world, ok, 64, 1);
  REQUIRE(widest.has_value());
  CHECK(widest->size() == 129u * 129u);
}

TEST_CASE("planet_tools_a_tower_stands_on_the_ground_of_each_of_its_own_columns_where_the_ground_is_not_flat") {
  planet_test::TestPlanet const testPlanet = planet_test::makeTestPlanet();
  planet::VoxelWorld const world = planet_test::voxelWorldOf(testPlanet);
  constexpr std::int32_t half = 5;
  constexpr std::int32_t height = 3;
  auto const tower = planet::towerEdits(testPlanet.program, testPlanet.height, world, Cell{0, centreI, centreJ, 0}, half, height);
  REQUIRE(tower.has_value());
  CHECK(tower->size() == static_cast<std::size_t>((2 * half + 1) * (2 * half + 1) * height));
  std::map<std::pair<std::int32_t, std::int32_t>, std::vector<std::int32_t>> columns;
  for (CellEdit const &edit : *tower) {
    CHECK(edit.block == planet::blocks::stone);
    columns[{edit.cell.i, edit.cell.j}].push_back(edit.cell.k);
  }
  std::set<std::int32_t> grounds;
  for (std::int32_t dj = -half; dj <= half; ++dj) {
    for (std::int32_t di = -half; di <= half; ++di) {
      std::int32_t const ground = planet_test::groundLevelAt(testPlanet, world, 0, centreI + di, centreJ + dj);
      grounds.insert(ground);
      auto const at = columns.find({centreI + di, centreJ + dj});
      REQUIRE(at != columns.end());
      REQUIRE(at->second.size() == static_cast<std::size_t>(height));
      for (std::int32_t h = 1; h <= height; ++h) {
        CHECK(at->second[static_cast<std::size_t>(h - 1)] == ground + h); // from the ground up, in the column's own ground
      }
    }
  }
  CHECK(grounds.size() >= 2); // the test means something only where the ground changes under the tower
}
