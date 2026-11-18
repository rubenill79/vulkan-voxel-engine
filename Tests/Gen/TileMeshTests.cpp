// The triangles of a tile (Docs/adr/014-generation-graph.md, section E): positions, normals, the ramp's texcoord, the winding and the index count, on tiles made
// by hand (so that the slope is known) and on the tile of spike S3's terrain (so that the bytes are pinned).

#include <algorithm>
#include <bit>
#include <cstring>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "Assert/Assert.hpp"
#include "Gen/Generator.hpp"
#include "Gen/Tile.hpp"
#include "Gen/TileMesh.hpp"
#include "Math/Hash.hpp"
#include "Math/Random.hpp"
#include "Support/GenFixtures.hpp"

namespace {

int meshFailures = 0;
void countMeshFailure(assertion::Failure const &) { ++meshFailures; }

gen::Generator s3() {
  auto compiled = gen::compileGenerator(gen_test::s3Document(), gen_test::palette());
  REQUIRE_MESSAGE(compiled.has_value(), (compiled.has_value() ? std::string() : compiled.error().text()));
  return std::move(*compiled);
}

/** A tile whose heights are `f(column, row)`, as if the generator had made them. */
template <class F> gen::TileSamples handMade(std::uint32_t side, double spacing, F const &f) {
  gen::TileSamples samples;
  samples.request.count = side;
  samples.request.spacing = spacing;
  samples.request.originX = 12345.0;  // the origin is the sampler's business: the mesh is in the tile's own coordinates
  samples.request.originY = -678.0;
  samples.heights.resize(static_cast<std::size_t>(side) * side);
  for (std::uint32_t row = 0; row < side; ++row) {
    for (std::uint32_t column = 0; column < side; ++column) {
      samples.heights[static_cast<std::size_t>(row) * side + column] = f(column, row);
    }
  }
  return samples;
}

bool near(float a, float b, float tolerance) { return std::abs(a - b) <= tolerance; }

} // namespace

TEST_CASE("a_tile_mesh_has_a_vertex_for_each_sample_and_two_triangles_for_each_cell") {
  gen::Generator const generator = s3();
  for (std::uint32_t const side : {2u, 3u, 5u, 17u}) {
    CAPTURE(side);
    gen::TileSamples const samples = handMade(side, 4.0, [](std::uint32_t, std::uint32_t) { return 60.0f; });
    gen::TileMeshData const mesh = gen::buildTileMesh(generator, samples);
    CHECK(mesh.side == side);
    CHECK(mesh.vertices.size() == static_cast<std::size_t>(side) * side);
    CHECK(mesh.indices.size() == static_cast<std::size_t>(side - 1) * (side - 1) * 6);
    for (std::uint32_t const index : mesh.indices) {
      CHECK(index < mesh.vertices.size());
    }
  }
  // The size the ADR names: 65,536 vertices and 390,150 indices.
  gen::TileSamples const big = handMade(256, 4.0, [](std::uint32_t, std::uint32_t) { return 60.0f; });
  gen::TileMeshData const mesh = gen::buildTileMesh(generator, big);
  CHECK(mesh.vertices.size() == 65536);
  CHECK(mesh.indices.size() == 390150);
  CHECK(sizeof(gen::TileVertex) * mesh.vertices.size() == 2097152);
}

TEST_CASE("a_vertex_is_at_its_samples_place_in_the_tiles_own_coordinates_at_the_height_that_is_shown") {
  gen::Generator const generator = s3(); // surface 2 to 124, sea at 36
  gen::TileSamples const samples = handMade(6, 8.0, [](std::uint32_t column, std::uint32_t row) { return 40.0f + 2.0f * static_cast<float>(column) + 5.0f * static_cast<float>(row); });
  gen::TileMeshData const mesh = gen::buildTileMesh(generator, samples);
  for (std::uint32_t row = 0; row < 6; ++row) {
    for (std::uint32_t column = 0; column < 6; ++column) {
      gen::TileVertex const &vertex = mesh.vertices[static_cast<std::size_t>(row) * 6 + column];
      CHECK(vertex.position[0] == static_cast<float>(column) * 8.0f);
      CHECK(vertex.position[1] == static_cast<float>(row) * 8.0f);
      CHECK(vertex.position[2] == samples.at(column, row));
    }
  }
}

TEST_CASE("the_shown_height_is_what_the_mesh_holds_below_the_sea_above_the_world_and_where_there_is_no_number") {
  gen::Generator const generator = s3();
  float const nan = std::numeric_limits<float>::quiet_NaN();
  float const values[] = {10.0f, 36.0f, 80.0f, 124.0f, 500.0f, nan, -std::numeric_limits<float>::infinity(), std::numeric_limits<float>::infinity()};
  float const expected[] = {36.0f, 36.0f, 80.0f, 124.0f, 124.0f, 36.0f, 36.0f, 124.0f};
  gen::TileSamples const samples = handMade(2, 4.0, [&](std::uint32_t column, std::uint32_t row) { return values[row * 2 + column]; });
  // A 2 x 2 tile has four samples; the rest of the cases go in a second tile.
  gen::TileMeshData const first = gen::buildTileMesh(generator, samples);
  for (std::size_t i = 0; i < 4; ++i) {
    CHECK(first.vertices[i].position[2] == expected[i]);
  }
  gen::TileSamples const second = handMade(2, 4.0, [&](std::uint32_t column, std::uint32_t row) { return values[4 + row * 2 + column]; });
  gen::TileMeshData const mesh = gen::buildTileMesh(generator, second);
  for (std::size_t i = 0; i < 4; ++i) {
    CHECK(mesh.vertices[i].position[2] == expected[4 + i]);
    CHECK(std::isfinite(mesh.vertices[i].normal[0]));
    CHECK(std::isfinite(mesh.vertices[i].normal[1]));
    CHECK(std::isfinite(mesh.vertices[i].normal[2]));
  }
}

TEST_CASE("the_normal_of_a_plane_is_the_planes_everywhere_the_edges_included") {
  gen::Generator const generator = s3();
  // Rising 2 for each column and 3 for each row, 4 apart: the slope is 0.5 in x and 0.75 in y.
  gen::TileSamples const samples =
      handMade(7, 4.0, [](std::uint32_t column, std::uint32_t row) { return 40.0f + 2.0f * static_cast<float>(column) + 3.0f * static_cast<float>(row); });
  gen::TileMeshData const mesh = gen::buildTileMesh(generator, samples);
  float const length = std::sqrt(0.5f * 0.5f + 0.75f * 0.75f + 1.0f);
  for (gen::TileVertex const &vertex : mesh.vertices) {
    CHECK(near(vertex.normal[0], -0.5f / length, 1e-6f));
    CHECK(near(vertex.normal[1], -0.75f / length, 1e-6f));
    CHECK(near(vertex.normal[2], 1.0f / length, 1e-6f));
  }
}

TEST_CASE("a_normal_is_a_central_difference_inside_and_one_sided_at_the_border_and_the_spacing_scales_it") {
  gen::Generator const generator = s3();
  // h = 40 + c^2 along x only: central at column 2 is (9 - 1) / (2 * s), one-sided at 0 is (1 - 0) / s and at 5 is (25 - 16) / s.
  for (double const spacing : {1.0, 4.0, 16.0}) {
    CAPTURE(spacing);
    auto const s = static_cast<float>(spacing);
    gen::TileSamples const samples = handMade(6, spacing, [](std::uint32_t column, std::uint32_t) { return 40.0f + static_cast<float>(column * column); });
    gen::TileMeshData const mesh = gen::buildTileMesh(generator, samples);
    auto const normalAt = [&](std::uint32_t column, std::uint32_t row) -> gen::TileVertex const & { return mesh.vertices[static_cast<std::size_t>(row) * 6 + column]; };
    auto const slopeOf = [](gen::TileVertex const &v) { return -v.normal[0] / v.normal[2]; };
    CHECK(near(slopeOf(normalAt(2, 3)), 8.0f / (2.0f * s), 1e-5f));
    CHECK(near(slopeOf(normalAt(0, 3)), 1.0f / s, 1e-5f));
    CHECK(near(slopeOf(normalAt(5, 3)), 9.0f / s, 1e-5f));
    CHECK(near(normalAt(2, 3).normal[1], 0.0f, 0.0f));
  }
}

TEST_CASE("every_normal_is_a_unit_vector_that_points_up_on_a_rough_field") {
  gen::Generator const generator = s3();
  math::Stream stream(77, 1);
  gen::TileSamples const samples = handMade(33, 2.0, [&](std::uint32_t, std::uint32_t) { return 2.0f + 122.0f * stream.nextFloat(); });
  gen::TileMeshData const mesh = gen::buildTileMesh(generator, samples);
  for (gen::TileVertex const &vertex : mesh.vertices) {
    float const length = std::sqrt(vertex.normal[0] * vertex.normal[0] + vertex.normal[1] * vertex.normal[1] + vertex.normal[2] * vertex.normal[2]);
    CHECK(near(length, 1.0f, 1e-5f));
    CHECK(vertex.normal[2] > 0.0f);
  }
}

TEST_CASE("the_texcoord_is_the_height_between_the_lowest_and_the_highest_surface_and_the_middle_of_the_ramp_across") {
  gen::Generator generator = s3(); // 2 to 124
  gen::TileSamples const samples = handMade(2, 4.0, [](std::uint32_t column, std::uint32_t row) {
    float const heights[] = {20.0f, 63.0f, 124.0f, 36.0f}; // the first is lifted to the sea
    return heights[row * 2 + column];
  });
  gen::TileMeshData const mesh = gen::buildTileMesh(generator, samples);
  CHECK(near(mesh.vertices[0].texcoord[0], (36.0f - 2.0f) / 122.0f, 1e-6f));
  CHECK(near(mesh.vertices[1].texcoord[0], (63.0f - 2.0f) / 122.0f, 1e-6f));
  CHECK(mesh.vertices[2].texcoord[0] == 1.0f);
  CHECK(near(mesh.vertices[3].texcoord[0], (36.0f - 2.0f) / 122.0f, 1e-6f));
  for (gen::TileVertex const &vertex : mesh.vertices) {
    CHECK(vertex.texcoord[1] == 0.5f);
  }
  // Rules whose surface range has no width (a flat world) put the whole tile at the start of the ramp and divide by nothing.
  generator.surfaceHighest = generator.surfaceLowest;
  generator.hasSea = false;
  gen::TileMeshData const flat = gen::buildTileMesh(generator, handMade(3, 4.0, [](std::uint32_t, std::uint32_t) { return 2.0f; }));
  for (gen::TileVertex const &vertex : flat.vertices) {
    CHECK(vertex.texcoord[0] == 0.0f);
    CHECK(std::isfinite(vertex.position[2]));
  }
}

TEST_CASE("the_triangles_face_up_cover_every_cell_once_and_are_counter_clockwise_seen_from_above") {
  gen::Generator const generator = s3();
  math::Stream stream(5, 2);
  gen::TileSamples const samples = handMade(9, 4.0, [&](std::uint32_t, std::uint32_t) { return 40.0f + 40.0f * stream.nextFloat(); });
  gen::TileMeshData const mesh = gen::buildTileMesh(generator, samples);
  REQUIRE(mesh.indices.size() % 3 == 0);
  std::set<std::pair<std::uint32_t, std::uint32_t>> cells;
  double area = 0.0;
  for (std::size_t t = 0; t < mesh.indices.size(); t += 3) {
    gen::TileVertex const &a = mesh.vertices[mesh.indices[t]];
    gen::TileVertex const &b = mesh.vertices[mesh.indices[t + 1]];
    gen::TileVertex const &c = mesh.vertices[mesh.indices[t + 2]];
    // The signed area of the triangle's shadow on the ground: positive is counter-clockwise seen from +z.
    double const signedArea = 0.5 * (static_cast<double>(b.position[0] - a.position[0]) * static_cast<double>(c.position[1] - a.position[1]) -
                                     static_cast<double>(c.position[0] - a.position[0]) * static_cast<double>(b.position[1] - a.position[1]));
    CHECK(signedArea > 0.0);
    area += signedArea;
    // Which cell: the one the three corners are in.
    std::uint32_t const column = static_cast<std::uint32_t>(std::min({a.position[0], b.position[0], c.position[0]}) / 4.0f);
    std::uint32_t const row = static_cast<std::uint32_t>(std::min({a.position[1], b.position[1], c.position[1]}) / 4.0f);
    cells.insert({column, row});
  }
  CHECK(cells.size() == 64);                 // 8 x 8 cells, each reached
  CHECK(std::abs(area - 32.0 * 32.0) < 1e-6); // and together they are the tile's whole square, with no overlap and no gap
}

TEST_CASE("the_bounds_are_the_corner_and_the_highest_and_lowest_shown_height") {
  gen::Generator const generator = s3();
  gen::TileSamples const samples = handMade(5, 3.0, [](std::uint32_t column, std::uint32_t row) { return column == 3 && row == 1 ? 111.0f : (column == 0 && row == 4 ? 50.0f : 70.0f); });
  gen::TileMeshData const mesh = gen::buildTileMesh(generator, samples);
  CHECK(mesh.boundsMin == glm::vec3(0.0f, 0.0f, 50.0f));
  CHECK(mesh.boundsMax == glm::vec3(12.0f, 12.0f, 111.0f));
  // A tile entirely under the sea is flat at the sea.
  gen::TileMeshData const sea = gen::buildTileMesh(generator, handMade(3, 3.0, [](std::uint32_t, std::uint32_t) { return 0.0f; }));
  CHECK(sea.boundsMin.z == 36.0f);
  CHECK(sea.boundsMax.z == 36.0f);
}

TEST_CASE("a_mesh_of_samples_that_are_not_a_whole_tile_is_a_failed_assert_and_an_empty_mesh") {
  meshFailures = 0;
  assertion::ScopedHandler const handler{&countMeshFailure};
  gen::Generator const generator = s3();
  gen::TileSamples samples = handMade(4, 4.0, [](std::uint32_t, std::uint32_t) { return 60.0f; });
  samples.heights.pop_back();
  gen::TileMeshData const mesh = gen::buildTileMesh(generator, samples);
  CHECK(mesh.vertices.empty());
  CHECK(mesh.indices.empty());
  CHECK(mesh.side == 0);
  gen::TileSamples tiny = handMade(2, 4.0, [](std::uint32_t, std::uint32_t) { return 60.0f; });
  tiny.request.count = 1;
  tiny.heights.resize(1);
  CHECK(gen::buildTileMesh(generator, tiny).vertices.empty());
#ifndef NDEBUG
  CHECK(meshFailures == 2); // ENGINE_ASSERT is a debug build's
#endif
}

TEST_CASE("the_mesh_of_spike_s3s_terrain_is_the_pinned_bytes_and_does_not_depend_on_the_pieces_it_was_sampled_in") {
  gen::Generator const generator = s3();
  gen::TileRequest request;
  request.originX = -512.0;
  request.originY = -512.0;
  request.spacing = 4.0;
  request.count = 64;
  request.seed = 1337;
  gen::TileSamples const samples = gen::sampleTile(generator, request);
  gen::TileMeshData const mesh = gen::buildTileMesh(generator, samples);
  math::Hasher64 hasher;
  for (gen::TileVertex const &vertex : mesh.vertices) {
    for (float const value : vertex.position) hasher.addFloat(value);
    for (float const value : vertex.normal) hasher.addFloat(value);
    for (float const value : vertex.texcoord) hasher.addFloat(value);
  }
  for (std::uint32_t const index : mesh.indices) {
    hasher.add(index);
  }
  // First pin (2026-11-17): the mesh of 64 x 64 samples of the s3 document at seed 1337, vertices then indices. A change needs a stated reason.
  constexpr std::uint64_t pinned = 0x8caddc229145233cull;
  CHECK(hasher.digest() == pinned);
  // Sampled in pieces of 3 rows, backwards, it is the same mesh.
  gen::TileSamples pieced;
  pieced.request = request;
  pieced.heights.resize(samples.heights.size());
  std::size_t last = request.count;
  while (last > 0) {
    std::size_t const first = last > 3 ? last - 3 : 0;
    gen::sampleTileRows(generator, request, first, last, std::span<float>(pieced.heights).subspan(first * request.count, (last - first) * request.count));
    last = first;
  }
  gen::TileMeshData const again = gen::buildTileMesh(generator, pieced);
  REQUIRE(again.vertices.size() == mesh.vertices.size());
  CHECK(std::memcmp(again.vertices.data(), mesh.vertices.data(), mesh.vertices.size() * sizeof(gen::TileVertex)) == 0);
  CHECK(again.indices == mesh.indices);
}
