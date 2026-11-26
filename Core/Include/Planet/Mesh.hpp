#pragma once

#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

#include "Gen/TileMesh.hpp"
#include "Planet/Planet.hpp"
#include "Planet/Sampler.hpp"

/**
 * @file
 * The triangles of a planet's tile (Docs/adr/015-far-terrain-on-a-sphere.md, sections C and D), in the vertex the engine's models have (32 bytes: position, normal,
 * texcoord). Pure: bytes and numbers, no graphics. It runs on a job and depends only on the samples, so it is the same at any number of workers.
 *
 * **Coordinates**: positions are **relative to the tile's centre, in the body frame's axes**, in `float`, so a tile's numbers are as large as the tile and the object that
 * holds the mesh is placed by translation alone (`TileMeshData::centre`, in `double`, the point of the tile's middle sample). **Normals** come from the sphere's own geometry:
 * the cross product of the central differences of the 3D positions of the four neighbours, made in `double`, which is why the samples carry an apron; two tiles that share a vertex
 * give it the same normal to the bit. **Colour**: no vertex colour exists; the texcoord's `u` is the shown height's place in the planet's range and `v` is 0.5, a lookup into a ramp image.
 * **With edits** (ADR 018, section E) `v` is `0.5 + mark / 3`, where the mark is the built-up fraction less the dug-out one of the voxels under the sample, from -1 to 1: on a picture of three rows
 * (the dug ground's colours, the ordinary ones and the built ground's: the texel centres of a 3-row picture are at 1/6, 1/2 and 5/6) it blends from one to the other, and with no edit it is
 * 0.5 exactly, the same bits as before.
 * **Winding**: counter-clockwise seen from outside on every face of the cube.
 *
 * **Skirts**: a strip hangs from every border vertex of every tile towards the planet's centre by `skirtDrop` (`Bounds.hpp`), with the normal of the border vertex it hangs
 * from, 2 `cells` triangles on each of the four borders. It hides the crack between a tile and a neighbour of another level (a T-junction), the hairline between two tiles of
 * one level (each holds its vertices relative to its own centre, so a shared point is two roundings), and the seam between faces.
 */
namespace planet {

struct TileMeshData {
  /** The grid's `(cells + 1)^2` vertices, row by row (`b * (cells + 1) + a`), then the skirt's: four borders of `cells + 1` each (a = 0, a = cells, b = 0, b = cells; along the other axis). */
  std::vector<gen::TileVertex> vertices;
  /** The grid's `6 cells^2` indices, then the skirt's `24 cells`: two triangles for each of the `4 cells` border segments, `8 cells` triangles (512 at 64 cells). */
  std::vector<std::uint32_t> indices;
  /** Where the tile is, in the body frame's axes, in metres from the planet's centre: the middle sample at its shown height. */
  glm::dvec3 centre{0.0};
  /** The vertices' range relative to `centre`, the skirt's included. */
  glm::vec3 boundsMin{0.0f};
  glm::vec3 boundsMax{0.0f};
  /** `cells + 1`, and how many indices belong to the grid itself (the rest are the skirt's). */
  std::uint32_t gridSide = 0;
  std::uint32_t gridIndexCount = 0;
};

/**
 * @brief The mesh of `samples` (a whole tile of `shape`: `ENGINE_ASSERT`). `edits`, when given, is the tile's (`splatSummary`) and only its marks are read here: the samples already hold the
 * change of height (`applyTileEdits`).
 */
TileMeshData buildTileMesh(Shape const &shape, TileSamples const &samples, TileEdits const *edits = nullptr);

} // namespace planet
