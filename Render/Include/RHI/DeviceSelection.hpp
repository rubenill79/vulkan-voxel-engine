#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include <vulkan/vulkan.hpp>

/**
 * @file
 * Which GPU to use, decided on plain data so that it can be tried without one (Docs/adr/009-graphics-foundation.md, section B).
 * `Device.cpp` fills a `GpuCandidate` for each physical device the loader lists; this file says which of them can run the
 * engine and which is best.
 */
namespace rhi {

/** @brief What a physical device offers, reduced to what the choice depends on. */
struct GpuCandidate {
  std::string name;
  vk::PhysicalDeviceType type = vk::PhysicalDeviceType::eOther;
  /** The device's own Vulkan version (`VK_MAKE_API_VERSION` form). */
  std::uint32_t apiVersion = 0;
  /** The largest memory heap that is local to the device, in bytes. */
  std::uint64_t deviceLocalBytes = 0;

  // The features of A8, all of them core in Vulkan 1.3 (1.2 and 1.1 for some).
  /** `gl_VertexIndex` without the base vertex: Slang's `SV_VertexID` is zero-based as in HLSL and so needs the `DrawParameters` capability. */
  bool shaderDrawParameters = false;
  bool dynamicRendering = false;
  bool synchronization2 = false;
  bool timelineSemaphore = false;
  bool bufferDeviceAddress = false;
  /** Runtime arrays of descriptors, partially bound, with sampled images updatable after binding: bindless textures. */
  bool descriptorIndexing = false;

  /** A queue family with graphics and compute. */
  bool hasGraphicsComputeQueue = false;
  /** The device offers `VK_KHR_swapchain`. */
  bool swapchainExtension = false;
  /** A queue family with graphics and compute that presents to the surface (when there is one). */
  bool canPresent = false;

  // Optional: recorded, never asked for by the device's creation unless something uses them.
  bool rayQuery = false;
  bool accelerationStructure = false;
  bool meshShader = false;
};

/** @brief The oldest Vulkan the engine runs on: dynamic rendering, synchronization2 and the rest of A8 are core in it. */
inline constexpr std::uint32_t requiredApiVersion = VK_API_VERSION_1_3;

/**
 * @brief The first thing the candidate lacks, as a sentence for the log, or nothing if it can run the engine.
 * @param needsSurface Whether the device has to present to a window; without one it is for offscreen work and the swapchain
 * extension and a presenting queue are not asked.
 */
std::optional<std::string> firstMissing(GpuCandidate const &candidate, bool needsSurface);

/**
 * @brief How good a candidate is, higher is better: the kind of device decides (discrete, then integrated, virtual, software, other),
 * and among the same kind the larger local memory.
 */
std::int64_t score(GpuCandidate const &candidate) noexcept;

/**
 * @brief The index of the device to use: the one called `preferred` if it can run the engine, otherwise the best of those that can
 * (the first of equals), or nothing if none can.
 */
std::optional<std::size_t> chooseGpu(std::span<GpuCandidate const> candidates, bool needsSurface, std::string_view preferred);

} // namespace rhi
