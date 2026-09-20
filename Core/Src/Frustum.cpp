#include "Engine/Frustum.hpp"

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
}

bool Frustum::intersectsBox(glm::vec3 const &min, glm::vec3 const &max) const {
  for (glm::vec4 const &plane : planes) {
    // The box corner furthest along the plane's normal. If even that corner is behind the plane, the
    // whole box is.
    glm::vec3 corner(plane.x >= 0.0f ? max.x : min.x, plane.y >= 0.0f ? max.y : min.y,
                     plane.z >= 0.0f ? max.z : min.z);
    if (glm::dot(glm::vec3(plane), corner) + plane.w < 0.0f) {
      return false;
    }
  }
  return true;
}
