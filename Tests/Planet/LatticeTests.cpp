#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "Jobs/JobSystem.hpp"
#include "Math/Hash.hpp"
#include "Math/Random.hpp"
#include "Planet/Lattice.hpp"
#include "Planet/Mapping.hpp"
#include "Universe/Pose.hpp"

// The voxels' lattice on a sphere (Docs/adr/016-voxels-on-a-sphere.md, sections A, B and D): the vertices exact from every face that holds them, the integer fold across a cube's
// edge checked against the geometry for every cell of a small planet, the cells' shapes against the ADR's measured table, the inverse, and the turn.

namespace {

constexpr double earthRadius = 6371000.0;

bool sameBits(glm::dvec3 const &a, glm::dvec3 const &b) { return a.x == b.x && a.y == b.y && a.z == b.z && std::signbit(a.x) == std::signbit(b.x) && std::signbit(a.y) == std::signbit(b.y) && std::signbit(a.z) == std::signbit(b.z); }

planet::Lattice earth() { return planet::makeLattice(earthRadius); }

planet::Lattice small(std::uint32_t cells) {
  planet::Lattice lattice;
  lattice.cells = cells;
  lattice.baseRadius = 100.0;
  return lattice;
}

/** The two vertices (as indices on the cell's own face) of the cell's side `side`. */
std::array<std::array<std::int64_t, 2>, 2> sideVertices(planet::Cell const &cell, planet::Side side) {
  std::int64_t const i = cell.i;
  std::int64_t const j = cell.j;
  switch (side) {
  case planet::Side::PlusI:
    return {{{i + 1, j}, {i + 1, j + 1}}};
  case planet::Side::MinusI:
    return {{{i, j}, {i, j + 1}}};
  case planet::Side::PlusJ:
    return {{{i, j + 1}, {i + 1, j + 1}}};
  case planet::Side::MinusJ:
    return {{{i, j}, {i + 1, j}}};
  }
  return {};
}

/** The side's two vertex directions as a set of the bits' text, so that two cells' shared edge compares whatever the order. */
std::set<std::array<double, 3>> sideDirections(planet::Lattice const &lattice, planet::Cell const &cell, planet::Side side) {
  std::set<std::array<double, 3>> directions;
  for (auto const &vertex : sideVertices(cell, side)) {
    glm::dvec3 const d = planet::vertexDirection(lattice, cell.face, vertex[0], vertex[1]);
    directions.insert({d.x, d.y, d.z});
  }
  return directions;
}

glm::dquat quaternionFor(math::Stream &stream) {
  glm::dquat q(stream.nextDouble() - 0.5, stream.nextDouble() - 0.5, stream.nextDouble() - 0.5, stream.nextDouble() - 0.5);
  return glm::normalize(q);
}

planet::Cell randomCell(math::Stream &stream, planet::Lattice const &lattice, int layers = 5000) {
  planet::Cell cell;
  cell.face = static_cast<std::uint8_t>(stream.below(6u));
  cell.i = static_cast<std::int32_t>(stream.below(std::uint64_t{lattice.cells}));
  cell.j = static_cast<std::int32_t>(stream.below(std::uint64_t{lattice.cells}));
  cell.k = static_cast<std::int32_t>(stream.below(static_cast<std::uint64_t>(layers) * 2u)) - layers;
  return cell;
}

} // namespace

TEST_CASE("planet_lattice_a_planets_cells_a_side_are_the_multiple_of_32_nearest_its_face") {
  CHECK(planet::cellsAcross(earthRadius) == 10007552u); // pi R / 2 = 10,007,543.4 m: 312,736 chunks
  CHECK(planet::cellsAcross(earthRadius) % planet::chunkCells == 0);
  // Mars (3,389.5 km), the Moon (1,737.4 km) and Jupiter (69,911 km).
  CHECK(planet::cellsAcross(3389500.0) % planet::chunkCells == 0);
  CHECK(std::fabs(static_cast<double>(planet::cellsAcross(3389500.0)) - 3389500.0 * 1.5707963267948966) <= 16.0);
  CHECK(std::fabs(static_cast<double>(planet::cellsAcross(69911000.0)) - 69911000.0 * 1.5707963267948966) <= 16.0);
  // The nearest multiple, not the floor: half a chunk either side of pi R / 2 / 32.
  CHECK(planet::cellsAcross(1000.0) == 1568u);   // 1570.8 -> 49.09 chunks -> 49 * 32
  CHECK(planet::cellsAcross(1012.0) == 1600u);   // 1589.6 -> 49.7 chunks -> 50 * 32
  // The ends of the range and what is not a radius.
  CHECK(planet::cellsAcross(1.0) == planet::chunkCells);
  CHECK(planet::cellsAcross(0.0) == planet::chunkCells);
  CHECK(planet::cellsAcross(-5.0) == planet::chunkCells);
  CHECK(planet::cellsAcross(std::numeric_limits<double>::quiet_NaN()) == planet::chunkCells);
  CHECK(planet::cellsAcross(std::numeric_limits<double>::infinity()) == planet::chunkCells);
  CHECK(planet::cellsAcross(1e30) == planet::maxLatticeCells);
  // Monotone.
  std::uint32_t previous = 0;
  for (double radius = 100.0; radius < 1e8; radius *= 1.37) {
    std::uint32_t const cells = planet::cellsAcross(radius);
    CHECK(cells >= previous);
    previous = cells;
  }
}

TEST_CASE("planet_lattice_made_for_a_radius_starts_half_a_layer_below_it_and_normalises_its_turn") {
  planet::Lattice const lattice = planet::makeLattice(earthRadius);
  CHECK(lattice.baseRadius == earthRadius - 0.5);
  CHECK(lattice.cells == 10007552u);
  CHECK(lattice.orientation == glm::dquat(1.0, 0.0, 0.0, 0.0));
  CHECK(!planet::checkLattice(lattice).has_value());

  // The radius gives the cells and the base: not only the Earth's, which are the struct's own defaults.
  planet::Lattice const moon = planet::makeLattice(1737400.0);
  CHECK(moon.baseRadius == 1737399.5);
  CHECK(moon.cells == planet::cellsAcross(1737400.0));
  CHECK(moon.cells == 2729088u);
  planet::Lattice const rock = planet::makeLattice(100.0);
  CHECK(rock.baseRadius == 99.5);
  CHECK(rock.cells == 160u);
  CHECK(!planet::checkLattice(rock).has_value());

  // A turn that is not of unit length is made so; a NaN, an infinity and a zero are the identity.
  planet::Lattice const scaled = planet::makeLattice(earthRadius, glm::dquat(2.0, 0.0, 0.0, 0.0)); // w = 2
  CHECK(scaled.orientation == glm::dquat(1.0, 0.0, 0.0, 0.0));
  planet::Lattice const slanted = planet::makeLattice(earthRadius, glm::dquat(1.0, 1.0, 0.0, 0.0)); // w = 1, x = 1
  CHECK(std::fabs(glm::length(slanted.orientation) - 1.0) < 1e-15);
  CHECK(slanted.orientation.x == doctest::Approx(std::sqrt(0.5)).epsilon(1e-15));
  CHECK(slanted.orientation.w == doctest::Approx(std::sqrt(0.5)).epsilon(1e-15));
  double const nan = std::numeric_limits<double>::quiet_NaN();
  CHECK(planet::makeLattice(earthRadius, glm::dquat(nan, 0.0, 0.0, 0.0)).orientation == glm::dquat(1.0, 0.0, 0.0, 0.0));
  CHECK(planet::makeLattice(earthRadius, glm::dquat(0.0, 0.0, 0.0, 0.0)).orientation == glm::dquat(1.0, 0.0, 0.0, 0.0));
  CHECK(planet::makeLattice(earthRadius, glm::dquat(std::numeric_limits<double>::infinity(), 0.0, 0.0, 0.0)).orientation == glm::dquat(1.0, 0.0, 0.0, 0.0));
}

TEST_CASE("planet_lattice_the_defaults_are_the_earths_lattice_and_the_first_cell") {
  planet::Lattice const lattice;
  planet::Lattice const made = planet::makeLattice(earthRadius);
  CHECK(lattice.cells == made.cells);
  CHECK(lattice.baseRadius == made.baseRadius);
  CHECK(lattice.orientation == made.orientation);
  CHECK(!planet::checkLattice(lattice).has_value());
  planet::Cell const cell;
  CHECK(cell.face == 0);
  CHECK(cell.i == 0);
  CHECK(cell.j == 0);
  CHECK(cell.k == 0);
  CHECK(cell == planet::Cell{0, 0, 0, 0});
  CHECK(cell != planet::Cell{1, 0, 0, 0});
  CHECK(cell != planet::Cell{0, 1, 0, 0});
  CHECK(cell != planet::Cell{0, 0, 1, 0});
  CHECK(cell != planet::Cell{0, 0, 0, 1});
  CHECK(planet::Cell{0, 0, 0, 1} < planet::Cell{0, 0, 1, 0}); // face, then i, then j, then k
  CHECK(planet::Cell{0, 0, 1, 0} < planet::Cell{0, 1, 0, 0});
  CHECK(planet::Cell{0, 1, 0, 0} < planet::Cell{1, 0, 0, 0});
}

TEST_CASE("planet_lattice_a_lattice_is_refused_in_a_sentence_at_each_edge_of_each_field") {
  planet::Lattice lattice = earth();
  CHECK(!planet::checkLattice(lattice).has_value());

  planet::Lattice bad = lattice;
  bad.cells = planet::chunkCells;
  CHECK(!planet::checkLattice(bad).has_value());
  bad.cells = planet::maxLatticeCells;
  CHECK(!planet::checkLattice(bad).has_value());
  bad.cells = planet::chunkCells - 1;
  CHECK(planet::checkLattice(bad).value_or("").find("multiple of 32") != std::string::npos);
  bad.cells = 0;
  CHECK(planet::checkLattice(bad).has_value());
  bad.cells = planet::chunkCells + 1;
  CHECK(planet::checkLattice(bad).has_value());
  bad.cells = planet::maxLatticeCells + planet::chunkCells;
  CHECK(planet::checkLattice(bad).has_value());

  bad = lattice;
  bad.baseRadius = 0.0;
  CHECK(planet::checkLattice(bad).value_or("").find("base radius") != std::string::npos);
  bad.baseRadius = -1.0;
  CHECK(planet::checkLattice(bad).has_value());
  bad.baseRadius = std::numeric_limits<double>::quiet_NaN();
  CHECK(planet::checkLattice(bad).has_value());
  bad.baseRadius = std::numeric_limits<double>::infinity();
  CHECK(planet::checkLattice(bad).has_value());
  bad.baseRadius = 1e-9;
  CHECK(!planet::checkLattice(bad).has_value());

  bad = lattice;
  bad.orientation = glm::dquat(1.0, 1e-8, 0.0, 0.0); // length 1 + 5e-17: inside the tolerance
  CHECK(!planet::checkLattice(bad).has_value());
  bad.orientation = glm::dquat(1.0 + 5e-10, 0.0, 0.0, 0.0); // 5e-10 off: inside the tolerance of 1e-9
  CHECK(!planet::checkLattice(bad).has_value());
  bad.orientation = glm::dquat(1.0 - 5e-10, 0.0, 0.0, 0.0);
  CHECK(!planet::checkLattice(bad).has_value());
  bad.orientation = glm::dquat(1.0 + 2e-9, 0.0, 0.0, 0.0); // 2e-9 off: outside it
  CHECK(planet::checkLattice(bad).value_or("").find("unit quaternion") != std::string::npos);
  bad.orientation = glm::dquat(1.0 - 2e-9, 0.0, 0.0, 0.0);
  CHECK(planet::checkLattice(bad).has_value());
  bad.orientation = glm::dquat(1.0 + 2e-9, 0.0, 0.0, 0.0);
  CHECK(planet::checkLattice(bad).value_or("").find("unit quaternion") != std::string::npos);
  bad.orientation = glm::dquat(1.0 - 2e-9, 0.0, 0.0, 0.0);
  CHECK(planet::checkLattice(bad).has_value());
  bad.orientation = glm::dquat(std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0, 0.0);
  CHECK(planet::checkLattice(bad).has_value());
  bad.orientation = glm::dquat(0.0, 0.0, 0.0, 0.0);
  CHECK(planet::checkLattice(bad).has_value());
}

TEST_CASE("planet_lattice_cells_are_valid_inside_a_face_and_nowhere_else") {
  planet::Lattice const lattice = small(64);
  CHECK(planet::isValid(lattice, planet::Cell{0, 0, 0, 0}));
  CHECK(planet::isValid(lattice, planet::Cell{5, 63, 63, -100}));
  CHECK(planet::isValid(lattice, planet::Cell{3, 10, 20, 1 << 30}));
  CHECK(!planet::isValid(lattice, planet::Cell{6, 0, 0, 0}));
  CHECK(!planet::isValid(lattice, planet::Cell{0, 64, 0, 0}));
  CHECK(!planet::isValid(lattice, planet::Cell{0, 0, 64, 0}));
  CHECK(!planet::isValid(lattice, planet::Cell{0, -1, 0, 0}));
  CHECK(!planet::isValid(lattice, planet::Cell{0, 0, -1, 0}));
}

TEST_CASE("planet_lattice_a_line_is_one_number_whoever_asks_and_the_ends_are_exactly_minus_one_and_one") {
  for (std::uint32_t const cells : {32u, 64u, 10007552u, planet::maxLatticeCells}) {
    CHECK(planet::latticeCoordinate(0, cells) == -1.0);
    CHECK(planet::latticeCoordinate(2 * static_cast<std::int64_t>(cells), cells) == 1.0);
    CHECK(planet::latticeCoordinate(static_cast<std::int64_t>(cells), cells) == 0.0);
    math::Stream stream(31, cells);
    for (int n = 0; n < 200; ++n) {
      auto const i = static_cast<std::int64_t>(stream.below(std::uint64_t{cells}));
      // Odd in the centre of the face to the bit: line i and line N - i are each other's negatives, the centre of cell i and of cell N - 1 - i too.
      CHECK(planet::latticeCoordinate(2 * i, cells) == -planet::latticeCoordinate(2 * (static_cast<std::int64_t>(cells) - i), cells));
      CHECK(planet::latticeCoordinate(2 * i + 1, cells) == -planet::latticeCoordinate(2 * (static_cast<std::int64_t>(cells) - 1 - i) + 1, cells));
      // Between its neighbours, strictly.
      CHECK(planet::latticeCoordinate(2 * i, cells) < planet::latticeCoordinate(2 * i + 1, cells));
      CHECK(planet::latticeCoordinate(2 * i + 1, cells) < planet::latticeCoordinate(2 * i + 2, cells));
    }
  }
  // The numbers of the ADR: the cell of an Earth that is the first after the centre is 1/N wide in s.
  CHECK(planet::latticeCoordinate(10007552 + 2, 10007552u) - planet::latticeCoordinate(10007552, 10007552u) == doctest::Approx(2.0 / 10007552.0).epsilon(1e-9));
}

TEST_CASE("planet_lattice_every_vertex_on_a_cubes_edge_or_corner_is_the_same_bits_from_every_face_that_holds_it") {
  // Exhaustive on a small planet: every boundary vertex of every face against every vertex of every other face. An edge vertex has exactly one twin, a corner two.
  planet::Lattice const lattice = small(64);
  std::uint32_t const n = lattice.cells;
  struct Vertex {
    unsigned face;
    std::int64_t i;
    std::int64_t j;
    glm::dvec3 direction;
  };
  std::vector<Vertex> all;
  for (unsigned face = 0; face < planet::faceCount; ++face) {
    for (std::int64_t j = 0; j <= n; ++j) {
      for (std::int64_t i = 0; i <= n; ++i) {
        all.push_back({face, i, j, planet::vertexDirection(lattice, face, i, j)});
      }
    }
  }
  std::size_t edgeVertices = 0;
  std::size_t cornerVertices = 0;
  math::Stream pick(30);
  for (Vertex const &v : all) {
    bool const onI = v.i == 0 || v.i == n;
    bool const onJ = v.j == 0 || v.j == n;
    if (!onI && !onJ && pick.below(40u) != 0) {
      continue; // an inner vertex has no twin: one in forty is looked at (the pairs are 25,350 squared)
    }
    std::size_t twins = 0;
    for (Vertex const &w : all) {
      if (w.face != v.face && sameBits(v.direction, w.direction)) {
        ++twins;
      }
    }
    if (onI && onJ) {
      CHECK(twins == 2);
      ++cornerVertices;
    } else if (onI || onJ) {
      CHECK(twins == 1);
      ++edgeVertices;
    } else {
      CHECK(twins == 0);
    }
  }
  CHECK(cornerVertices == 6 * 4);    // each corner is held by three faces: 8 corners x 3
  CHECK(edgeVertices == 6 * 4 * 63); // 12 edges x 63 inner vertices x 2 faces
}

TEST_CASE("planet_lattice_an_edge_vertex_of_an_earth_is_the_same_bits_from_both_faces_at_sampled_indices") {
  planet::Lattice const lattice = earth();
  std::int64_t const n = lattice.cells;
  // Face 4 (+z) meets face 0 (+x) along a = x = 1: the +z face's vertices at i = N, any j, are the +x face's vertices on its z = 1 edge: face 0's b axis is z, so j = N, any i along y.
  for (std::int64_t const index : {std::int64_t{0}, std::int64_t{1}, std::int64_t{12345}, n / 2, n - 1, n}) {
    glm::dvec3 const fromZ = planet::vertexDirection(lattice, 4, n, index); // +z face: x = 1, y = s(index)
    glm::dvec3 const fromX = planet::vertexDirection(lattice, 0, index, n); // +x face: y = s(index), z = 1
    CHECK(sameBits(fromZ, fromX));
  }
  // The control, so that the test above can fail: a length summed in the order of each face's own axes (the normal, a, then b) instead of x, y, z gives the two faces' vertices
  // different bits at some indices, which is why `normalizedDirection` sums in one fixed order.
  auto const inOwnOrder = [&](unsigned face, std::int64_t i, std::int64_t j) {
    planet::FaceAxes const axes = planet::faceAxes(face);
    glm::dvec3 const point = planet::cubePoint(face, planet::tangentCoordinate(planet::latticeCoordinate(2 * i, lattice.cells)), planet::tangentCoordinate(planet::latticeCoordinate(2 * j, lattice.cells)));
    double const component[3] = {point.x, point.y, point.z};
    double const sum = component[axes.normalAxis] * component[axes.normalAxis] + component[axes.aAxis] * component[axes.aAxis] + component[axes.bAxis] * component[axes.bAxis];
    double const length = std::sqrt(sum);
    return glm::dvec3(point.x / length, point.y / length, point.z / length);
  };
  std::size_t differing = 0;
  for (std::int64_t step = 1; step < 700; ++step) { // along the whole edge: near the middle of the face (y near 1) the sums are exact in either order
    std::int64_t const index = n * step / 700;
    differing += sameBits(inOwnOrder(4, n, index), inOwnOrder(0, index, n)) ? 0 : 1;
  }
  CHECK(differing > 0);
}

TEST_CASE("planet_lattice_the_neighbour_of_a_cell_shares_its_edge_bit_for_bit_and_has_it_for_a_neighbour_on_every_cell_of_a_small_planet") {
  planet::Lattice const lattice = small(planet::chunkCells);
  std::uint32_t const n = lattice.cells;
  std::map<planet::Cell, int> inDegree;
  for (unsigned face = 0; face < planet::faceCount; ++face) {
    for (std::int32_t j = 0; j < static_cast<std::int32_t>(n); ++j) {
      for (std::int32_t i = 0; i < static_cast<std::int32_t>(n); ++i) {
        planet::Cell const cell{static_cast<std::uint8_t>(face), i, j, 7};
        for (unsigned s = 0; s < 4; ++s) {
          auto const side = static_cast<planet::Side>(s);
          planet::Cell const other = planet::neighbour(n, cell, side);
          REQUIRE(planet::isValid(lattice, other));
          CHECK(other.k == cell.k);
          CHECK(other != cell);
          planet::Side const back = planet::facing(n, cell, side);
          CHECK(planet::neighbour(n, other, back) == cell);
          CHECK(sideDirections(lattice, cell, side) == sideDirections(lattice, other, back));
          ++inDegree[other];
        }
      }
    }
  }
  // Every cell is the neighbour of exactly four cells: a bijection on each side.
  CHECK(inDegree.size() == 6u * n * n);
  for (auto const &[cell, count] : inDegree) {
    CHECK(count == 4);
  }
}

TEST_CASE("planet_lattice_the_four_sides_of_a_cell_reach_four_different_cells_and_a_step_on_a_face_is_plus_or_minus_one") {
  planet::Lattice const lattice = small(64);
  math::Stream stream(32);
  for (int n = 0; n < 500; ++n) {
    planet::Cell const cell = randomCell(stream, lattice, 10);
    std::set<planet::Cell> reached;
    for (unsigned s = 0; s < 4; ++s) {
      planet::Cell const other = planet::neighbour(lattice.cells, cell, static_cast<planet::Side>(s));
      reached.insert(other);
      if (other.face == cell.face) {
        CHECK(std::abs(other.i - cell.i) + std::abs(other.j - cell.j) == 1);
      }
    }
    CHECK(reached.size() == 4);
  }
  // The four sides on a face's interior.
  planet::Cell const middle{2, 10, 20, 0};
  CHECK(planet::neighbour(64, middle, planet::Side::PlusI) == planet::Cell{2, 11, 20, 0});
  CHECK(planet::neighbour(64, middle, planet::Side::MinusI) == planet::Cell{2, 9, 20, 0});
  CHECK(planet::neighbour(64, middle, planet::Side::PlusJ) == planet::Cell{2, 10, 21, 0});
  CHECK(planet::neighbour(64, middle, planet::Side::MinusJ) == planet::Cell{2, 10, 19, 0});
  // The last cell of a row and the first: the step is made on the face up to the very edge, and folds past it.
  CHECK(planet::neighbour(64, planet::Cell{2, 62, 20, 0}, planet::Side::PlusI).face == 2);
  CHECK(planet::neighbour(64, planet::Cell{2, 63, 20, 0}, planet::Side::PlusI).face != 2);
  CHECK(planet::neighbour(64, planet::Cell{2, 1, 20, 0}, planet::Side::MinusI).face == 2);
  CHECK(planet::neighbour(64, planet::Cell{2, 0, 20, 0}, planet::Side::MinusI).face != 2);
  CHECK(planet::neighbour(64, planet::Cell{2, 20, 62, 0}, planet::Side::PlusJ).face == 2);
  CHECK(planet::neighbour(64, planet::Cell{2, 20, 63, 0}, planet::Side::PlusJ).face != 2);
  CHECK(planet::neighbour(64, planet::Cell{2, 20, 1, 0}, planet::Side::MinusJ).face == 2);
  CHECK(planet::neighbour(64, planet::Cell{2, 20, 0, 0}, planet::Side::MinusJ).face != 2);
}

TEST_CASE("planet_lattice_a_cells_neighbours_are_a_cell_away_on_an_earth_at_the_edges_and_corners") {
  planet::Lattice const lattice = earth();
  std::int32_t const last = static_cast<std::int32_t>(lattice.cells) - 1;
  std::vector<std::int32_t> const picks = {0, 1, 2, 12345, last / 2, last - 2, last - 1, last};
  std::size_t folds = 0;
  for (unsigned face = 0; face < planet::faceCount; ++face) {
    for (std::int32_t const i : picks) {
      for (std::int32_t const j : picks) {
        planet::Cell const cell{static_cast<std::uint8_t>(face), i, j, 0};
        for (unsigned s = 0; s < 4; ++s) {
          auto const side = static_cast<planet::Side>(s);
          planet::Cell const other = planet::neighbour(lattice.cells, cell, side);
          REQUIRE(planet::isValid(lattice, other));
          folds += other.face != cell.face ? 1 : 0;
          // Close, by the shared edge's vertices and by the centres' distance: a cell is about 1 m, and its neighbour's centre about 1 m away.
          planet::Side const back = planet::facing(lattice.cells, cell, side);
          CHECK(planet::neighbour(lattice.cells, other, back) == cell);
          CHECK(sideDirections(lattice, cell, side) == sideDirections(lattice, other, back));
          double const distance = glm::length(planet::cellCentre(lattice, cell) - planet::cellCentre(lattice, other));
          CHECK(distance > 0.6);
          CHECK(distance < 1.5);
        }
      }
    }
  }
  CHECK(folds > 0);
}

TEST_CASE("planet_lattice_the_three_cells_that_meet_at_a_cubes_corner_are_each_others_neighbours") {
  planet::Lattice const lattice = small(planet::chunkCells);
  std::int32_t const last = static_cast<std::int32_t>(lattice.cells) - 1;
  std::set<std::set<planet::Cell>> triples;
  for (unsigned face = 0; face < planet::faceCount; ++face) {
    for (std::int32_t const i : {0, last}) {
      for (std::int32_t const j : {0, last}) {
        planet::Cell const corner{static_cast<std::uint8_t>(face), i, j, 0};
        // The corner cell's two sides that leave the face.
        std::vector<planet::Cell> across;
        for (unsigned s = 0; s < 4; ++s) {
          planet::Cell const other = planet::neighbour(lattice.cells, corner, static_cast<planet::Side>(s));
          if (other.face != corner.face) {
            across.push_back(other);
          }
        }
        REQUIRE(across.size() == 2);
        CHECK(across[0].face != across[1].face);
        // They are neighbours of each other: three cells around one vertex.
        bool adjacent = false;
        for (unsigned s = 0; s < 4; ++s) {
          adjacent = adjacent || planet::neighbour(lattice.cells, across[0], static_cast<planet::Side>(s)) == across[1];
        }
        CHECK(adjacent);
        triples.insert(std::set<planet::Cell>{corner, across[0], across[1]});
      }
    }
  }
  CHECK(triples.size() == 8); // eight corners, each seen from three faces
}

TEST_CASE("planet_lattice_i_j_k_is_right_handed_on_every_face_and_under_a_turn") {
  math::Stream stream(33);
  for (int trial = 0; trial < 3; ++trial) {
    planet::Lattice lattice = earth();
    if (trial > 0) {
      lattice = planet::makeLattice(earthRadius, quaternionFor(stream));
    }
    for (int n = 0; n < 600; ++n) {
      planet::Cell const c = randomCell(stream, lattice, 200);
      glm::dvec3 const p = planet::vertexPosition(lattice, c.face, c.i, c.j, c.k);
      glm::dvec3 const ei = planet::vertexPosition(lattice, c.face, c.i + 1, c.j, c.k) - p;
      glm::dvec3 const ej = planet::vertexPosition(lattice, c.face, c.i, c.j + 1, c.k) - p;
      glm::dvec3 const ek = planet::vertexPosition(lattice, c.face, c.i, c.j, c.k + 1) - p;
      double const triple = glm::dot(glm::cross(ei, ej), ek);
      CHECK(triple > 0.1); // about a cubic metre where the cell is a cube
      CHECK(triple < 2.0);
    }
  }
}

TEST_CASE("planet_lattice_a_layer_is_exactly_one_metre_and_a_column_tapers_inward") {
  planet::Lattice const lattice = earth();
  math::Stream stream(34);
  for (int n = 0; n < 200; ++n) {
    planet::Cell const c = randomCell(stream, lattice, 3000);
    double const lower = glm::length(planet::vertexPosition(lattice, c.face, c.i, c.j, c.k));
    double const upper = glm::length(planet::vertexPosition(lattice, c.face, c.i, c.j, c.k + 1));
    CHECK(upper - lower == doctest::Approx(1.0).epsilon(1e-9));
    CHECK(lower == doctest::Approx(lattice.baseRadius + c.k).epsilon(1e-12));
    // The cell's centre is half a layer above its lower face and at the cell's centre direction.
    CHECK(glm::length(planet::cellCentre(lattice, c)) == doctest::Approx(lattice.baseRadius + c.k + 0.5).epsilon(1e-12));
  }
  // The planet's reference radius is the centre of layer 0: a column whose terrain is at height h is solid up to layer floor(h) (ADR 016, section B).
  planet::Cell const zero{4, 100, 100, 0};
  CHECK(glm::length(planet::cellCentre(lattice, zero)) == doctest::Approx(earthRadius).epsilon(1e-13));
}

TEST_CASE("planet_lattice_the_cells_of_an_earth_are_cubes_of_a_metre_at_a_faces_centre_and_follow_the_adrs_table_away_from_it") {
  planet::Lattice const lattice = earth();
  // The ADR's measured table (relative widths, worst shear in degrees) at angular distances from the centre of face 4 (+z), over every bearing.
  struct Row {
    double degrees;
    double shear;
    double narrowest;
  };
  std::vector<Row> const rows = {{1.0, 0.02, 0.999}, {5.0, 0.3, 0.995}, {10.0, 1.0, 0.983}, {20.0, 3.8, 0.935}, {30.0, 8.5, 0.860}, {40.0, 15.5, 0.760}};
  double const centreWidth = (lattice.baseRadius + 0.5) * 1.5707963267948966 / static_cast<double>(lattice.cells); // pi/2 of arc over N cells, at the layer's middle
  for (Row const &row : rows) {
    double worstShear = 0.0;
    double narrowest = 9.0;
    double widest = 0.0;
    for (int bearing = 0; bearing < 360; bearing += 7) {
      double const angle = row.degrees * 0.017453292519943295;
      double const b = static_cast<double>(bearing) * 0.017453292519943295;
      glm::dvec3 const direction(std::sin(angle) * std::cos(b), std::sin(angle) * std::sin(b), std::cos(angle));
      planet::Cell const c = planet::cellAt(lattice, direction * (lattice.baseRadius + 0.5));
      if (c.face != 4) {
        continue;
      }
      glm::dvec3 const p = planet::vertexPosition(lattice, c.face, c.i, c.j, c.k);
      glm::dvec3 const ei = planet::vertexPosition(lattice, c.face, c.i + 1, c.j, c.k) - p;
      glm::dvec3 const ej = planet::vertexPosition(lattice, c.face, c.i, c.j + 1, c.k) - p;
      double const shear = std::fabs(std::acos(glm::dot(ei, ej) / (glm::length(ei) * glm::length(ej))) * 57.29577951308232 - 90.0);
      worstShear = std::max(worstShear, shear);
      narrowest = std::min({narrowest, glm::length(ei) / centreWidth, glm::length(ej) / centreWidth});
      widest = std::max({widest, glm::length(ei) / centreWidth, glm::length(ej) / centreWidth});
    }
    INFO("at " << row.degrees << " degrees");
    CHECK(worstShear <= row.shear);
    CHECK(narrowest >= row.narrowest);
    CHECK(widest <= 1.0001);
  }
  // At the centre a cell is a metre: N is the multiple of 32 nearest, so within 8.6 mm in 10,007,543 m, and half a layer below the reference radius the arc is shorter by 7.8e-8.
  planet::Cell const centre = planet::cellAt(lattice, glm::dvec3(0.0, 0.0, lattice.baseRadius + 0.5));
  glm::dvec3 const p = planet::vertexPosition(lattice, centre.face, centre.i, centre.j, centre.k + 1); // the middle of the layer
  glm::dvec3 const ei = planet::vertexPosition(lattice, centre.face, centre.i + 1, centre.j, centre.k + 1) - p;
  glm::dvec3 const ej = planet::vertexPosition(lattice, centre.face, centre.i, centre.j + 1, centre.k + 1) - p;
  CHECK(glm::length(ei) == doctest::Approx(1.0).epsilon(2e-6));
  CHECK(glm::length(ej) == doctest::Approx(1.0).epsilon(2e-6));
  CHECK(std::fabs(glm::dot(ei, ej)) < 1e-6);
}

TEST_CASE("planet_lattice_a_cube_corner_has_cells_that_are_rhombi_of_sixty_and_a_hundred_and_twenty_degrees") {
  planet::Lattice const lattice = earth();
  std::int32_t const last = static_cast<std::int32_t>(lattice.cells) - 1;
  planet::Cell const corner{4, last, last, 0};
  glm::dvec3 const p = planet::vertexPosition(lattice, corner.face, corner.i, corner.j, corner.k);
  glm::dvec3 const ei = planet::vertexPosition(lattice, corner.face, corner.i + 1, corner.j, corner.k) - p;
  glm::dvec3 const ej = planet::vertexPosition(lattice, corner.face, corner.i, corner.j + 1, corner.k) - p;
  // The edges leave the cell's lower corner; the angle at the cube's corner vertex is the cell's far corner: (i + 1, j + 1).
  glm::dvec3 const q = planet::vertexPosition(lattice, corner.face, corner.i + 1, corner.j + 1, corner.k);
  glm::dvec3 const fromCorner1 = planet::vertexPosition(lattice, corner.face, corner.i, corner.j + 1, corner.k) - q;
  glm::dvec3 const fromCorner2 = planet::vertexPosition(lattice, corner.face, corner.i + 1, corner.j, corner.k) - q;
  double const angle = std::acos(glm::dot(fromCorner1, fromCorner2) / (glm::length(fromCorner1) * glm::length(fromCorner2))) * 57.29577951308232;
  CHECK(angle == doctest::Approx(120.0).epsilon(1e-4));
  (void)ei;
  (void)ej;
}

TEST_CASE("planet_lattice_a_cells_centre_is_in_the_cell_cellat_finds_and_a_point_is_in_a_cell_whose_centre_is_near") {
  math::Stream stream(35);
  for (int trial = 0; trial < 3; ++trial) {
    planet::Lattice lattice = earth();
    if (trial > 0) {
      lattice = planet::makeLattice(earthRadius, quaternionFor(stream));
    }
    for (int n = 0; n < 2000; ++n) {
      planet::Cell const c = randomCell(stream, lattice, 20000);
      CHECK(planet::cellAt(lattice, planet::cellCentre(lattice, c)) == c);
    }
    // A random point: the cell found has its centre within a cell's diagonal of the point, and layers are the point's own.
    for (int n = 0; n < 2000; ++n) {
      glm::dvec3 direction(stream.nextDouble() * 2.0 - 1.0, stream.nextDouble() * 2.0 - 1.0, stream.nextDouble() * 2.0 - 1.0);
      direction = glm::normalize(direction);
      double const radius = lattice.baseRadius + (stream.nextDouble() - 0.5) * 40000.0;
      glm::dvec3 const point = direction * radius;
      planet::Cell const c = planet::cellAt(lattice, point);
      REQUIRE(planet::isValid(lattice, c));
      CHECK(glm::length(planet::cellCentre(lattice, c) - point) < 1.8); // half a diagonal of a cell with its edges up to 1.41 times the shortest
      CHECK(static_cast<double>(c.k) <= radius - lattice.baseRadius);
      CHECK(static_cast<double>(c.k) + 1.0 > radius - lattice.baseRadius);
    }
  }
}

TEST_CASE("planet_lattice_cellat_refuses_nothing_and_clamps_what_is_not_a_point") {
  planet::Lattice const lattice = earth();
  double const nan = std::numeric_limits<double>::quiet_NaN();
  CHECK(planet::cellAt(lattice, glm::dvec3(0.0, 0.0, 0.0)) == planet::Cell{});
  CHECK(planet::cellAt(lattice, glm::dvec3(nan, 0.0, 1.0)) == planet::Cell{});
  CHECK(planet::cellAt(lattice, glm::dvec3(std::numeric_limits<double>::infinity(), 0.0, 1.0)) == planet::Cell{});
  // At the very centre of the planet, below the lattice's int32 layers, and far above.
  planet::Cell const deep = planet::cellAt(lattice, glm::dvec3(0.0, 0.0, 1e-3));
  CHECK(deep.k == -6371000); // floor(1e-3 - 6370999.5)
  planet::Cell const high = planet::cellAt(lattice, glm::dvec3(0.0, 0.0, 1e100));
  CHECK(high.k == std::numeric_limits<std::int32_t>::max());
  // A point on a face's far corner lands inside the face.
  planet::Cell const corner = planet::cellAt(lattice, glm::dvec3(1.0, 1.0, 1.0) * (lattice.baseRadius + 3.0));
  CHECK(planet::isValid(lattice, corner));
  // The indices clamp, they never go outside a face.
  math::Stream stream(36);
  for (int n = 0; n < 500; ++n) {
    glm::dvec3 const d = glm::normalize(glm::dvec3(stream.nextDouble() - 0.5, stream.nextDouble() - 0.5, stream.nextDouble() - 0.5));
    CHECK(planet::isValid(lattice, planet::cellAt(lattice, d * lattice.baseRadius)));
  }
}

TEST_CASE("planet_lattice_a_turned_lattice_is_the_unturned_one_turned_to_the_bit_and_the_identity_changes_no_bit") {
  math::Stream stream(37);
  planet::Lattice const plain = earth();
  for (int trial = 0; trial < 20; ++trial) {
    glm::dquat const q = quaternionFor(stream);
    planet::Lattice const turned = planet::makeLattice(earthRadius, q);
    for (int n = 0; n < 50; ++n) {
      planet::Cell const c = randomCell(stream, plain, 100);
      glm::dvec3 const expected = universe::rotate(turned.orientation, planet::vertexDirection(plain, c.face, c.i, c.j));
      CHECK(sameBits(planet::vertexDirection(turned, c.face, c.i, c.j), expected));
      glm::dvec3 const centre = universe::rotate(turned.orientation, planet::cellCentreDirection(plain, c));
      CHECK(sameBits(planet::cellCentreDirection(turned, c), centre));
    }
  }
  // The identity: the lattice's vertex is `faceDirection`'s own bits (no rotation applied, so no 0 * x added).
  for (int n = 0; n < 200; ++n) {
    planet::Cell const c = randomCell(stream, plain, 100);
    glm::dvec3 const expected = planet::faceDirection(c.face, planet::latticeCoordinate(2 * static_cast<std::int64_t>(c.i), plain.cells), planet::latticeCoordinate(2 * static_cast<std::int64_t>(c.j), plain.cells));
    CHECK(sameBits(planet::vertexDirection(plain, c.face, c.i, c.j), expected));
  }
  // The cube turned so that a chosen home is at a face's centre: the cell under the home is at the middle of the face, and the cells around it are cubes.
  glm::dvec3 const home = glm::normalize(glm::dvec3(-1818507.0, 2979864.0, 5331445.0));
  glm::dvec3 const from(0.0, 0.0, 1.0);
  glm::dvec3 const axis = glm::cross(from, home);
  double const angle = std::acos(glm::dot(from, home));
  glm::dquat const toHome = glm::angleAxis(angle, glm::normalize(axis));
  planet::Lattice const homeLattice = planet::makeLattice(earthRadius, toHome);
  planet::Cell const under = planet::cellAt(homeLattice, home * (earthRadius + 1665.0));
  CHECK(under.face == 4);
  CHECK(std::abs(under.i - static_cast<std::int32_t>(homeLattice.cells / 2)) < 8);
  CHECK(std::abs(under.j - static_cast<std::int32_t>(homeLattice.cells / 2)) < 8);
  CHECK(under.k == 1665 + 0); // layer 1665: the height above the reference radius, the layer's centre at its integer height
}

namespace {

std::uint64_t latticeHash(planet::Lattice const &lattice, planet::Cell const &cell) {
  math::Hasher64 hasher;
  glm::dvec3 const v = planet::vertexPosition(lattice, cell.face, cell.i, cell.j, cell.k);
  glm::dvec3 const c = planet::cellCentre(lattice, cell);
  for (double const x : {v.x, v.y, v.z, c.x, c.y, c.z}) {
    hasher.addFloat(x);
  }
  for (unsigned s = 0; s < 4; ++s) {
    planet::Cell const other = planet::neighbour(lattice.cells, cell, static_cast<planet::Side>(s));
    hasher.add(static_cast<std::uint64_t>(other.face));
    hasher.add(static_cast<std::uint64_t>(static_cast<std::uint32_t>(other.i)));
    hasher.add(static_cast<std::uint64_t>(static_cast<std::uint32_t>(other.j)));
  }
  planet::Cell const back = planet::cellAt(lattice, c);
  hasher.add(static_cast<std::uint64_t>(back.face));
  hasher.add(static_cast<std::uint64_t>(static_cast<std::uint32_t>(back.i)));
  hasher.add(static_cast<std::uint64_t>(static_cast<std::uint32_t>(back.j)));
  hasher.add(static_cast<std::uint64_t>(static_cast<std::uint32_t>(back.k)));
  return hasher.digest();
}

std::vector<planet::Cell> goldenCells(planet::Lattice const &lattice) {
  std::vector<planet::Cell> cells;
  std::int32_t const last = static_cast<std::int32_t>(lattice.cells) - 1;
  for (unsigned face = 0; face < planet::faceCount; ++face) {
    for (std::int32_t const i : {0, 1, 777777, last / 2, last - 1, last}) {
      for (std::int32_t const j : {0, 5, 4242424, last / 2, last}) {
        cells.push_back({static_cast<std::uint8_t>(face), i, j, static_cast<std::int32_t>((i + j) % 4000) - 2000});
      }
    }
  }
  return cells;
}

// The first values (2026-11-26): the unturned lattice, and the lattice turned by the quaternion of the test. A change needs a stated reason.
constexpr std::uint64_t goldenLatticeHash[2] = {0x7f7f640e70dc5793ull, 0xee4f9eb0a7939a1bull};

} // namespace

TEST_CASE("planet_lattice_the_vertices_neighbours_and_inverse_of_a_set_of_cells_are_pinned_at_any_number_of_workers") {
  glm::dquat const turn = glm::normalize(glm::dquat(0.9, 0.2, -0.3, 0.1));
  for (int variant = 0; variant < 2; ++variant) {
    planet::Lattice const lattice = variant == 0 ? earth() : planet::makeLattice(earthRadius, turn);
    std::vector<planet::Cell> const cells = goldenCells(lattice);
    auto const combine = [](std::vector<std::uint64_t> const &parts) {
      math::Hasher64 total;
      for (std::uint64_t const part : parts) {
        total.add(part);
      }
      return total.digest();
    };
    std::vector<std::uint64_t> reference(cells.size());
    for (std::size_t n = 0; n < cells.size(); ++n) {
      reference[n] = latticeHash(lattice, cells[n]);
    }
    std::uint64_t const expected = combine(reference);
    for (unsigned const workers : {0u, 1u, 4u, 16u}) {
      jobs::JobSystem pool(workers);
      std::vector<std::uint64_t> parts(cells.size());
      pool.parallelFor(cells.size(), 5, [&](std::size_t first, std::size_t last) noexcept {
        for (std::size_t n = first; n < last; ++n) {
          parts[n] = latticeHash(lattice, cells[n]);
        }
      });
      CHECK(combine(parts) == expected);
    }
    CHECK(expected == goldenLatticeHash[variant]);
  }
}

TEST_CASE("planet_lattice_the_home_turn_puts_a_direction_at_the_centre_of_face_0_and_is_the_shortest_turn") {
  planet::FaceAxes const axes = planet::faceAxes(0);
  glm::dvec3 centre(0.0);
  centre[static_cast<int>(axes.normalAxis)] = axes.normalSign > 0 ? 1.0 : -1.0;
  math::Stream random(7, 3);
  int checked = 0;
  for (int n = 0; n < 200; ++n) {
    glm::dvec3 home(random.nextDouble() * 2.0 - 1.0, random.nextDouble() * 2.0 - 1.0, random.nextDouble() * 2.0 - 1.0);
    if (n % 5 == 0) {
      home *= 6.4e6; // a position and not a direction: only its way counts
    }
    if (glm::length(home) < 0.05) {
      continue;
    }
    glm::dvec3 const direction = glm::normalize(home);
    glm::dquat const turn = planet::turnHomeToFaceCentre(home);
    CAPTURE(n);
    CHECK(std::abs(glm::length(turn) - 1.0) < 1e-15);
    glm::dvec3 const moved = universe::rotate(turn, centre);
    CHECK(glm::length(moved - direction) < 1e-14);
    // The shortest turn: its angle is that between the two directions, so no turn about the centre is added.
    double const angle = 2.0 * std::acos(std::min(1.0, std::abs(turn.w)));
    double const between = std::acos(std::max(-1.0, std::min(1.0, glm::dot(centre, direction))));
    CHECK(std::abs(angle - between) < 1e-7);
    // The cell under the direction is the middle of face 0.
    planet::Lattice const lattice = planet::makeLattice(earthRadius, turn);
    planet::Cell const cell = planet::cellAt(lattice, direction * earthRadius);
    CHECK(cell.face == 0);
    std::int32_t const middle = static_cast<std::int32_t>(lattice.cells / 2);
    CHECK(std::abs(cell.i - middle) <= 1);
    CHECK(std::abs(cell.j - middle) <= 1);
    ++checked;
  }
  CHECK(checked > 150);
  // The face's own axis is no turn, and the exact opposite one is a half turn about an axis that is not the face's.
  CHECK(planet::turnHomeToFaceCentre(centre) == glm::dquat(1.0, 0.0, 0.0, 0.0));
  glm::dquat const half = planet::turnHomeToFaceCentre(-centre);
  CHECK(std::abs(glm::length(half) - 1.0) < 1e-15);
  CHECK(glm::length(universe::rotate(half, centre) + centre) < 1e-15);
  // A direction that is not one is no turn.
  CHECK(planet::turnHomeToFaceCentre(glm::dvec3(0.0)) == glm::dquat(1.0, 0.0, 0.0, 0.0));
  CHECK(planet::turnHomeToFaceCentre(glm::dvec3(std::numeric_limits<double>::quiet_NaN(), 1.0, 0.0)) == glm::dquat(1.0, 0.0, 0.0, 0.0));
  CHECK(planet::turnHomeToFaceCentre(glm::dvec3(1.0, std::numeric_limits<double>::infinity(), 0.0)) == glm::dquat(1.0, 0.0, 0.0, 0.0));
  CHECK(planet::turnHomeToFaceCentre(glm::dvec3(1e200, 1e200, 0.0)) == glm::dquat(1.0, 0.0, 0.0, 0.0)); // the square overflows
  // A direction near the opposite one still turns (no loss of the cross product's direction at 1e-9).
  glm::dvec3 const nearly = glm::normalize(-centre + glm::dvec3(1e-7, 2e-7, 3e-7));
  glm::dquat const close = planet::turnHomeToFaceCentre(nearly);
  CHECK(std::abs(glm::length(close) - 1.0) < 1e-15);
  CHECK(glm::length(universe::rotate(close, centre) - nearly) < 1e-6);
}
