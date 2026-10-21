#include "RHI/DeviceSelection.hpp"

#include <format>

namespace rhi {

std::optional<std::string> firstMissing(GpuCandidate const &candidate, bool needsSurface) {
  if (candidate.apiVersion < requiredApiVersion) {
    return std::format("it supports Vulkan {}.{} and the engine needs 1.3", VK_API_VERSION_MAJOR(candidate.apiVersion),
                       VK_API_VERSION_MINOR(candidate.apiVersion));
  }
  if (!candidate.shaderDrawParameters) {
    return "it lacks shader draw parameters";
  }
  if (!candidate.dynamicRendering) {
    return "it lacks dynamic rendering";
  }
  if (!candidate.synchronization2) {
    return "it lacks synchronization2";
  }
  if (!candidate.timelineSemaphore) {
    return "it lacks timeline semaphores";
  }
  if (!candidate.bufferDeviceAddress) {
    return "it lacks buffer device addresses";
  }
  if (!candidate.descriptorIndexing) {
    return "it lacks descriptor indexing (runtime arrays, partially bound, sampled images updated after binding)";
  }
  if (!candidate.hasGraphicsComputeQueue) {
    return "it has no queue family with graphics and compute";
  }
  if (needsSurface && !candidate.swapchainExtension) {
    return "it lacks VK_KHR_swapchain";
  }
  if (needsSurface && !candidate.canPresent) {
    return "no queue family with graphics and compute can present to the window";
  }
  return std::nullopt;
}

std::int64_t score(GpuCandidate const &candidate) noexcept {
  // The kind is in bits 40 and up and the memory, in mebibytes, below them (2^40 MiB is a million terabytes), so the memory only
  // orders devices of the same kind, whatever it is.
  std::int64_t kind = 0;
  switch (candidate.type) {
  case vk::PhysicalDeviceType::eDiscreteGpu:
    kind = 4;
    break;
  case vk::PhysicalDeviceType::eIntegratedGpu:
    kind = 3;
    break;
  case vk::PhysicalDeviceType::eVirtualGpu:
    kind = 2;
    break;
  case vk::PhysicalDeviceType::eCpu:
    kind = 1;
    break;
  default:
    break;
  }
  return (kind << 40) + static_cast<std::int64_t>(candidate.deviceLocalBytes >> 20);
}

std::optional<std::size_t> chooseGpu(std::span<GpuCandidate const> candidates, bool needsSurface, std::string_view preferred) {
  std::optional<std::size_t> best;
  for (std::size_t i = 0; i < candidates.size(); ++i) {
    GpuCandidate const &candidate = candidates[i];
    if (firstMissing(candidate, needsSurface)) {
      continue;
    }
    if (!preferred.empty() && candidate.name == preferred) {
      return i;
    }
    if (!best || score(candidate) > score(candidates[*best])) {
      best = i;
    }
  }
  return best;
}

} // namespace rhi
