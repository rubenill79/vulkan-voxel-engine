#include "Engine/Device.hpp"

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace {

const std::vector<char const *> requiredDeviceExtension = {vk::KHRSwapchainExtensionName};

} // namespace

Device::Device(Context const &context, uint32_t maxMsaaSamples) {
  pickPhysicalDevice(context.getInstance(), context.getSurface(), maxMsaaSamples);
  createLogicalDevice(context.getSurface());
  createCommandPool();
}

void Device::pickPhysicalDevice(vk::raii::Instance const &instance, vk::raii::SurfaceKHR const &surface,
                                uint32_t maxMsaaSamples) {
  std::vector<vk::raii::PhysicalDevice> physicalDevices = instance.enumeratePhysicalDevices();
  auto const devIter = std::ranges::find_if(
      physicalDevices, [&](auto const &physicalDevice) { return isDeviceSuitable(physicalDevice, surface); });
  if (devIter == physicalDevices.end()) {
    throw std::runtime_error("failed to find a suitable GPU!");
  }
  physicalDevice = *devIter;
  msaaSamples = getMaxUsableSampleCount(maxMsaaSamples);
}

std::vector<uint32_t> Device::getSupportedSampleCounts() const {
  vk::PhysicalDeviceLimits const limits = physicalDevice.getProperties().limits;
  vk::SampleCountFlags const counts = limits.framebufferColorSampleCounts & limits.framebufferDepthSampleCounts;
  std::vector<uint32_t> supported;
  for (auto candidate : {vk::SampleCountFlagBits::e2, vk::SampleCountFlagBits::e4, vk::SampleCountFlagBits::e8,
                         vk::SampleCountFlagBits::e16, vk::SampleCountFlagBits::e32, vk::SampleCountFlagBits::e64}) {
    if (counts & candidate) {
      supported.push_back(static_cast<uint32_t>(candidate));
    }
  }
  return supported;
}

vk::SampleCountFlagBits Device::getMaxUsableSampleCount(uint32_t limit) const {
  vk::PhysicalDeviceProperties physicalDeviceProperties = physicalDevice.getProperties();

  vk::SampleCountFlags counts = physicalDeviceProperties.limits.framebufferColorSampleCounts &
                                physicalDeviceProperties.limits.framebufferDepthSampleCounts;
  // The scene is drawn into multisampled images and resolved, which needs at least two samples, so a limit of one
  // (or less) still gives two when the GPU has them.
  for (auto candidate : {vk::SampleCountFlagBits::e64, vk::SampleCountFlagBits::e32, vk::SampleCountFlagBits::e16,
                         vk::SampleCountFlagBits::e8, vk::SampleCountFlagBits::e4, vk::SampleCountFlagBits::e2}) {
    bool withinLimit = limit == 0 || static_cast<uint32_t>(candidate) <= std::max(limit, 2u);
    if ((counts & candidate) && withinLimit) {
      return candidate;
    }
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

  // Drawing triangles as lines is only for the wireframe debug view, so it is used if the GPU has it and not required.
  wireframeSupported = physicalDevice.getFeatures().fillModeNonSolid == vk::True;

  // query for Vulkan 1.3 features
  vk::StructureChain<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan11Features, vk::PhysicalDeviceVulkan13Features,
                     vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT>
      featureChain = {
          // vk::PhysicalDeviceFeatures2; the indirect draw features let one call draw many meshes
          // (shaderClipDistance lets the scene's vertex shader cut geometry off at a plane: the reflections in the water
          // are drawn without what is under the surface.)
          {.features = {.multiDrawIndirect = true,
                        .drawIndirectFirstInstance = true,
                        .fillModeNonSolid = wireframeSupported ? vk::True : vk::False,
                        .samplerAnisotropy = true,
                        .shaderClipDistance = true}},
          // (shaderDrawParameters: the sky's and the rain's vertex shaders take the vertex and instance numbers as the HLSL does, without
          // the draw's base, which the compiler works out with the draw's parameters.)
          {.shaderDrawParameters = true},                                    // vk::PhysicalDeviceVulkan11Features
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
  auto features = physicalDevice.template getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan11Features,
                                                       vk::PhysicalDeviceVulkan13Features,
                                                       vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT>();
  vk::PhysicalDeviceFeatures const &baseFeatures = features.template get<vk::PhysicalDeviceFeatures2>().features;
  bool supportsRequiredFeatures =
      baseFeatures.samplerAnisotropy && baseFeatures.multiDrawIndirect && baseFeatures.drawIndirectFirstInstance &&
      baseFeatures.shaderClipDistance && features.template get<vk::PhysicalDeviceVulkan11Features>().shaderDrawParameters &&
      features.template get<vk::PhysicalDeviceVulkan13Features>().dynamicRendering &&
      features.template get<vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT>().extendedDynamicState;

  // Return true if the physicalDevice meets all the criteria
  return supportsVulkan1_3 && supportsGraphicsAndPresent && supportsAllRequiredExtensions && supportsRequiredFeatures;
}
