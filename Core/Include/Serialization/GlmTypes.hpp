#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "Serialization/Type.hpp"

/**
 * @brief glm's vectors and quaternions as described types: a fixed array of their components, in memory order.
 *
 * In text a `vec3` is `[x, y, z]` and a `quat` is `[x, y, z, w]` (the order glm keeps them in). Include this header
 * where a described struct has one of these as a field.
 */
namespace serialization {

namespace detail {

template <class Vector, class Scalar, std::size_t N> constexpr TypeDesc glmVectorDesc() {
  static_assert(sizeof(Vector) == N * sizeof(Scalar), "the vector has padding, so it is not a plain array");
  TypeDesc desc;
  desc.kind = Kind::FixedArray;
  desc.size = static_cast<std::uint32_t>(sizeof(Vector));
  desc.count = static_cast<std::uint32_t>(N);
  desc.element = &typeOf<Scalar>;
  return desc;
}

} // namespace detail

template <> struct Leaf<glm::vec2> {
  static constexpr TypeDesc value = detail::glmVectorDesc<glm::vec2, float, 2>();
};
template <> struct Leaf<glm::vec3> {
  static constexpr TypeDesc value = detail::glmVectorDesc<glm::vec3, float, 3>();
};
template <> struct Leaf<glm::vec4> {
  static constexpr TypeDesc value = detail::glmVectorDesc<glm::vec4, float, 4>();
};
template <> struct Leaf<glm::dvec2> {
  static constexpr TypeDesc value = detail::glmVectorDesc<glm::dvec2, double, 2>();
};
template <> struct Leaf<glm::dvec3> {
  static constexpr TypeDesc value = detail::glmVectorDesc<glm::dvec3, double, 3>();
};
template <> struct Leaf<glm::dvec4> {
  static constexpr TypeDesc value = detail::glmVectorDesc<glm::dvec4, double, 4>();
};
template <> struct Leaf<glm::ivec2> {
  static constexpr TypeDesc value = detail::glmVectorDesc<glm::ivec2, std::int32_t, 2>();
};
template <> struct Leaf<glm::ivec3> {
  static constexpr TypeDesc value = detail::glmVectorDesc<glm::ivec3, std::int32_t, 3>();
};
template <> struct Leaf<glm::ivec4> {
  static constexpr TypeDesc value = detail::glmVectorDesc<glm::ivec4, std::int32_t, 4>();
};
template <> struct Leaf<glm::quat> {
  static constexpr TypeDesc value = detail::glmVectorDesc<glm::quat, float, 4>();
};
template <> struct Leaf<glm::dquat> {
  static constexpr TypeDesc value = detail::glmVectorDesc<glm::dquat, double, 4>();
};

} // namespace serialization
