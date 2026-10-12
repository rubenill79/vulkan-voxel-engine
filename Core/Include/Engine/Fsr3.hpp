#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

#include "Engine/TemporalBackend.hpp"

/**
 * @brief AMD FidelityFX Super Resolution 3 (the upscaler of FSR 3.1), through the FidelityFX API (Core/Dependencies/ffx).
 *
 * The temporal upscaler of AMD, from the same inputs as DLSS and XeSS (see TemporalBackend), for any GPU. `amd_fidelityfx_vk.dll`, AMD's signed build of the effect, is
 * loaded by name when it is needed, so a machine without it has no FSR 3 and nothing else changes. (FSR 1, the spatial one, is the Upscaler's own.)
 */
class Fsr3 : public TemporalBackend {
public:
  /** @brief Whether this build has the FidelityFX API's headers (Core/Dependencies/ffx). */
  static bool isCompiledIn();

  /** @brief Whether amd_fidelityfx_vk.dll is next to the executable. */
  static bool isLibraryPresent();

  /**
   * @brief Make the object on a device (the library is loaded here).
   * @param physicalDevice The GPU.
   * @param device The logical device.
   * @param getDeviceProcAddr The loader's vkGetDeviceProcAddr.
   * @param problem Receives what was wrong when this returns null.
   * @return The object, or null if FSR 3 can't run here.
   */
  static std::unique_ptr<Fsr3> create(vk::PhysicalDevice physicalDevice, vk::Device device, PFN_vkGetDeviceProcAddr getDeviceProcAddr, std::string &problem);

  ~Fsr3() override;
  Fsr3(Fsr3 const &) = delete;
  Fsr3 &operator=(Fsr3 const &) = delete;

  bool evaluate(vk::CommandBuffer commandBuffer, TemporalBackendInputs const &inputs) override;
  bool hasFeature() const override;
  void releaseFeature() override;
  bool wantsShaderReadOnlyDepth() const override { return true; }

private:
  struct Impl;
  explicit Fsr3(std::unique_ptr<Impl> impl);

  std::unique_ptr<Impl> impl;
};
