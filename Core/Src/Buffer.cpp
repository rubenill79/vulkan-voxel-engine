#include "Engine/Buffer.hpp"

#include <cstring>
#include <utility>

Buffer::Buffer(Device const &device, vk::DeviceSize size, vk::BufferUsageFlags usage,
               vk::MemoryPropertyFlags properties)
    : size(size) {
  vk::BufferCreateInfo bufferInfo{.size = size, .usage = usage, .sharingMode = vk::SharingMode::eExclusive};
  buffer = vk::raii::Buffer(device.getDevice(), bufferInfo);
  vk::MemoryRequirements memRequirements = buffer.getMemoryRequirements();
  // (Memory the CPU reads must be cached: a read of what the GPU wrote from the other kind is a trip over the bus for every few bytes. If the device has no such
  // type, the buffer is in the memory it would have had.)
  uint32_t memoryType = 0;
  try {
    memoryType = device.findMemoryType(memRequirements.memoryTypeBits, properties);
  } catch (std::runtime_error const &) {
    if (!(properties & vk::MemoryPropertyFlagBits::eHostCached)) {
      throw;
    }
    memoryType = device.findMemoryType(memRequirements.memoryTypeBits, properties & ~vk::MemoryPropertyFlagBits::eHostCached);
  }
  // A buffer whose address is taken (by an acceleration structure build, or a shader) needs its memory allocated for it.
  vk::StructureChain<vk::MemoryAllocateInfo, vk::MemoryAllocateFlagsInfo> allocChain{
      {.allocationSize = memRequirements.size, .memoryTypeIndex = memoryType},
      {.flags = vk::MemoryAllocateFlagBits::eDeviceAddress}};
  if (!(usage & vk::BufferUsageFlagBits::eShaderDeviceAddress)) {
    allocChain.unlink<vk::MemoryAllocateFlagsInfo>();
  }
  memory = vk::raii::DeviceMemory(device.getDevice(), allocChain.get<vk::MemoryAllocateInfo>());
  buffer.bindMemory(*memory, 0);
  if (usage & vk::BufferUsageFlagBits::eShaderDeviceAddress) {
    address = device.getDevice().getBufferAddress(vk::BufferDeviceAddressInfo{.buffer = *buffer});
  }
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
