#include "Planet/Mesh.hpp"

#include <algorithm>
#include <cmath>

#include "Assert/Assert.hpp"
#include "Planet/Bounds.hpp"

namespace planet {

namespace {

glm::dvec3 cross(glm::dvec3 const &a, glm::dvec3 const &b) { return glm::dvec3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }

} // namespace

TileMeshData buildTileMesh(Shape const &shape, TileSamples const &samples, TileEdits const *edits) {
  std::uint32_t const cells = shape.cells;
  std::uint32_t const side = cells + 3;
  ENGINE_ASSERT(samples.cells == cells && samples.side == side && samples.heights.size() == static_cast<std::size_t>(side) * side, "the samples are a whole tile of this shape");
  TileMeshData mesh;
  if (samples.cells != cells || samples.side != side || samples.heights.size() != static_cast<std::size_t>(side) * side) {
    return mesh;
  }
  TileKey const key = samples.key;
  bool const marked = edits != nullptr && edits->mark.size() == samples.heights.size();
  ENGINE_ASSERT(edits == nullptr || marked, "the edits are for the tile's grid");

  // The position of every sample, apron included, in double: `(radius + shown height) * direction`. The directions are the sampler's own (a tangent for each column and
  // each row, then the cube's point, normalised in the fixed order), so a sample's position is the same wherever it is made.
  std::vector<double> columnTangent(side);
  std::vector<double> rowTangent(side);
  for (std::uint32_t n = 0; n < side; ++n) {
    auto const sample = static_cast<std::int32_t>(n) - 1;
    columnTangent[n] = tangentCoordinate(faceCoordinate(key.i, sample, key.level, cells));
    rowTangent[n] = tangentCoordinate(faceCoordinate(key.j, sample, key.level, cells));
  }
  std::vector<glm::dvec3> directions(static_cast<std::size_t>(side) * side);
  std::vector<glm::dvec3> positions(static_cast<std::size_t>(side) * side);
  std::vector<float> shown(static_cast<std::size_t>(side) * side);
  for (std::uint32_t row = 0; row < side; ++row) {
    for (std::uint32_t column = 0; column < side; ++column) {
      std::size_t const at = static_cast<std::size_t>(row) * side + column;
      glm::dvec3 const direction = normalizedDirection(cubePoint(key.face, columnTangent[column], rowTangent[row]));
      shown[at] = shownHeight(shape, samples.heights[at]);
      double const length = shape.radius + static_cast<double>(shown[at]);
      directions[at] = direction;
      positions[at] = glm::dvec3(direction.x * length, direction.y * length, direction.z * length);
    }
  }
  auto const index = [side](std::uint32_t a, std::uint32_t b) { return static_cast<std::size_t>(b + 1) * side + (a + 1); };

  std::uint32_t const middle = cells / 2;
  mesh.centre = positions[index(middle, middle)];
  std::uint32_t const gridSide = cells + 1;
  mesh.gridSide = gridSide;
  double const drop = skirtDrop(shape, key);

  std::size_t const gridCount = static_cast<std::size_t>(gridSide) * gridSide;
  mesh.vertices.resize(gridCount + 4 * static_cast<std::size_t>(gridSide));
  bool first = true;
  auto const include = [&mesh, &first](gen::TileVertex const &vertex) {
    glm::vec3 const p(vertex.position[0], vertex.position[1], vertex.position[2]);
    if (first) {
      mesh.boundsMin = p;
      mesh.boundsMax = p;
      first = false;
    } else {
      mesh.boundsMin = glm::min(mesh.boundsMin, p);
      mesh.boundsMax = glm::max(mesh.boundsMax, p);
    }
  };
  auto const fill = [&](gen::TileVertex &vertex, glm::dvec3 const &relative, glm::dvec3 const &normal, float ramp, float mark) {
    vertex.position[0] = static_cast<float>(relative.x);
    vertex.position[1] = static_cast<float>(relative.y);
    vertex.position[2] = static_cast<float>(relative.z);
    vertex.normal[0] = static_cast<float>(normal.x);
    vertex.normal[1] = static_cast<float>(normal.y);
    vertex.normal[2] = static_cast<float>(normal.z);
    vertex.texcoord[0] = ramp;
    vertex.texcoord[1] = mark == 0.0f ? 0.5f : 0.5f + mark / 3.0f;
  };
  auto const markAt = [&](std::uint32_t a, std::uint32_t b) { return marked ? edits->mark[static_cast<std::size_t>(b + 1) * side + (a + 1)] : 0.0f; };

  // The normal of every grid vertex, once: the skirt vertices hanging from the border borrow it.
  std::vector<glm::dvec3> normals(gridCount);
  for (std::uint32_t b = 0; b < gridSide; ++b) {
    for (std::uint32_t a = 0; a < gridSide; ++a) {
      std::size_t const at = static_cast<std::size_t>(b) * gridSide + a;
      glm::dvec3 const alongS = positions[index(a + 1, b)] - positions[index(a - 1, b)];
      glm::dvec3 const alongT = positions[index(a, b + 1)] - positions[index(a, b - 1)];
      glm::dvec3 const c = cross(alongS, alongT);
      double const length = std::sqrt(c.x * c.x + c.y * c.y + c.z * c.z);
      normals[at] = glm::dvec3(c.x / length, c.y / length, c.z / length);
      glm::dvec3 const relative = positions[index(a, b)] - mesh.centre;
      fill(mesh.vertices[at], relative, normals[at], rampPosition(shape, shown[index(a, b)]), markAt(a, b));
      include(mesh.vertices[at]);
    }
  }

  // The skirt: four borders, each a copy of the border's vertices let down along the direction to the planet's centre.
  auto const skirtVertex = [&](std::size_t slot, std::uint32_t a, std::uint32_t b) {
    std::size_t const at = static_cast<std::size_t>(b) * gridSide + a;
    glm::dvec3 const &direction = directions[index(a, b)];
    glm::dvec3 const relative = positions[index(a, b)] - mesh.centre;
    glm::dvec3 const lowered(relative.x - drop * direction.x, relative.y - drop * direction.y, relative.z - drop * direction.z);
    fill(mesh.vertices[slot], lowered, normals[at], rampPosition(shape, shown[index(a, b)]), markAt(a, b));
    include(mesh.vertices[slot]);
  };
  for (std::uint32_t k = 0; k < gridSide; ++k) {
    skirtVertex(gridCount + 0 * gridSide + k, 0, k);
    skirtVertex(gridCount + 1 * gridSide + k, cells, k);
    skirtVertex(gridCount + 2 * gridSide + k, k, 0);
    skirtVertex(gridCount + 3 * gridSide + k, k, cells);
  }

  // Two triangles a cell, both counter-clockwise seen from outside: (00, 10, 01) and (10, 11, 01).
  mesh.indices.reserve(static_cast<std::size_t>(cells) * cells * 6 + static_cast<std::size_t>(cells) * 24);
  for (std::uint32_t b = 0; b < cells; ++b) {
    for (std::uint32_t a = 0; a < cells; ++a) {
      std::uint32_t const v00 = b * gridSide + a;
      std::uint32_t const v10 = v00 + 1;
      std::uint32_t const v01 = v00 + gridSide;
      std::uint32_t const v11 = v01 + 1;
      mesh.indices.insert(mesh.indices.end(), {v00, v10, v01, v10, v11, v01});
    }
  }
  mesh.gridIndexCount = static_cast<std::uint32_t>(mesh.indices.size());

  // The strips. Each border segment `k` to `k + 1` has its top vertices in the grid and its bottom ones in the skirt; the winding is the one that faces away from the tile
  // (the border at a = 0 and the one at b = cells run one way, the other two the other: the right-hand rule on s x t = outwards).
  auto const border = [&](std::uint32_t which, std::uint32_t k, std::uint32_t &top, std::uint32_t &bottom) {
    bottom = static_cast<std::uint32_t>(gridCount + static_cast<std::size_t>(which) * gridSide + k);
    switch (which) {
    case 0:
      top = k * gridSide + 0;
      break;
    case 1:
      top = k * gridSide + cells;
      break;
    case 2:
      top = 0 * gridSide + k;
      break;
    default:
      top = cells * gridSide + k;
      break;
    }
  };
  for (std::uint32_t which = 0; which < 4; ++which) {
    bool const facesAlongSecondAxis = which == 0 || which == 3;
    for (std::uint32_t k = 0; k < cells; ++k) {
      std::uint32_t t0 = 0;
      std::uint32_t b0 = 0;
      std::uint32_t t1 = 0;
      std::uint32_t b1 = 0;
      border(which, k, t0, b0);
      border(which, k + 1, t1, b1);
      if (facesAlongSecondAxis) {
        mesh.indices.insert(mesh.indices.end(), {t0, t1, b0, t1, b1, b0});
      } else {
        mesh.indices.insert(mesh.indices.end(), {t0, b0, t1, t1, b0, b1});
      }
    }
  }
  return mesh;
}

} // namespace planet
