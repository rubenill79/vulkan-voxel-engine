#include "Engine/Buffer.hpp"

#include <cstring>
#include <utility>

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
