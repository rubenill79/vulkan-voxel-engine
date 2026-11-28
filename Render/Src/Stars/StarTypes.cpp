#include "Stars/StarTypes.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

#include "Stars/Photometry.hpp"

namespace stars {

static_assert(colourFormat == scene::hdrFormat, "the stars are added to the scene's image, whose format they must match");

std::vector<GpuStar> makeGpuStars(Catalogue const &catalogue) {
  std::vector<GpuStar> out;
  out.reserve(catalogue.stars.size());
  for (Star const &star : catalogue.stars) {
    GpuStar gpu;
    gpu.direction = glm::vec4(star.direction, star.magnitude);
    glm::dvec3 const colour = glm::dvec3(colourOfIndex(star.colourIndex));
    gpu.light = glm::vec4(glm::vec3(colour * irradianceRatio(static_cast<double>(star.magnitude))), 0.0f);
    out.push_back(gpu);
  }
  return out;
}

double pixelSolidAngle(double verticalFov, std::uint32_t height) noexcept {
  double const side = 2.0 * std::tan(verticalFov * 0.5) / static_cast<double>(std::max(height, 1u));
  return side * side;
}

StarConstants makeStarConstants(StarFrame const &frame) {
  StarConstants constants{};
  glm::dquat const turn = glm::normalize(frame.frameToRoot * glm::normalize(frame.camera.orientation));
  glm::dmat3 const axes = glm::mat3_cast(turn);
  double const tanHalf = std::tan(static_cast<double>(frame.camera.verticalFov) * 0.5);
  constants.viewX = glm::vec4(glm::vec3(axes[0]), static_cast<float>(1.0 / (tanHalf * static_cast<double>(frame.aspect))));
  constants.viewY = glm::vec4(glm::vec3(axes[1]), static_cast<float>(1.0 / tanHalf));
  // The camera looks along its -z axis.
  constants.viewZ = glm::vec4(glm::vec3(-axes[2]), 0.0f);
  double const omega = pixelSolidAngle(static_cast<double>(frame.camera.verticalFov), frame.extent.height);
  constants.light = glm::vec4(frame.sunColor * static_cast<float>(std::numbers::pi), static_cast<float>(1.0 / omega));
  float const sigma = std::max(frame.psfSigma, 0.1f);
  double horizon = -2.0;
  if (frame.planetRadius > 0.0) {
    double const height = std::max(frame.cameraHeight, 0.0);
    double const r0 = frame.planetRadius + height;
    // The ray that just touches the planet: its cosine to the vertical is -sqrt(h (2 R + h)) / (R + h), made from the height and not from two large radii.
    horizon = -std::sqrt(height * (2.0 * frame.planetRadius + height)) / r0;
  }
  constants.shape = glm::vec4(sigma, 3.0f * sigma + 1.0f, static_cast<float>(horizon), 0.0f);
  constants.up = glm::vec4(glm::vec3(glm::normalize(frame.up)), 0.0f);
  float const width = static_cast<float>(std::max(frame.extent.width, 1u));
  float const height = static_cast<float>(std::max(frame.extent.height, 1u));
  constants.pixel = glm::vec4(2.0f / width, 2.0f / height, width, height);
  return constants;
}

} // namespace stars
