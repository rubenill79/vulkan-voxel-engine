#include "Engine/Frustum.hpp"

#include <algorithm>
#include <cmath>

Frustum::Frustum(glm::mat4 const &viewProjection) {
  // glm matrices are column-major, so row r of the matrix is (m[0][r], m[1][r], m[2][r], m[3][r]).
  auto row = [&viewProjection](int r) {
    return glm::vec4(viewProjection[0][r], viewProjection[1][r], viewProjection[2][r], viewProjection[3][r]);
  };
  glm::vec4 x = row(0), y = row(1), z = row(2), w = row(3);

  // A world-space point p is inside when clip = viewProjection * (p, 1) satisfies -w <= x <= w,
  // -w <= y <= w and 0 <= z <= w. Each inequality is one plane: its coefficients are the matrix rows
  // combined the same way, so that "a*px + b*py + c*pz + d >= 0" is that inequality.
  planes = {w + x,  // left:   x >= -w
            w - x,  // right:  x <=  w
            w + y,  // bottom: y >= -w
            w - y,  // top:    y <=  w
            z,      // near:   z >=  0
            w - z}; // far:    z <=  w

  for (glm::vec4 &plane : planes) {
    plane /= glm::length(glm::vec3(plane));
  }

  offset.fill(1.0f); // (the spare slots: no normal, and a distance that is never behind)
  for (std::size_t i = 0; i < planes.size(); ++i) {
    normalX[i] = planes[i].x;
    normalY[i] = planes[i].y;
    normalZ[i] = planes[i].z;
    offset[i] = planes[i].w;
  }
}

Frustum::Frustum(std::array<glm::vec4, 6> const &given) : planes(given) {
  offset.fill(1.0f);
  for (std::size_t i = 0; i < planes.size(); ++i) {
    normalX[i] = planes[i].x;
    normalY[i] = planes[i].y;
    normalZ[i] = planes[i].z;
    offset[i] = planes[i].w;
  }
}

Frustum Frustum::widened(float margin) const {
  std::array<glm::vec4, 6> moved = planes;
  for (glm::vec4 &plane : moved) {
    plane.w += margin;
  }
  return Frustum(moved);
}

bool Frustum::contains(Frustum const &other, float range) const {
  // The other's eye: where its left, right and bottom planes meet (the top one passes through it too). Its four edges run from there along the cross products of
  // the side planes' normals, pointing the way its near plane's normal does (forward); the pyramid they make, cut across at `range`, is what is asked about.
  std::array<glm::vec4, 6> const &p = other.planes;
  glm::vec3 const nl(p[0]), nr(p[1]), nb(p[2]), nt(p[3]), forward(p[4]);
  float const denominator = glm::dot(nl, glm::cross(nr, nb));
  if (std::abs(denominator) < 1e-6f) {
    return false;
  }
  glm::vec3 const eye = (-p[0].w * glm::cross(nr, nb) - p[1].w * glm::cross(nb, nl) - p[2].w * glm::cross(nl, nr)) / denominator;
  // How far forward the other's far plane is from its eye, if that is less than what matters.
  float depth = range;
  glm::vec3 const farNormal(p[5]);
  float const toFar = glm::dot(farNormal, eye) + p[5].w;
  if (glm::dot(farNormal, forward) < 0.0f && toFar > 0.0f) {
    depth = std::min(depth, toFar / -glm::dot(farNormal, forward));
  }
  std::array<glm::vec3, 5> points{eye};
  glm::vec3 const edges[4] = {glm::cross(nl, nb), glm::cross(nl, nt), glm::cross(nr, nb), glm::cross(nr, nt)};
  for (int i = 0; i < 4; ++i) {
    glm::vec3 direction = edges[i];
    float along = glm::dot(direction, forward);
    if (std::abs(along) < 1e-9f) {
      return false;
    }
    if (along < 0.0f) {
      direction = -direction;
      along = -along;
    }
    points[static_cast<std::size_t>(i) + 1] = eye + direction * (depth / along);
  }
  constexpr float TOLERANCE = 1e-3f;
  for (glm::vec4 const &plane : planes) {
    for (glm::vec3 const &point : points) {
      if (glm::dot(glm::vec3(plane), point) + plane.w < -TOLERANCE) {
        return false;
      }
    }
  }
  return true;
}
