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

  offset.fill(1.0f); // (the spare slots: no normal, and a distance that is never behind)
  for (std::size_t i = 0; i < planes.size(); ++i) {
    normalX[i] = planes[i].x;
    normalY[i] = planes[i].y;
    normalZ[i] = planes[i].z;
    offset[i] = planes[i].w;
  }
}
