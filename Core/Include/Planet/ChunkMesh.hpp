#pragma once

#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

#include "Gen/TileMesh.hpp"
#include "Planet/Voxels.hpp"

/**
 * @file
 * The triangles of a voxel chunk (Docs/adr/016-voxels-on-a-sphere.md, section F): **a face for every solid cell that faces air or water and for every water cell that faces air, no merging**
 * (the real, greedy mesher of phase 5 is a port of its own), in the vertex the engine's models have (32 bytes: position, normal, texcoord). Pure: bytes and numbers, no graphics; it runs on
 * a job and depends only on the chunk's blocks, so it is the same at any number of workers.
 *
 * **Coordinates**: a vertex of the lattice `(i, j, k)` is `(baseRadius + k) * vertexDirection(i, j)` in `double`, made from integers, **relative to the chunk's origin** (`chunkOrigin`) and cast to `float`:
 * two chunks that share a corner compute it from the same integers and differ by the `float`'s spacing at 32 m, 2e-6 m. **Normals** are the quad's own: the cross product of its diagonals in `double`.
 * **Colour**: no vertex colour exists; the texcoord's `u` is the **same height ramp as the far tiles** (`rampPosition(shownHeight(k))`, the height of the cell's layer above the sea) and `v` is 0.5.
 * **Winding**: counter-clockwise seen from outside on every face of every cell (`(i, j, k)` is right-handed on the lattice, so the six faces of a cell are the same six everywhere).
 */
namespace planet {

struct ChunkMeshData {
  /** Four vertices for each face, in the order of the quad's corners. */
  std::vector<gen::TileVertex> vertices;
  /** Six indices for each face: two triangles `(0, 1, 2)` and `(0, 2, 3)` of the quad. */
  std::vector<std::uint32_t> indices;
  /** Where the chunk is, in the body frame's axes, in metres from the planet's centre: its lowest corner. The vertices are relative to it. */
  glm::dvec3 origin{0.0};
  /** The vertices' range relative to `origin`. */
  glm::vec3 boundsMin{0.0f};
  glm::vec3 boundsMax{0.0f};
  /** The faces made (`vertices.size() / 4`). */
  std::uint32_t faces = 0;
};

/** @brief The mesh of a chunk's blocks. A chunk that is `Empty` or `Solid` has no faces. */
ChunkMeshData buildChunkMesh(VoxelWorld const &world, ChunkBlocks const &chunk);

} // namespace planet
