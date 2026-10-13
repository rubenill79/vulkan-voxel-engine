#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

#include "Engine/Context.hpp"

/**
 * @brief One of the machine's GPUs, as the Vulkan loader lists them.
 */
struct GpuInfo {
  /** @brief The name the driver gives it; the second card of a model that the machine has twice has " #2" after it, the third " #3" (the names tell the cards apart). */
  std::string name;
  /** @brief Discrete, integrated, virtual or software. */
  vk::PhysicalDeviceType type = vk::PhysicalDeviceType::eOther;
  /** @brief Whether the engine can run on it: Vulkan 1.3, the extensions and features it needs, and presenting to the window. */
  bool suitable = false;
};

/**
 * @brief Wraps the physical/logical Vulkan device, its queue and its command pool.
 *
 * Deliberately holds no scene content (meshes, textures, uniforms): it only exposes what any
 * GPU resource needs to be created and submitted.
 */
class Device {
public:
  /**
   * @brief Pick a suitable GPU and create the logical device, queue and command pool on it.
   * @param context The Vulkan instance/surface the device must be able to present to.
   * @param maxMsaaSamples The most samples per pixel to use for anti-aliasing (2, 4, 8, ...): the highest count
   * the GPU supports that is not more than this. 0 means as many as the GPU supports. Fewer samples cost the GPU
   * less time and memory (a multisampled color and depth image are each the window's size times the count).
   * @param allowRayTracing False to leave the GPU's ray tracing alone even if it has it (see supportsRayTracing()).
   * @param preferredGpu The name of the GPU to use, as getGpus() lists it. Empty, or a name no suitable GPU has, picks the best one that can run
   * the engine: a discrete GPU before an integrated one (the order the loader lists them in is not that: on a laptop the integrated one is often first).
   */
  explicit Device(Context const &context, uint32_t maxMsaaSamples = 0, bool allowRayTracing = true, std::string const &preferredGpu = "");

  /**
   * @brief Get the selected physical device.
   * @return The physical device.
   */
  vk::raii::PhysicalDevice const &getPhysicalDevice() const { return physicalDevice; }

  /**
   * @brief Get the logical device.
   * @return The logical device.
   */
  vk::raii::Device const &getDevice() const { return device; }

  /**
   * @brief Get the queue used for both graphics and presentation.
   * @return The queue.
   */
  vk::raii::Queue const &getQueue() const { return queue; }

  /**
   * @brief Get the index of the queue family the queue belongs to.
   * @return The queue family index.
   */
  uint32_t getQueueFamilyIndex() const { return queueIndex; }

  /**
   * @brief Get the command pool command buffers are allocated from.
   * @return The command pool.
   */
  vk::raii::CommandPool const &getCommandPool() const { return commandPool; }

  /**
   * @brief Get the sample count used for the scene's color and depth attachments: the highest the GPU supports for
   * both, up to the limit given to the constructor or the last setMsaaLimit().
   * @return The MSAA sample count.
   */
  vk::SampleCountFlagBits getMsaaSamples() const { return msaaSamples; }

  /**
   * @brief Choose the most anti-aliasing samples to use from now on (see the constructor). Whatever was made for the old count (the pipelines, the
   * images the scene is drawn into) has to be made again by the caller.
   * @param maxMsaaSamples The most samples per pixel; 0 means as many as the GPU supports.
   */
  void setMsaaLimit(uint32_t maxMsaaSamples) const { msaaSamples = getMaxUsableSampleCount(maxMsaaSamples); }

  /**
   * @brief Get the name of the GPU in use.
   * @return The name the driver gives it.
   */
  std::string getDeviceName() const { return std::string(physicalDevice.getProperties().deviceName.data()); }

  /**
   * @brief List the GPUs of this machine (the ones that cannot run the engine too: see GpuInfo::suitable).
   * @return The GPUs, in the order the Vulkan loader gives them.
   */
  std::vector<GpuInfo> const &getGpus() const { return gpus; }

  /**
   * @brief Get which of getGpus() is in use.
   * @return Its index.
   */
  std::size_t getGpuIndex() const { return gpuIndex; }

  /**
   * @brief Get which of getGpus() is picked when no GPU is asked for: the best one that is suitable (a discrete GPU before an integrated one).
   * @return Its index.
   */
  std::size_t getAutomaticGpuIndex() const { return automaticGpuIndex; }

  /**
   * @brief Check whether the GPU can do ray queries against acceleration structures (VK_KHR_acceleration_structure and VK_KHR_ray_query, with the buffer
   * device addresses and the 64-bit integers they need), and the device was made with them. Nothing needs it: the shadow map and the planar reflections do
   * what the rays do, and the game runs without.
   * @return True if the features are enabled on the device.
   */
  bool supportsRayTracing() const { return rayTracingSupported; }

  /**
   * @brief Check whether the device was made with the extensions that NVIDIA's NGX asks for (VK_NVX_binary_import and the others of Dlss::getRequiredExtensions()),
   * which only an NVIDIA GPU has. DLSS needs them; whether it runs is for Dlss::create() to say.
   * @return True if they are enabled.
   */
  bool supportsDlss() const { return dlssSupported; }

  /**
   * @brief Check whether the device was made with what Intel's XeSS asks for (the extensions of Xess::getRequiredDeviceExtensions(), and the
   * shaderStorageImageWriteWithoutFormat and mutableDescriptorType features). Any GPU can have it; whether it runs is for Xess::create() to say.
   * @return True if they are enabled.
   */
  bool supportsXess() const { return xessSupported; }

  /**
   * @brief Check whether the device was made with what AMD's FSR 3 asks for: storage images read and written without a format (and the 16-bit arithmetic it is faster
   * with, when the GPU has it).
   * @return True if they are enabled.
   */
  bool supportsFsr3() const { return fsr3Supported; }

  /**
   * @brief Say, on the standard error stream, what the driver knows of why the device was lost (VK_EXT_device_fault: the kind of access, and the address, that
   * faulted). Does nothing if the GPU has no such extension. Call it when a call has just come back with the device lost.
   */
  void reportFault() const;

  /**
   * @brief Get the alignment the scratch memory of an acceleration structure build must have (0 without ray tracing).
   * @return The alignment, in bytes.
   */
  vk::DeviceSize getAccelerationStructureScratchAlignment() const { return scratchAlignment; }

  /**
   * @brief List the sample counts the scene's attachments can have on this GPU (2 and more: the scene is resolved from
   * multisampled images).
   * @return The counts, lowest first.
   */
  std::vector<uint32_t> getSupportedSampleCounts() const;

  /**
   * @brief Check whether the GPU can draw triangles as lines (the fillModeNonSolid feature), which the wireframe debug
   * view needs. Nothing else does, so a GPU without it still runs the engine.
   * @return True if it can, and the feature is enabled on the device.
   */
  bool supportsWireframe() const { return wireframeSupported; }

  /**
   * @brief Check whether the GPU can draw as many commands of an indirect buffer as a number in another buffer says (the drawIndirectCount feature),
   * which the draws that the GPU makes itself (GpuDraws) need. Without it the CPU makes them.
   * @return True if it can, and the feature is enabled on the device.
   */
  bool supportsDrawIndirectCount() const { return drawIndirectCountSupported; }

  /**
   * @brief Find a memory type index matching a type filter and property flags.
   * @param typeFilter Bitmask of acceptable memory types (from the resource's memory requirements).
   * @param properties The memory properties the type must have.
   * @return The memory type index.
   */
  uint32_t findMemoryType(uint32_t typeFilter, vk::MemoryPropertyFlags properties) const;

  /**
   * @brief Allocate and begin a one-time-submit command buffer.
   * @return The command buffer, already in the recording state.
   */
  [[nodiscard]] vk::raii::CommandBuffer beginSingleTimeCommands() const;

  /**
   * @brief End, submit and wait for a command buffer from beginSingleTimeCommands().
   * @param commandBuffer The command buffer to finish.
   */
  void endSingleTimeCommands(vk::raii::CommandBuffer &&commandBuffer) const;

  /**
   * @brief Block until the device has finished all submitted work.
   */
  void waitIdle() const { device.waitIdle(); }

private:
  vk::raii::PhysicalDevice physicalDevice = nullptr;
  std::vector<GpuInfo> gpus;
  std::size_t gpuIndex = 0;
  std::size_t automaticGpuIndex = 0;
  mutable vk::SampleCountFlagBits msaaSamples = vk::SampleCountFlagBits::e1; // (it changes while the game runs: see Renderer::setMsaaSamples())
  bool wireframeSupported = false;
  bool drawIndirectCountSupported = false;
  bool rayTracingSupported = false;
  bool faultSupported = false;
  bool dlssSupported = false;
  bool xessSupported = false;
  bool fsr3Supported = false;
  vk::DeviceSize scratchAlignment = 0;
  vk::raii::Device device = nullptr;
  uint32_t queueIndex = ~0;
  vk::raii::Queue queue = nullptr;
  vk::raii::CommandPool commandPool = nullptr;

  void pickPhysicalDevice(vk::raii::Instance const &instance, vk::raii::SurfaceKHR const &surface,
                          uint32_t maxMsaaSamples, std::string const &preferredGpu);
  vk::SampleCountFlagBits getMaxUsableSampleCount(uint32_t limit) const;
  void createLogicalDevice(vk::raii::SurfaceKHR const &surface, bool allowRayTracing, vk::Instance instance);
  bool deviceHasRayTracing() const;
  void createCommandPool();

  static bool isDeviceSuitable(vk::raii::PhysicalDevice const &physicalDevice, vk::raii::SurfaceKHR const &surface);
};
