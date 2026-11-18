#pragma once

#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

#include "Gen/Generator.hpp"
#include "Gen/Tile.hpp"

/**
 * @file
 * The triangles of a tile (Docs/adr/014-generation-graph.md, section E): the height field of `Gen/Tile.hpp` as a grid mesh, in the vertex the engine's models
 * have (32 bytes: position, normal, texcoord), so that the scene pass draws it like any other mesh. Pure: bytes and numbers, no graphics. It runs on a job (a
 * tile's `finish`), and its result depends only on the samples, so it is the same at any number of workers.
 *
 * **Coordinates**: the tile's own, in the generator's units. A vertex is at (`column * spacing`, `row * spacing`, the shown height): x along a row, y up the
 * rows, z up. The sample 0, 0 is the origin, so the object that holds the mesh is placed by that corner and the numbers stay small whatever the tile's place in
 * the world. **Winding**: counter-clockwise seen from +z (the engine's front face), so a camera above the tile sees it and one below does not.
 * **Colour**: no vertex colour exists; the texcoord's `u` is where the height lies between the lowest and the highest surface the rules allow (0 to 1) and
 * `v` is 0.5, a lookup into a ramp image that is an asset.
 */
namespace gen {

/** @brief One vertex as the scene's shader pulls it: the layout of `models::ModelVertex`, which `Render` holds the same size to. */
struct TileVertex {
  float position[3];
  float normal[3];
  float texcoord[2];
};
static_assert(sizeof(TileVertex) == 32);

struct TileMeshData {
  /** `count * count` vertices, row by row, as `TileSamples::heights` is. */
  std::vector<TileVertex> vertices;
  /** Two triangles for each cell: `6 * (count - 1)^2` indices. */
  std::vector<std::uint32_t> indices;
  glm::vec3 boundsMin{0.0f};
  glm::vec3 boundsMax{0.0f};
  /** The samples along a side. */
  std::uint32_t side = 0;
};

/**
 * @brief The mesh of `samples`: positions from `shownHeight`, a normal from central differences of the shown heights (one-sided at the edges, so the border has
 * the slope that is there), and the texcoord of the ramp. The samples must be a whole tile (`ENGINE_ASSERT`).
 */
TileMeshData buildTileMesh(Generator const &generator, TileSamples const &samples);

} // namespace gen
