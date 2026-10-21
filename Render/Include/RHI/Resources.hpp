#pragma once

#include <cstdint>
#include <expected>
#include <string>

#include <vulkan/vulkan_raii.hpp>

#include "RHI/Device.hpp"

struct VmaAllocation_T;
using VmaAllocation = VmaAllocation_T *;

/**
 * @file
 * Buffers and images that the allocator owns, and that go to the device's `Retirer` when their owner lets go of them, so that a
 * frame still in flight can read them until it has completed (Docs/adr/009-graphics-foundation.md, sections C and D).
 *
 * The contract of `~Buffer` and `~Image` is `Retirer`'s: destroy the owner **after the last command that uses the resource has
 * been recorded** (not after it has run). The device must outlive them.
 */
namespace rhi {

/** @brief Where a buffer's memory is and who touches it. */
enum class MemoryUse : std::uint8_t {
  /** The GPU's own memory; the CPU does not touch it (fill it with a copy from an `Upload` buffer). */
  GpuOnly,
  /** The CPU writes, in order, and the GPU reads: a staging buffer. Mapped for life. */
  Upload,
  /** The GPU writes and the CPU reads: a readback. Mapped for life. */
  Readback,
};

struct BufferInfo {
  vk::DeviceSize size = 0;
  vk::BufferUsageFlags usage{};
  MemoryUse use = MemoryUse::GpuOnly;
};

class Buffer {
public:
  /** @brief The reason is the allocator's refusal (out of memory), a sentence for the log. */
  static std::expected<Buffer, std::string> create(Device &device, BufferInfo const &info);

  Buffer() = default;
  Buffer(Buffer &&other) noexcept;
  Buffer &operator=(Buffer &&other) noexcept;
  Buffer(Buffer const &) = delete;
  Buffer &operator=(Buffer const &) = delete;
  /** @brief Retires the buffer: it is freed once the frame in progress has completed. */
  ~Buffer();

  explicit operator bool() const noexcept { return buffer_ != VK_NULL_HANDLE; }
  vk::Buffer handle() const noexcept { return buffer_; }
  vk::DeviceSize size() const noexcept { return size_; }
  /** @brief The CPU's address of an `Upload` or `Readback` buffer; null for `GpuOnly`. */
  void *mapped() const noexcept { return mapped_; }
  /** @brief The GPU's address, for a buffer made with `eShaderDeviceAddress` in its usage. */
  vk::DeviceAddress address() const;

  /** @brief Make the CPU's writes to `[offset, offset + size)` visible to the GPU (a no-op on coherent memory). */
  void flush(vk::DeviceSize offset = 0, vk::DeviceSize size = vk::WholeSize) const;
  /** @brief Make the GPU's writes visible to the CPU, once the frame that wrote them has completed. */
  void invalidate(vk::DeviceSize offset = 0, vk::DeviceSize size = vk::WholeSize) const;

private:
  void retire() noexcept;

  Device *device_ = nullptr;
  VkBuffer buffer_ = VK_NULL_HANDLE;
  VmaAllocation allocation_ = nullptr;
  vk::DeviceSize size_ = 0;
  void *mapped_ = nullptr;
};

struct ImageInfo {
  vk::Extent2D extent{};
  vk::Format format = vk::Format::eUndefined;
  vk::ImageUsageFlags usage{};
  std::uint32_t mipLevels = 1;
  vk::ImageAspectFlags aspect = vk::ImageAspectFlagBits::eColor;
};

/** @brief A 2D image in the GPU's memory with a view of all of it (none for an image only used by transfers, which may not have one). */
class Image {
public:
  static std::expected<Image, std::string> create(Device &device, ImageInfo const &info);

  Image() = default;
  Image(Image &&other) noexcept;
  Image &operator=(Image &&other) noexcept;
  Image(Image const &) = delete;
  Image &operator=(Image const &) = delete;
  ~Image();

  explicit operator bool() const noexcept { return image_ != VK_NULL_HANDLE; }
  vk::Image handle() const noexcept { return image_; }
  vk::ImageView view() const noexcept { return *view_; }
  vk::Extent2D extent() const noexcept { return info_.extent; }
  vk::Format format() const noexcept { return info_.format; }
  vk::ImageAspectFlags aspect() const noexcept { return info_.aspect; }

private:
  void retire() noexcept;

  Device *device_ = nullptr;
  VkImage image_ = VK_NULL_HANDLE;
  VmaAllocation allocation_ = nullptr;
  vk::raii::ImageView view_{nullptr};
  ImageInfo info_;
};

} // namespace rhi
