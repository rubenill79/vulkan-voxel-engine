#include "Rings/RingTypes.hpp"

#include <algorithm>
#include <cmath>

#include <glm/gtc/quaternion.hpp>

#include "Scene/ScenePass.hpp"

namespace rings {

static_assert(colourFormat == scene::hdrFormat, "the pass reads and writes the scene's HDR image");

RingConstants makeRingConstants(RingFrame const &frame) {
  RingConstants constants{};
  glm::dquat const turn = glm::normalize(frame.frameToRoot * glm::normalize(frame.camera.orientation));
  glm::dmat3 const axes = glm::mat3_cast(turn);
  double const tanHalf = std::tan(static_cast<double>(frame.camera.verticalFov) * 0.5);
  constants.rayX = glm::vec4(glm::vec3(axes[0] * (tanHalf * static_cast<double>(frame.aspect))), frame.camera.nearPlane);
  // Vulkan's clip space has y down (`scene::projection`): a pixel below the middle looks down.
  constants.rayY = glm::vec4(glm::vec3(axes[1] * -tanHalf), 0.0f);
  constants.rayZ = glm::vec4(glm::vec3(-axes[2]), 0.0f);
  if (!(frame.radius > 0.0)) {
    return constants;
  }
  double const perRadius = 1.0 / frame.radius;
  glm::dvec3 const pole = glm::normalize(frame.pole);
  glm::dvec3 const star = glm::normalize(frame.toStar);
  glm::dvec3 const camera = -frame.offset * perRadius;
  constants.camera = glm::vec4(glm::vec3(camera), static_cast<float>(glm::dot(camera, pole)));
  constants.normal = glm::vec4(glm::vec3(pole), static_cast<float>(perRadius));
  constants.sun = glm::vec4(glm::vec3(star), static_cast<float>(std::abs(glm::dot(star, pole))));
  std::size_t const count = std::min(frame.bands.size(), maxBands);
  constants.light = glm::vec4(frame.light, static_cast<float>(count));
  float const width = static_cast<float>(std::max(frame.extent.width, 1u));
  float const height = static_cast<float>(std::max(frame.extent.height, 1u));
  constants.pixel = glm::vec4(2.0f / width, 2.0f / height, shadowReach, 0.0f);
  for (std::size_t i = 0; i < count; ++i) {
    universe::RingBand const &band = frame.bands[i];
    constants.bands[i] = glm::vec4(static_cast<float>(band.inner * perRadius), static_cast<float>(band.outer * perRadius), static_cast<float>(band.opticalDepth), static_cast<float>(band.albedo));
  }
  return constants;
}

} // namespace rings
