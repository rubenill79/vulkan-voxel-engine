#include "RHI/Resources.hpp"

#include <format>
#include <utility>

#include <vk_mem_alloc.h>

#include "Assert/Assert.hpp"

namespace rhi {

namespace {

std::string describe(VkResult result) { return vk::to_string(static_cast<vk::Result>(result)); }

} // namespace

// ---- Buffer ----

std::expected<Buffer, std::string> Buffer::create(Device &device, BufferInfo const &info) {
  ENGINE_CHECK(info.size > 0, "a buffer of no bytes");
  VkBufferCreateInfo bufferInfo{};
  bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  bufferInfo.size = info.size;
  bufferInfo.usage = static_cast<VkBufferUsageFlags>(info.usage);
  bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

  VmaAllocationCreateInfo allocationInfo{};
  allocationInfo.usage = VMA_MEMORY_USAGE_AUTO;
  switch (info.use) {
  case MemoryUse::GpuOnly:
    allocationInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    break;
  case MemoryUse::Upload:
    allocationInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    break;
  case MemoryUse::Readback:
    allocationInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    break;
  }

  Buffer buffer;
  VmaAllocationInfo result{};
  VkResult const created = vmaCreateBuffer(device.allocator(), &bufferInfo, &allocationInfo, &buffer.buffer_, &buffer.allocation_, &result);
  if (created != VK_SUCCESS) {
    return std::unexpected(std::format("cannot make a buffer of {} bytes: {}", info.size, describe(created)));
  }
  buffer.device_ = &device;
  buffer.size_ = info.size;
  buffer.mapped_ = result.pMappedData;
  return buffer;
}

Buffer::Buffer(Buffer &&other) noexcept
    : device_(std::exchange(other.device_, nullptr)), buffer_(std::exchange(other.buffer_, VK_NULL_HANDLE)),
      allocation_(std::exchange(other.allocation_, nullptr)), size_(std::exchange(other.size_, 0)),
      mapped_(std::exchange(other.mapped_, nullptr)) {}

Buffer &Buffer::operator=(Buffer &&other) noexcept {
  if (this != &other) {
    retire();
    device_ = std::exchange(other.device_, nullptr);
    buffer_ = std::exchange(other.buffer_, VK_NULL_HANDLE);
    allocation_ = std::exchange(other.allocation_, nullptr);
    size_ = std::exchange(other.size_, 0);
    mapped_ = std::exchange(other.mapped_, nullptr);
  }
  return *this;
}

Buffer::~Buffer() { retire(); }

void Buffer::retire() noexcept {
  if (buffer_ == VK_NULL_HANDLE) {
    return;
  }
  device_->retirer().retire([allocator = device_->allocator(), buffer = buffer_, allocation = allocation_]() noexcept {
    vmaDestroyBuffer(allocator, buffer, allocation);
  });
  buffer_ = VK_NULL_HANDLE;
  allocation_ = nullptr;
  mapped_ = nullptr;
}

vk::DeviceAddress Buffer::address() const {
  ENGINE_ASSERT(buffer_ != VK_NULL_HANDLE, "the address of an empty buffer");
  return device_->vulkan().getBufferAddress(vk::BufferDeviceAddressInfo{.buffer = buffer_});
}

void Buffer::flush(vk::DeviceSize offset, vk::DeviceSize size) const {
  vmaFlushAllocation(device_->allocator(), allocation_, offset, size);
}

void Buffer::invalidate(vk::DeviceSize offset, vk::DeviceSize size) const {
  vmaInvalidateAllocation(device_->allocator(), allocation_, offset, size);
}

// ---- Image ----

std::expected<Image, std::string> Image::create(Device &device, ImageInfo const &info) {
  ENGINE_CHECK(info.extent.width > 0 && info.extent.height > 0, "an image with no area");
  VkImageCreateInfo imageInfo{};
  imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  imageInfo.imageType = VK_IMAGE_TYPE_2D;
  imageInfo.format = static_cast<VkFormat>(info.format);
  imageInfo.extent = {info.extent.width, info.extent.height, 1};
  imageInfo.mipLevels = info.mipLevels;
  imageInfo.arrayLayers = 1;
  imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
  imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
  imageInfo.usage = static_cast<VkImageUsageFlags>(info.usage);
  imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

  VmaAllocationCreateInfo allocationInfo{};
  allocationInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;

  Image image;
  VkResult const created = vmaCreateImage(device.allocator(), &imageInfo, &allocationInfo, &image.image_, &image.allocation_, nullptr);
  if (created != VK_SUCCESS) {
    return std::unexpected(std::format("cannot make an image of {}x{}: {}", info.extent.width, info.extent.height, describe(created)));
  }
  image.device_ = &device;
  image.info_ = info;
  // Only an image that is used as an attachment, sampled or stored to has a view (a transfer-only one may not).
  constexpr vk::ImageUsageFlags viewable = vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eStorage |
                                           vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eDepthStencilAttachment |
                                           vk::ImageUsageFlagBits::eInputAttachment | vk::ImageUsageFlagBits::eTransientAttachment;
  if (!(info.usage & viewable)) {
    return image;
  }
  try {
    image.view_ = vk::raii::ImageView(device.vulkan(), vk::ImageViewCreateInfo{
                                                            .image = image.image_,
                                                            .viewType = vk::ImageViewType::e2D,
                                                            .format = info.format,
                                                            .subresourceRange = {.aspectMask = info.aspect, .baseMipLevel = 0,
                                                                                 .levelCount = info.mipLevels, .baseArrayLayer = 0,
                                                                                 .layerCount = 1},
                                                        });
  } catch (vk::SystemError const &error) {
    return std::unexpected(std::format("cannot make an image view: {}", error.what()));
  }
  return image;
}

Image::Image(Image &&other) noexcept
    : device_(std::exchange(other.device_, nullptr)), image_(std::exchange(other.image_, VK_NULL_HANDLE)),
      allocation_(std::exchange(other.allocation_, nullptr)), view_(std::move(other.view_)), info_(other.info_) {}

Image &Image::operator=(Image &&other) noexcept {
  if (this != &other) {
    retire();
    device_ = std::exchange(other.device_, nullptr);
    image_ = std::exchange(other.image_, VK_NULL_HANDLE);
    allocation_ = std::exchange(other.allocation_, nullptr);
    view_ = std::move(other.view_);
    info_ = other.info_;
  }
  return *this;
}

Image::~Image() { retire(); }

void Image::retire() noexcept {
  if (image_ == VK_NULL_HANDLE) {
    return;
  }
  device_->retirer().retire(
      [allocator = device_->allocator(), image = image_, allocation = allocation_, view = std::move(view_)]() mutable noexcept {
        view = vk::raii::ImageView(nullptr); // the view first, then the image it looks at
        vmaDestroyImage(allocator, image, allocation);
      });
  image_ = VK_NULL_HANDLE;
  allocation_ = nullptr;
  view_ = vk::raii::ImageView(nullptr);
}

} // namespace rhi
