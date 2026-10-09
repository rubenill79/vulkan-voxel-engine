#pragma once

#include <cstdint>
#include <span>

#include <vulkan/vulkan_raii.hpp>

#include "Engine/Device.hpp"

/**
 * @brief A Vulkan buffer together with the device memory backing it.
 */
class Buffer {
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
   * @brief Get the buffer's address on the GPU (for what reads it through a pointer, or builds an acceleration structure from it).
   * @return The address; zero unless the buffer was created with the shader device address usage.
   */
  vk::DeviceAddress getAddress() const { return address; }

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
  vk::DeviceAddress address = 0;
  void *mapped = nullptr;
};
