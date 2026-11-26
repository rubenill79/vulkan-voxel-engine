#include "Planet/ChunkMesh.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

#include "Assert/Assert.hpp"

namespace planet {

namespace {

/** One face of a cell: the neighbour it faces, and the quad's four corners (0 or 1 along `i`, `j`, `k`) counter-clockwise from outside. */
struct FaceShape {
  int di;
  int dj;
  int dk;
  int corner[4][3];
};

// `e_i = e_j x e_k`, `e_j = e_k x e_i`, `e_k = e_i x e_j`: the lattice is right-handed, so each quad's `(v1 - v0) x (v2 - v0)` is the face's outward axis.
constexpr FaceShape faceShapes[6] = {
    {+1, 0, 0, {{1, 0, 0}, {1, 1, 0}, {1, 1, 1}, {1, 0, 1}}}, {-1, 0, 0, {{0, 0, 0}, {0, 0, 1}, {0, 1, 1}, {0, 1, 0}}}, {0, +1, 0, {{0, 1, 0}, {0, 1, 1}, {1, 1, 1}, {1, 1, 0}}},
    {0, -1, 0, {{0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 1}}}, {0, 0, +1, {{0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}}}, {0, 0, -1, {{0, 0, 0}, {0, 1, 0}, {1, 1, 0}, {1, 0, 0}}},
};

} // namespace

ChunkMeshData buildChunkMesh(VoxelWorld const &world, ChunkBlocks const &chunk) {
  ChunkMeshData mesh;
  Lattice const &lattice = world.lattice;
  mesh.origin = chunkOrigin(lattice, chunk.key);
  if (chunk.kind != ChunkKind::Mixed) {
    return mesh;
  }
  ENGINE_ASSERT(chunk.blocks.size() == paddedCount, "a mixed chunk holds its padded blocks");
  if (chunk.blocks.size() != paddedCount) {
    return mesh;
  }

  // The directions of the chunk's (32 + 1)^2 lattice columns, made once: a vertex is a direction scaled by its layer's radius.
  constexpr std::int64_t size = chunkCells;
  constexpr std::int64_t side = size + 1;
  std::array<glm::dvec3, static_cast<std::size_t>(side * side)> directions{};
  std::int64_t const firstI = static_cast<std::int64_t>(chunk.key.ci) * size;
  std::int64_t const firstJ = static_cast<std::int64_t>(chunk.key.cj) * size;
  for (std::int64_t b = 0; b < side; ++b) {
    for (std::int64_t a = 0; a < side; ++a) {
      directions[static_cast<std::size_t>(b * side + a)] = vertexDirection(lattice, chunk.key.face, firstI + a, firstJ + b);
    }
  }
  std::int64_t const firstK = static_cast<std::int64_t>(chunk.key.ck) * size;
  auto const vertexAt = [&](int a, int b, int c) {
    return (lattice.baseRadius + static_cast<double>(firstK + c)) * directions[static_cast<std::size_t>(b * side + a)] - mesh.origin;
  };

  glm::vec3 lowest(std::numeric_limits<float>::max());
  glm::vec3 highest(std::numeric_limits<float>::lowest());
  for (std::uint32_t z = 0; z < chunkCells; ++z) {
    for (std::uint32_t y = 0; y < chunkCells; ++y) {
      for (std::uint32_t x = 0; x < chunkCells; ++x) {
        Block const block = chunk.at(x + 1, y + 1, z + 1);
        if (block == blocks::air) {
          continue;
        }
        float const u = rampPosition(world.shape, shownHeight(world.shape, static_cast<float>(static_cast<std::int64_t>(chunk.key.ck) * size + z)));
        for (FaceShape const &face : faceShapes) {
          Block const other = chunk.at(static_cast<std::uint32_t>(static_cast<int>(x + 1) + face.di), static_cast<std::uint32_t>(static_cast<int>(y + 1) + face.dj),
                                       static_cast<std::uint32_t>(static_cast<int>(z + 1) + face.dk));
          bool const exposed = isSolid(block) ? !isSolid(other) : other == blocks::air;
          if (!exposed) {
            continue;
          }
          glm::dvec3 p[4];
          for (int c = 0; c < 4; ++c) {
            p[c] = vertexAt(static_cast<int>(x) + face.corner[c][0], static_cast<int>(y) + face.corner[c][1], static_cast<int>(z) + face.corner[c][2]);
          }
          glm::dvec3 const normal = glm::normalize(glm::cross(p[2] - p[0], p[3] - p[1]));
          auto const base = static_cast<std::uint32_t>(mesh.vertices.size());
          for (int c = 0; c < 4; ++c) {
            gen::TileVertex vertex{};
            vertex.position[0] = static_cast<float>(p[c].x);
            vertex.position[1] = static_cast<float>(p[c].y);
            vertex.position[2] = static_cast<float>(p[c].z);
            vertex.normal[0] = static_cast<float>(normal.x);
            vertex.normal[1] = static_cast<float>(normal.y);
            vertex.normal[2] = static_cast<float>(normal.z);
            vertex.texcoord[0] = u;
            vertex.texcoord[1] = 0.5f;
            for (int axis = 0; axis < 3; ++axis) {
              lowest[axis] = std::min(lowest[axis], vertex.position[axis]);
              highest[axis] = std::max(highest[axis], vertex.position[axis]);
            }
            mesh.vertices.push_back(vertex);
          }
          mesh.indices.insert(mesh.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
          ++mesh.faces;
        }
      }
    }
  }
  if (mesh.faces > 0) {
    mesh.boundsMin = lowest;
    mesh.boundsMax = highest;
  }
  return mesh;
}

} // namespace planet
