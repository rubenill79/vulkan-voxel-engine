#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

#include "Engine/TemporalBackend.hpp"

/**
 * @brief NVIDIA DLSS Super Resolution, through the NGX SDK (Core/Dependencies/ngx).
 *
 * DLSS makes the window's picture from the scene's drawn smaller, with the jitter, depth and motion vectors that the temporal upscaler also takes (see Upscaler).
 * It needs an NVIDIA RTX GPU, the extensions that NGX asks for (getRequiredExtensions(): they are enabled on the instance and the device when they are there)
 * and `nvngx_dlss.dll` next to the executable; without any of it create() says why not and the game uses another upscaler.
 */
class Dlss : public TemporalBackend {
public:
  /** @brief Whether this build has the NGX library (Core/Dependencies/ngx). */
  static bool isCompiledIn();

  /** @brief Whether the feature library (nvngx_dlss.dll) is next to the executable. */
  static bool isLibraryPresent();

  /**
   * @brief Get the Vulkan extensions NGX asks for, which have to be enabled before DLSS can start (empty without the library).
   * @param instanceExtensions Receives the instance extensions.
   * @param deviceExtensions Receives the device extensions.
   */
  static void getRequiredExtensions(std::vector<std::string> &instanceExtensions, std::vector<std::string> &deviceExtensions);

  /**
   * @brief Start NGX on a device and check that DLSS can run on it.
   * @param instance The instance.
   * @param physicalDevice The GPU.
   * @param device The logical device, made with the extensions getRequiredExtensions() lists, and the bufferDeviceAddress feature.
   * @param getInstanceProcAddr The loader's vkGetInstanceProcAddr.
   * @param getDeviceProcAddr The loader's vkGetDeviceProcAddr.
   * @param problem Receives what was wrong when this returns null.
   * @return The DLSS object, or null if it can't run here.
   */
  static std::unique_ptr<Dlss> create(vk::Instance instance, vk::PhysicalDevice physicalDevice, vk::Device device, PFN_vkGetInstanceProcAddr getInstanceProcAddr,
                                      PFN_vkGetDeviceProcAddr getDeviceProcAddr, std::string &problem);

  ~Dlss() override;
  Dlss(Dlss const &) = delete;
  Dlss &operator=(Dlss const &) = delete;

  bool evaluate(vk::CommandBuffer commandBuffer, TemporalBackendInputs const &inputs) override;

  /** @brief Whether the last evaluate() started the history again (a change of size or a reset). */
  bool wasReset() const { return lastReset; }

  /**
   * @brief Choose the network DLSS runs (NGX calls the choices presets): 0 is NVIDIA's default for the quality level (a transformer network, the best picture and the
   * dearest), 5 and 6 (E and F) are the older convolutional ones, which cost less. Takes effect when the feature is made again (releaseFeature()).
   */
  void setPreset(int preset);

  /** @brief Get the preset in use (see setPreset()). */
  int getPreset() const;

  bool hasFeature() const override;
  void releaseFeature() override;

private:
  struct Impl;
  explicit Dlss(std::unique_ptr<Impl> impl);

  std::unique_ptr<Impl> impl;
  bool lastReset = false;
};
