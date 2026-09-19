module;

#include <cstdint>
#include <cstring>
#include <span>
#include <utility>

#include <vulkan/vulkan_raii.hpp>

export module Engine.Buffer;

import Engine.Device;

/**
 * @brief A Vulkan buffer together with the device memory backing it.
 */
export class Buffer {
public:
  Buffer() = default;

  /**
   * @brief Create a buffer and allocate/bind memory for it.
   * @param device The device to create the buffer on.
   * @param size The buffer size, in bytes.
   * @param usage How the buffer will be used.
   * @param properties The memory properties the backing memory must have.
   */
  Buffer(Device const &device, vk::DeviceSize size, vk::BufferUsageFlags usage, vk::MemoryPropertyFlags properties);

  /**
   * @brief Create a device-local buffer filled with the given data, uploaded through a staging buffer.
   * @param device The device to create the buffer on.
   * @param data Pointer to the data to upload.
   * @param size The size of the data, in bytes.
   * @param usage How the buffer will be used (transfer-destination usage is added automatically).
   * @return The filled, device-local buffer.
   */
  static Buffer createDeviceLocal(Device const &device, void const *data, vk::DeviceSize size,
                                  vk::BufferUsageFlags usage);

  /**
   * @brief Create a device-local buffer filled with the given elements.
   * @param device The device to create the buffer on.
   * @param data The elements to upload.
   * @param usage How the buffer will be used (transfer-destination usage is added automatically).
   * @return The filled, device-local buffer.
   */
  template <typename T>
  static Buffer createDeviceLocal(Device const &device, std::span<T const> data, vk::BufferUsageFlags usage) {
    return createDeviceLocal(device, data.data(), data.size_bytes(), usage);
  }

  /**
   * @brief Get the underlying buffer handle.
   * @return The buffer handle.
   */
  vk::Buffer getBuffer() const { return *buffer; }

  /**
   * @brief Get the buffer size.
   * @return The size, in bytes.
   */
  vk::DeviceSize getSize() const { return size; }

  /**
   * @brief Map the buffer memory persistently; the mapping lives as long as the buffer.
   * @return The mapped pointer. The memory must be host-visible.
   */
  void *map();

  /**
   * @brief Copy data into the (host-visible) buffer.
   * @param data Pointer to the data to copy.
   * @param dataSize The number of bytes to copy.
   */
  void write(void const *data, vk::DeviceSize dataSize);

private:
  vk::raii::Buffer buffer = nullptr;
  vk::raii::DeviceMemory memory = nullptr;
  vk::DeviceSize size = 0;
  void *mapped = nullptr;
};

Buffer::Buffer(Device const &device, vk::DeviceSize size, vk::BufferUsageFlags usage,
               vk::MemoryPropertyFlags properties)
    : size(size) {
  vk::BufferCreateInfo bufferInfo{.size = size, .usage = usage, .sharingMode = vk::SharingMode::eExclusive};
  buffer = vk::raii::Buffer(device.getDevice(), bufferInfo);
  vk::MemoryRequirements memRequirements = buffer.getMemoryRequirements();
  vk::MemoryAllocateInfo allocInfo{.allocationSize = memRequirements.size,
                                   .memoryTypeIndex = device.findMemoryType(memRequirements.memoryTypeBits, properties)};
  memory = vk::raii::DeviceMemory(device.getDevice(), allocInfo);
  buffer.bindMemory(*memory, 0);
}

Buffer Buffer::createDeviceLocal(Device const &device, void const *data, vk::DeviceSize size,
                                 vk::BufferUsageFlags usage) {
  Buffer staging(device, size, vk::BufferUsageFlagBits::eTransferSrc,
                 vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
  staging.write(data, size);

  Buffer result(device, size, usage | vk::BufferUsageFlagBits::eTransferDst, vk::MemoryPropertyFlagBits::eDeviceLocal);

  vk::raii::CommandBuffer commandCopyBuffer = device.beginSingleTimeCommands();
  commandCopyBuffer.copyBuffer(*staging.buffer, *result.buffer, vk::BufferCopy{.size = size});
  device.endSingleTimeCommands(std::move(commandCopyBuffer));

  return result;
}

void *Buffer::map() {
  if (!mapped) {
    mapped = memory.mapMemory(0, size);
  }
  return mapped;
}

void Buffer::write(void const *data, vk::DeviceSize dataSize) {
  std::memcpy(map(), data, dataSize);
}
