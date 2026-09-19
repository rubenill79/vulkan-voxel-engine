module;

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

export module Engine.Device;

import Engine.Context;

namespace {

const std::vector<char const *> requiredDeviceExtension = {vk::KHRSwapchainExtensionName};

} // namespace

/**
 * @brief Wraps the physical/logical Vulkan device, its queue and its command pool.
 *
 * Deliberately holds no scene content (meshes, textures, uniforms): it only exposes what any
 * GPU resource needs to be created and submitted.
 */
export class Device {
public:
  /**
   * @brief Pick a suitable GPU and create the logical device, queue and command pool on it.
   * @param context The Vulkan instance/surface the device must be able to present to.
   */
  explicit Device(Context const &context);

  /**
   * @brief Get the selected physical device.
   * @return The physical device.
   */
  vk::raii::PhysicalDevice const &getPhysicalDevice() const { return physicalDevice; }

  /**
   * @brief Get the logical device.
   * @return The logical device.
   */
  vk::raii::Device const &getDevice() const { return device; }

  /**
   * @brief Get the queue used for both graphics and presentation.
   * @return The queue.
   */
  vk::raii::Queue const &getQueue() const { return queue; }

  /**
   * @brief Get the command pool command buffers are allocated from.
   * @return The command pool.
   */
  vk::raii::CommandPool const &getCommandPool() const { return commandPool; }

  /**
   * @brief Get the highest sample count usable for both color and depth attachments.
   * @return The MSAA sample count.
   */
  vk::SampleCountFlagBits getMsaaSamples() const { return msaaSamples; }

  /**
   * @brief Find a memory type index matching a type filter and property flags.
   * @param typeFilter Bitmask of acceptable memory types (from the resource's memory requirements).
   * @param properties The memory properties the type must have.
   * @return The memory type index.
   */
  uint32_t findMemoryType(uint32_t typeFilter, vk::MemoryPropertyFlags properties) const;

  /**
   * @brief Allocate and begin a one-time-submit command buffer.
   * @return The command buffer, already in the recording state.
   */
  [[nodiscard]] vk::raii::CommandBuffer beginSingleTimeCommands() const;

  /**
   * @brief End, submit and wait for a command buffer from beginSingleTimeCommands().
   * @param commandBuffer The command buffer to finish.
   */
  void endSingleTimeCommands(vk::raii::CommandBuffer &&commandBuffer) const;

  /**
   * @brief Block until the device has finished all submitted work.
   */
  void waitIdle() const { device.waitIdle(); }

private:
  vk::raii::PhysicalDevice physicalDevice = nullptr;
  vk::SampleCountFlagBits msaaSamples = vk::SampleCountFlagBits::e1;
  vk::raii::Device device = nullptr;
  uint32_t queueIndex = ~0;
  vk::raii::Queue queue = nullptr;
  vk::raii::CommandPool commandPool = nullptr;

  void pickPhysicalDevice(vk::raii::Instance const &instance, vk::raii::SurfaceKHR const &surface);
  vk::SampleCountFlagBits getMaxUsableSampleCount() const;
  void createLogicalDevice(vk::raii::SurfaceKHR const &surface);
  void createCommandPool();

  static bool isDeviceSuitable(vk::raii::PhysicalDevice const &physicalDevice, vk::raii::SurfaceKHR const &surface);
};

Device::Device(Context const &context) {
  pickPhysicalDevice(context.getInstance(), context.getSurface());
  createLogicalDevice(context.getSurface());
  createCommandPool();
}

void Device::pickPhysicalDevice(vk::raii::Instance const &instance, vk::raii::SurfaceKHR const &surface) {
  std::vector<vk::raii::PhysicalDevice> physicalDevices = instance.enumeratePhysicalDevices();
  auto const devIter = std::ranges::find_if(
      physicalDevices, [&](auto const &physicalDevice) { return isDeviceSuitable(physicalDevice, surface); });
  if (devIter == physicalDevices.end()) {
    throw std::runtime_error("failed to find a suitable GPU!");
  }
  physicalDevice = *devIter;
  msaaSamples = getMaxUsableSampleCount();
}

vk::SampleCountFlagBits Device::getMaxUsableSampleCount() const {
  vk::PhysicalDeviceProperties physicalDeviceProperties = physicalDevice.getProperties();

  vk::SampleCountFlags counts = physicalDeviceProperties.limits.framebufferColorSampleCounts &
                                physicalDeviceProperties.limits.framebufferDepthSampleCounts;
  if (counts & vk::SampleCountFlagBits::e64) {
    return vk::SampleCountFlagBits::e64;
  }
  if (counts & vk::SampleCountFlagBits::e32) {
    return vk::SampleCountFlagBits::e32;
  }
  if (counts & vk::SampleCountFlagBits::e16) {
    return vk::SampleCountFlagBits::e16;
  }
  if (counts & vk::SampleCountFlagBits::e8) {
    return vk::SampleCountFlagBits::e8;
  }
  if (counts & vk::SampleCountFlagBits::e4) {
    return vk::SampleCountFlagBits::e4;
  }
  if (counts & vk::SampleCountFlagBits::e2) {
    return vk::SampleCountFlagBits::e2;
  }

  return vk::SampleCountFlagBits::e1;
}

void Device::createLogicalDevice(vk::raii::SurfaceKHR const &surface) {
  // find the index of the first queue family that supports graphics
  std::vector<vk::QueueFamilyProperties> queueFamilyProperties = physicalDevice.getQueueFamilyProperties();

  // get the first index into queueFamilyProperties which supports both graphics and present
  for (uint32_t qfpIndex = 0; qfpIndex < queueFamilyProperties.size(); qfpIndex++) {
    if ((queueFamilyProperties[qfpIndex].queueFlags & vk::QueueFlagBits::eGraphics) &&
        physicalDevice.getSurfaceSupportKHR(qfpIndex, *surface)) {
      // found a queue family that supports both graphics and present
      queueIndex = qfpIndex;
      break;
    }
  }
  if (queueIndex == ~0) {
    throw std::runtime_error("Could not find a queue for graphics and present -> terminating");
  }

  // query for Vulkan 1.3 features
  vk::StructureChain<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan13Features,
                     vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT>
      featureChain = {
          {.features = {.samplerAnisotropy = true}},                         // vk::PhysicalDeviceFeatures2
          {.synchronization2 = true, .dynamicRendering = true},              // vk::PhysicalDeviceVulkan13Features
          {.extendedDynamicState = true}                                     // vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT
      };

  // create a Device
  float queuePriority = 0.5f;
  vk::DeviceQueueCreateInfo deviceQueueCreateInfo{
      .queueFamilyIndex = queueIndex, .queueCount = 1, .pQueuePriorities = &queuePriority};
  vk::DeviceCreateInfo deviceCreateInfo{.pNext = &featureChain.get<vk::PhysicalDeviceFeatures2>(),
                                        .queueCreateInfoCount = 1,
                                        .pQueueCreateInfos = &deviceQueueCreateInfo,
                                        .enabledExtensionCount = static_cast<uint32_t>(requiredDeviceExtension.size()),
                                        .ppEnabledExtensionNames = requiredDeviceExtension.data()};

  device = vk::raii::Device(physicalDevice, deviceCreateInfo);
  queue = vk::raii::Queue(device, queueIndex, 0);
}

void Device::createCommandPool() {
  vk::CommandPoolCreateInfo poolInfo{.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer,
                                     .queueFamilyIndex = queueIndex};
  commandPool = vk::raii::CommandPool(device, poolInfo);
}

uint32_t Device::findMemoryType(uint32_t typeFilter, vk::MemoryPropertyFlags properties) const {
  vk::PhysicalDeviceMemoryProperties memProperties = physicalDevice.getMemoryProperties();

  for (uint32_t i = 0; i < memProperties.memoryTypeCount; i++) {
    if ((typeFilter & (1 << i)) && (memProperties.memoryTypes[i].propertyFlags & properties) == properties) {
      return i;
    }
  }

  throw std::runtime_error("failed to find suitable memory type!");
}

vk::raii::CommandBuffer Device::beginSingleTimeCommands() const {
  vk::CommandBufferAllocateInfo allocInfo{
      .commandPool = commandPool, .level = vk::CommandBufferLevel::ePrimary, .commandBufferCount = 1};
  vk::raii::CommandBuffer commandBuffer = std::move(vk::raii::CommandBuffers(device, allocInfo).front());

  vk::CommandBufferBeginInfo beginInfo{.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit};
  commandBuffer.begin(beginInfo);

  return commandBuffer;
}

void Device::endSingleTimeCommands(vk::raii::CommandBuffer &&commandBuffer) const {
  commandBuffer.end();

  vk::SubmitInfo submitInfo{.commandBufferCount = 1, .pCommandBuffers = &*commandBuffer};
  queue.submit(submitInfo, nullptr);
  queue.waitIdle();
}

bool Device::isDeviceSuitable(vk::raii::PhysicalDevice const &physicalDevice, vk::raii::SurfaceKHR const &surface) {
  // Check if the physicalDevice supports the Vulkan 1.3 API version
  bool supportsVulkan1_3 = physicalDevice.getProperties().apiVersion >= VK_API_VERSION_1_3;

  // Check if any of the queue families support both graphics and presentation to our surface
  auto queueFamilies = physicalDevice.getQueueFamilyProperties();
  uint32_t qfpIndex = 0;
  bool supportsGraphicsAndPresent =
      std::ranges::any_of(queueFamilies, [&physicalDevice, &surface, &qfpIndex](auto const &qfp) {
        bool const suitable =
            (qfp.queueFlags & vk::QueueFlagBits::eGraphics) && physicalDevice.getSurfaceSupportKHR(qfpIndex, *surface);
        qfpIndex++;
        return suitable;
      });

  // Check if all required physicalDevice extensions are available
  auto availableDeviceExtensions = physicalDevice.enumerateDeviceExtensionProperties();
  bool supportsAllRequiredExtensions =
      std::ranges::all_of(requiredDeviceExtension, [&availableDeviceExtensions](auto const &requiredDeviceExtension) {
        return std::ranges::any_of(availableDeviceExtensions,
                                   [requiredDeviceExtension](auto const &availableDeviceExtension) {
                                     return strcmp(availableDeviceExtension.extensionName, requiredDeviceExtension) ==
                                            0;
                                   });
      });

  // Check if the physicalDevice supports the required features
  auto features = physicalDevice.template getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan13Features,
                                                       vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT>();
  bool supportsRequiredFeatures =
      features.template get<vk::PhysicalDeviceFeatures2>().features.samplerAnisotropy &&
      features.template get<vk::PhysicalDeviceVulkan13Features>().dynamicRendering &&
      features.template get<vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT>().extendedDynamicState;

  // Return true if the physicalDevice meets all the criteria
  return supportsVulkan1_3 && supportsGraphicsAndPresent && supportsAllRequiredExtensions && supportsRequiredFeatures;
}
