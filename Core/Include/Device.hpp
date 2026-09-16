#pragma once

#include <vulkan/vulkan_raii.hpp>

#include "Vertex.hpp"

constexpr uint32_t MAX_FRAMES_IN_FLIGHT = 2;

class Device {
public:
  Device() = default;
  explicit Device(vk::raii::Instance const &instance,
                  vk::raii::SurfaceKHR const &surface);

  vk::raii::PhysicalDevice const &getPhysicalDevice() const {
    return physicalDevice;
  }
  vk::raii::Device const &getDevice() const { return device; }
  vk::raii::Queue const &getQueue() const { return queue; }
  std::vector<vk::raii::CommandBuffer> const &getCommandBuffers() const {
    return commandBuffers;
  }
  vk::raii::ImageView const &getTextureImageView() const {
    return textureImageView;
  }
  vk::raii::Sampler const &getTextureSampler() const { return textureSampler; }
  vk::SampleCountFlagBits getMsaaSamples() const { return msaaSamples; }
  std::vector<Vertex> const &getVertices() const { return vertices; }
  std::vector<uint32_t> const &getIndices() const { return indices; }
  vk::raii::Buffer const &getVertexBuffer() const { return vertexBuffer; }
  vk::raii::Buffer const &getIndexBuffer() const { return indexBuffer; }
  std::vector<vk::raii::Buffer> const &getUniformBuffers() const {
    return uniformBuffers;
  }
  std::vector<void *> const &getUniformBuffersMapped() const {
    return uniformBuffersMapped;
  }

  std::pair<vk::raii::Image, vk::raii::DeviceMemory>
  createImage(uint32_t width, uint32_t height, uint32_t mipLevels,
              vk::SampleCountFlagBits numSamples, vk::Format format,
              vk::ImageTiling tiling, vk::ImageUsageFlags usage,
              vk::MemoryPropertyFlags properties) const;

private:
  vk::raii::PhysicalDevice physicalDevice = nullptr;
  vk::SampleCountFlagBits msaaSamples = vk::SampleCountFlagBits::e1;
  vk::raii::Device device = nullptr;
  uint32_t queueIndex = ~0;
  vk::raii::Queue queue = nullptr;
  vk::raii::CommandPool commandPool = nullptr;
  uint32_t mipLevels = 0;
  vk::raii::Image textureImage = nullptr;
  vk::raii::DeviceMemory textureImageMemory = nullptr;
  vk::raii::ImageView textureImageView = nullptr;
  vk::raii::Sampler textureSampler = nullptr;
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
  vk::raii::Buffer vertexBuffer = nullptr;
  vk::raii::DeviceMemory vertexBufferMemory = nullptr;
  vk::raii::Buffer indexBuffer = nullptr;
  vk::raii::DeviceMemory indexBufferMemory = nullptr;
  std::vector<vk::raii::Buffer> uniformBuffers;
  std::vector<vk::raii::DeviceMemory> uniformBuffersMemory;
  std::vector<void *> uniformBuffersMapped;
  std::vector<vk::raii::CommandBuffer> commandBuffers;

  void pickPhysicalDevice(vk::raii::Instance const &instance,
                          vk::raii::SurfaceKHR const &surface);
  vk::SampleCountFlagBits getMaxUsableSampleCount() const;
  void createLogicalDevice(vk::raii::SurfaceKHR const &surface);
  void createCommandPool();

  void createTextureImage();
  void generateMipmaps(vk::raii::CommandBuffer &commandBuffer,
                       vk::raii::Image &image, vk::Format imageFormat,
                       int32_t texWidth, int32_t texHeight,
                       uint32_t mipLevels) const;
  void createTextureImageView();
  void createTextureSampler();
  vk::raii::ImageView createImageView(vk::Image const &image, vk::Format format,
                                      vk::ImageAspectFlags aspectFlags,
                                      uint32_t mipLevels) const;
  void transitionImageLayout(vk::raii::CommandBuffer &commandBuffer,
                             const vk::raii::Image &image,
                             vk::ImageLayout oldLayout,
                             vk::ImageLayout newLayout, uint32_t mipLevels);
  void copyBufferToImage(vk::raii::CommandBuffer &commandBuffer,
                         const vk::raii::Buffer &buffer, vk::raii::Image &image,
                         uint32_t width, uint32_t height);

  void loadModel();

  std::pair<vk::raii::Buffer, vk::raii::DeviceMemory>
  createBuffer(vk::DeviceSize size, vk::BufferUsageFlags usage,
               vk::MemoryPropertyFlags properties);
  void createVertexBuffer();
  void createIndexBuffer();
  void createUniformBuffers();
  void copyBuffer(vk::raii::Buffer &srcBuffer, vk::raii::Buffer &dstBuffer,
                  vk::DeviceSize size);

  [[nodiscard]] vk::raii::CommandBuffer beginSingleTimeCommands();
  void endSingleTimeCommands(vk::raii::CommandBuffer &&commandBuffer);

  void createCommandBuffers();

  uint32_t findMemoryType(uint32_t typeFilter,
                          vk::MemoryPropertyFlags properties) const;

  bool isDeviceSuitable(vk::raii::PhysicalDevice const &physicalDevice,
                        vk::raii::SurfaceKHR const &surface);
};
