#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

#include "Engine/TemporalBackend.hpp"

/**
 * @brief Intel XeSS Super Resolution (Core/Dependencies/xess).
 *
 * The same kind of upscaler as DLSS, from the same inputs (see TemporalBackend), for any GPU: it runs on Intel Arc's matrix units and, through integer dot products,
 * on the shaders of NVIDIA's and AMD's. `libxess.dll` is loaded by name when it is needed, so a machine without it has no XeSS and nothing else changes.
 */
class Xess : public TemporalBackend {
public:
  /** @brief Whether this build has the XeSS headers (Core/Dependencies/xess). */
  static bool isCompiledIn();

  /** @brief Whether libxess.dll is next to the executable. */
  static bool isLibraryPresent();

  /**
   * @brief Get what XeSS asks of an instance made for it (empty without the library). Loads libxess.dll the first time.
   * @param instanceExtensions Receives the instance extensions.
   * @param minApiVersion Receives the Vulkan version the instance must be made with at least (0 if unknown).
   */
  static void getRequiredInstanceExtensions(std::vector<std::string> &instanceExtensions, uint32_t &minApiVersion);

  /**
   * @brief Get the device extensions XeSS asks for on a GPU (empty if the GPU can't run it).
   * @param instance The instance.
   * @param physicalDevice The GPU.
   */
  static std::vector<std::string> getRequiredDeviceExtensions(vk::Instance instance, vk::PhysicalDevice physicalDevice);

  /**
   * @brief Make a context on a device made with those extensions, and the `mutableDescriptorType` and `shaderStorageImageWriteWithoutFormat` features.
   * @param problem Receives what was wrong when this returns null.
   * @return The object, or null if XeSS can't run here.
   */
  static std::unique_ptr<Xess> create(vk::Instance instance, vk::PhysicalDevice physicalDevice, vk::Device device, std::string &problem);

  ~Xess() override;
  Xess(Xess const &) = delete;
  Xess &operator=(Xess const &) = delete;

  bool evaluate(vk::CommandBuffer commandBuffer, TemporalBackendInputs const &inputs) override;
  bool hasFeature() const override;
  void releaseFeature() override;
  bool wantsShaderReadOnlyDepth() const override { return true; }

private:
  struct Impl;
  explicit Xess(std::unique_ptr<Impl> impl);

  std::unique_ptr<Impl> impl;
};
