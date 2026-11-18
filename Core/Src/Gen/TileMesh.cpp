#include "Gen/TileMesh.hpp"

#include <algorithm>
#include <cmath>

#include "Assert/Assert.hpp"

namespace gen {

TileMeshData buildTileMesh(Generator const &generator, TileSamples const &samples) {
  std::uint32_t const side = samples.request.count;
  ENGINE_ASSERT(side >= 2 && samples.heights.size() == static_cast<std::size_t>(side) * side, "the samples are a whole tile");
  TileMeshData mesh;
  if (side < 2 || samples.heights.size() != static_cast<std::size_t>(side) * side) {
    return mesh;
  }
  mesh.side = side;
  std::size_t const total = static_cast<std::size_t>(side) * side;

  // The heights as they are shown, once, so that a normal reads its neighbours without clamping them again.
  std::vector<float> shown(total);
  for (std::size_t i = 0; i < total; ++i) {
    shown[i] = shownHeight(generator, samples.heights[i]);
  }

  auto const spacing = static_cast<float>(samples.request.spacing);
  auto const lowest = static_cast<float>(generator.surfaceLowest);
  auto const range = static_cast<float>(generator.surfaceHighest) - lowest;

  mesh.vertices.resize(total);
  mesh.boundsMin = glm::vec3(0.0f, 0.0f, shown[0]);
  mesh.boundsMax = mesh.boundsMin;
  for (std::uint32_t row = 0; row < side; ++row) {
    std::uint32_t const rowBefore = row == 0 ? 0 : row - 1;
    std::uint32_t const rowAfter = std::min(row + 1, side - 1);
    for (std::uint32_t column = 0; column < side; ++column) {
      std::uint32_t const columnBefore = column == 0 ? 0 : column - 1;
      std::uint32_t const columnAfter = std::min(column + 1, side - 1);
      std::size_t const at = static_cast<std::size_t>(row) * side + column;
      float const height = shown[at];

      float const slopeX =
          (shown[static_cast<std::size_t>(row) * side + columnAfter] - shown[static_cast<std::size_t>(row) * side + columnBefore]) /
          (static_cast<float>(columnAfter - columnBefore) * spacing);
      float const slopeY =
          (shown[static_cast<std::size_t>(rowAfter) * side + column] - shown[static_cast<std::size_t>(rowBefore) * side + column]) /
          (static_cast<float>(rowAfter - rowBefore) * spacing);
      float const length = std::sqrt(slopeX * slopeX + slopeY * slopeY + 1.0f);

      TileVertex &vertex = mesh.vertices[at];
      vertex.position[0] = static_cast<float>(column) * spacing;
      vertex.position[1] = static_cast<float>(row) * spacing;
      vertex.position[2] = height;
      vertex.normal[0] = -slopeX / length;
      vertex.normal[1] = -slopeY / length;
      vertex.normal[2] = 1.0f / length;
      vertex.texcoord[0] = range > 0.0f ? std::clamp((height - lowest) / range, 0.0f, 1.0f) : 0.0f;
      vertex.texcoord[1] = 0.5f;

      mesh.boundsMin = glm::min(mesh.boundsMin, glm::vec3(vertex.position[0], vertex.position[1], vertex.position[2]));
      mesh.boundsMax = glm::max(mesh.boundsMax, glm::vec3(vertex.position[0], vertex.position[1], vertex.position[2]));
    }
  }

  // Two triangles a cell, both counter-clockwise seen from +z: (00, 10, 11) and (00, 11, 01).
  mesh.indices.reserve(static_cast<std::size_t>(side - 1) * (side - 1) * 6);
  for (std::uint32_t row = 0; row + 1 < side; ++row) {
    for (std::uint32_t column = 0; column + 1 < side; ++column) {
      std::uint32_t const v00 = row * side + column;
      std::uint32_t const v10 = v00 + 1;
      std::uint32_t const v01 = v00 + side;
      std::uint32_t const v11 = v01 + 1;
      mesh.indices.insert(mesh.indices.end(), {v00, v10, v11, v00, v11, v01});
    }
  }
  return mesh;
}

} // namespace gen
