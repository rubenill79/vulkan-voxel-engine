#pragma once

#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

#include "Memory/Category.hpp"
#include "Memory/Tracker.hpp"
#include "RHI/Instance.hpp"
#include "RHI/Retire.hpp"

struct VmaAllocator_T;
using VmaAllocator = VmaAllocator_T *;

/**
 * @file
 * The GPU the engine runs on: the physical device chosen by `DeviceSelection.hpp`, the logical device, its one queue, the
 * allocator and the list of retired resources (Docs/adr/009-graphics-foundation.md, sections B and C).
 */
namespace rhi {

/** @brief What the chosen GPU is and offers beyond the requirements (those are always there). */
struct DeviceCaps {
  std::string name;
  vk::PhysicalDeviceType type = vk::PhysicalDeviceType::eOther;
  std::uint32_t apiVersion = 0;
  std::uint32_t driverVersion = 0;
  /** The largest device-local heap, in bytes. */
  std::uint64_t deviceLocalBytes = 0;
  /** Nanoseconds a timestamp query's tick takes. */
  float timestampPeriod = 0.0f;
  /**
   * How many low bits of a timestamp from the queue's family mean something (the rest are zero); 0 is a queue that cannot write them. A value of
   * fewer than 64 bits wraps, which `RHI/Timestamps.hpp`'s functions handle.
   */
  std::uint32_t timestampValidBits = 0;
  /**
   * `VK_KHR_calibrated_timestamps` is listed with the device time domain among its domains, and the device is made with it: `Device::vulkan()`
   * can answer `getCalibratedTimestampKHR` (a device timestamp read at the call, with the most it can be off by).
   */
  bool calibratedTimestamps = false;
  /** Core features that are enabled when the GPU has them (nothing refuses a GPU without them: a sampler just has no anisotropy). */
  bool samplerAnisotropy = false;
  float maxSamplerAnisotropy = 1.0f;
  bool multiDrawIndirect = false;
  bool drawIndirectFirstInstance = false;
  bool shaderInt64 = false;
  /**
   * The most sampled images and samplers a pipeline layout can have in one update-after-bind set (the smaller of the per-stage and
   * the per-set limit), for the bindless set (Docs/adr/010-drawing-a-scene.md, section A); zero if the GPU did not say.
   */
  std::uint32_t maxBindlessSampledImages = 0;
  std::uint32_t maxBindlessSamplers = 0;
  /** Offered and recorded; not enabled until something asks for them. */
  bool rayQuery = false;
  bool accelerationStructure = false;
  bool meshShader = false;
};

struct DeviceOptions {
  /** The window's surface, so that the device is chosen to present to it; empty for a device that only works offscreen. */
  vk::SurfaceKHR surface{};
  /** The cvar `render.gpu`: a device by name, if it can run the engine. */
  std::string preferredGpu;
  /** Where the GPU heaps are counted as `gpu.heap0`, `gpu.heap1`...; none for no counting. It must outlive the device. */
  memory::Tracker *tracker = nullptr;
};

class Device {
public:
  /**
   * @brief Choose a GPU and make the device. The reason is a sentence for the log, and says why each GPU the loader listed was
   * refused. `instance` must outlive the device.
   */
  static std::expected<std::unique_ptr<Device>, std::string> create(Instance &instance, DeviceOptions const &options);

  /** @brief Waits for the GPU to be idle, frees every retired resource, then the allocator and the device. */
  ~Device();
  Device(Device const &) = delete;
  Device &operator=(Device const &) = delete;

  Instance &instance() noexcept { return instance_; }
  vk::raii::PhysicalDevice &physical() noexcept { return physical_; }
  vk::raii::Device &vulkan() noexcept { return device_; }
  /** @brief The one queue, from a family with graphics and compute (and presentation, if the device was made for a surface). */
  vk::raii::Queue &queue() noexcept { return queue_; }
  std::uint32_t queueFamily() const noexcept { return queueFamily_; }
  DeviceCaps const &caps() const noexcept { return caps_; }
  /** @brief The Vulkan Memory Allocator (Docs/adr/009 section C). Buffers and images are made with `Buffer` and `Image`. */
  VmaAllocator allocator() const noexcept { return allocator_; }
  Retirer &retirer() noexcept { return retirer_; }

  /** @brief How many memory heaps the GPU has. */
  std::uint32_t heapCount() const noexcept { return static_cast<std::uint32_t>(heaps_.size()); }
  /** @brief The category that counts the device memory the allocator has taken from a heap; null without a tracker. */
  memory::Category *heapCategory(std::uint32_t heap) const noexcept { return heap < heaps_.size() ? heaps_[heap] : nullptr; }

  /** @brief Wait until the GPU has finished everything submitted. */
  void waitIdle();

private:
  struct Accounting;

  Device(Instance &instance, vk::raii::PhysicalDevice physical, vk::raii::Device device, vk::raii::Queue queue, std::uint32_t queueFamily,
         DeviceCaps caps);

  Instance &instance_;
  vk::raii::PhysicalDevice physical_;
  vk::raii::Device device_;
  vk::raii::Queue queue_;
  std::uint32_t queueFamily_;
  DeviceCaps caps_;
  Retirer retirer_;
  std::vector<memory::Category *> heaps_;
  std::unique_ptr<Accounting> accounting_;
  VmaAllocator allocator_ = nullptr;
};

} // namespace rhi
