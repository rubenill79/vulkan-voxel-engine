#include "Atmosphere/AtmosphereTypes.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

#include <glm/gtc/quaternion.hpp>

#include "Scene/ScenePass.hpp"

namespace atmosphere {

static_assert(colourFormat == scene::hdrFormat, "the composite's output is what the present pass reads: the scene's HDR image");

AtmosphereConstants makeAtmosphereConstants(AtmosphereFrame const &frame) {
  AtmosphereDesc const &desc = frame.desc;
  constexpr double perMegametre = 1.0e-6;
  double const radius = frame.planetRadius;
  double const height = std::max(frame.cameraHeight, 0.0);
  double const r0 = radius + height;

  AtmosphereConstants constants{};
  constants.rayleigh = glm::vec4(glm::vec3(desc.rayleighScattering * perMegametre), static_cast<float>(desc.rayleighScaleHeight));
  constants.mieScattering = glm::vec4(glm::vec3(desc.mieScattering * perMegametre), static_cast<float>(desc.mieScaleHeight));
  constants.mieAbsorption = glm::vec4(glm::vec3(desc.mieAbsorption * perMegametre), static_cast<float>(desc.mieAnisotropy));
  constants.ozone = glm::vec4(glm::vec3(desc.ozoneAbsorption * perMegametre), static_cast<float>(desc.ozoneCenter));
  constants.shape = glm::vec4(static_cast<float>(radius), static_cast<float>(radius + desc.height), static_cast<float>(height), static_cast<float>(desc.ozoneHalfWidth));
  constants.albedo = glm::vec4(desc.groundAlbedo, 0.0f);
  constants.sun = glm::vec4(glm::normalize(frame.sunDirection), frame.sunDisk ? static_cast<float>(desc.sunAngularRadius) : 0.0f);
  constants.sunLight = glm::vec4(frame.sunColor * static_cast<float>(std::numbers::pi), frame.multipleScattering ? 1.0f : 0.0f);
  // The ray that just touches the planet makes the angle whose cosine to the vertical is -sqrt(1 - (R / r0)^2) = -sqrt(h (2 R + h)) / r0: made from the height, not from two large
  // radii, so that a camera 2 m up has its horizon to the precision of a float and not of a difference of squares.
  double const horizon = r0 > 0.0 ? -std::sqrt(height * (2.0 * radius + height)) / r0 : 0.0;
  constants.up = glm::vec4(glm::vec3(glm::normalize(frame.up)), static_cast<float>(horizon));

  glm::dmat3 const axes = glm::mat3_cast(glm::normalize(frame.camera.orientation));
  double const tanHalf = std::tan(static_cast<double>(frame.camera.verticalFov) * 0.5);
  constants.rayX = glm::vec4(glm::vec3(axes[0] * (tanHalf * static_cast<double>(frame.aspect))), frame.camera.nearPlane);
  // Vulkan's clip space has y down (`scene::projection`): a pixel below the middle looks down.
  constants.rayY = glm::vec4(glm::vec3(axes[1] * -tanHalf), 0.0f);
  constants.rayZ = glm::vec4(glm::vec3(-axes[2]), 0.0f);
  constants.star = frame.eclipse.star;
  std::size_t taken = 0;
  for (std::size_t i = 0; i < scene::maxOccluders && taken < maxAirOccluders; ++i) {
    if ((frame.occluders & (1u << i)) != 0 && frame.eclipse.occluders[i].w > 0.0f) {
      constants.occluders[taken++] = frame.eclipse.occluders[i];
    }
  }
  return constants;
}

} // namespace atmosphere
