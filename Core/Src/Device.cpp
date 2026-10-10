#include "Engine/Device.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

const std::vector<char const *> requiredDeviceExtension = {vk::KHRSwapchainExtensionName};

// How much a kind of GPU is preferred when none is asked for (lower is better): a discrete GPU is the fast one of a laptop that has two, and
// the others follow. The loader's own order can't be used for this: on a laptop it often lists the integrated GPU first.
int gpuRank(vk::PhysicalDeviceType type) {
  switch (type) {
  case vk::PhysicalDeviceType::eDiscreteGpu:
    return 0;
  case vk::PhysicalDeviceType::eIntegratedGpu:
    return 1;
  case vk::PhysicalDeviceType::eVirtualGpu:
    return 2;
  case vk::PhysicalDeviceType::eCpu:
    return 3;
  default:
    return 4;
  }
}

} // namespace

Device::Device(Context const &context, uint32_t maxMsaaSamples, bool allowRayTracing, std::string const &preferredGpu) {
  pickPhysicalDevice(context.getInstance(), context.getSurface(), maxMsaaSamples, preferredGpu);
  createLogicalDevice(context.getSurface(), allowRayTracing);
  createCommandPool();
}

// Whether the GPU has what ray queries need: the two extensions (and the one the acceleration structure one depends on), and their features, with buffer
// device addresses (the acceleration structures are built from the meshes' buffers, and the shaders read the triangles they hit through addresses) and 64-bit
// integers (which an address is).
bool Device::deviceHasRayTracing() const {
  auto const available = physicalDevice.enumerateDeviceExtensionProperties();
  for (char const *name : {vk::KHRAccelerationStructureExtensionName, vk::KHRRayQueryExtensionName, vk::KHRDeferredHostOperationsExtensionName}) {
    bool found = std::ranges::any_of(available, [name](auto const &extension) { return strcmp(extension.extensionName, name) == 0; });
    if (!found) {
      return false;
    }
  }
  auto const features = physicalDevice.template getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan12Features,
                                                             vk::PhysicalDeviceAccelerationStructureFeaturesKHR, vk::PhysicalDeviceRayQueryFeaturesKHR>();
  return features.template get<vk::PhysicalDeviceFeatures2>().features.shaderInt64 == vk::True &&
         features.template get<vk::PhysicalDeviceVulkan12Features>().bufferDeviceAddress == vk::True &&
         features.template get<vk::PhysicalDeviceAccelerationStructureFeaturesKHR>().accelerationStructure == vk::True &&
         features.template get<vk::PhysicalDeviceRayQueryFeaturesKHR>().rayQuery == vk::True;
}

void Device::pickPhysicalDevice(vk::raii::Instance const &instance, vk::raii::SurfaceKHR const &surface,
                                uint32_t maxMsaaSamples, std::string const &preferredGpu) {
  std::vector<vk::raii::PhysicalDevice> physicalDevices = instance.enumeratePhysicalDevices();
  gpus.clear();
  std::vector<std::string> driverNames;
  for (vk::raii::PhysicalDevice const &candidate : physicalDevices) {
    vk::PhysicalDeviceProperties const properties = candidate.getProperties();
    std::string name(properties.deviceName.data());
    while (!name.empty() && std::isspace(static_cast<unsigned char>(name.back()))) {
      name.pop_back();
    }
    // Two cards of one model have one name: the later ones get a number after it (in the order the loader lists them in), so that a name says which card is meant.
    auto const sameBefore = std::ranges::count(driverNames, name);
    driverNames.push_back(name);
    if (sameBefore > 0) {
      name += " #" + std::to_string(sameBefore + 1);
    }
    gpus.push_back({std::move(name), properties.deviceType, isDeviceSuitable(candidate, surface)});
  }

  // Without a choice: the best kind of GPU among those that can run the engine (the first of them if two are of the same kind).
  std::optional<std::size_t> automatic;
  for (std::size_t i = 0; i < gpus.size(); ++i) {
    if (gpus[i].suitable && (!automatic || gpuRank(gpus[i].type) < gpuRank(gpus[*automatic].type))) {
      automatic = i;
    }
  }
  if (!automatic) {
    throw std::runtime_error("failed to find a suitable GPU!");
  }
  automaticGpuIndex = *automatic;
  gpuIndex = automaticGpuIndex;

  if (!preferredGpu.empty()) {
    auto const wanted = std::ranges::find_if(gpus, [&](GpuInfo const &gpu) { return gpu.suitable && gpu.name == preferredGpu; });
    if (wanted != gpus.end()) {
      gpuIndex = static_cast<std::size_t>(wanted - gpus.begin());
    } else {
      // (a GPU taken out of the machine, or a setting edited: the game still starts)
      std::cerr << "GPU \"" << preferredGpu << "\" is not available here, using \"" << gpus[gpuIndex].name << "\" instead" << std::endl;
    }
  }
  physicalDevice = physicalDevices[gpuIndex];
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

void Device::createLogicalDevice(vk::raii::SurfaceKHR const &surface, bool allowRayTracing) {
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

  // Drawing as many commands as a number the GPU wrote says is for the draws the GPU makes itself, and is used if the GPU has it.
  drawIndirectCountSupported =
      physicalDevice.template getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan12Features>()
          .template get<vk::PhysicalDeviceVulkan12Features>()
          .drawIndirectCount == vk::True;

  // Ray queries are used if the GPU has them (the features are asked for only then: a device made with a feature it lacks fails).
  rayTracingSupported = allowRayTracing && deviceHasRayTracing();

  // query for Vulkan 1.3 features
  vk::StructureChain<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan11Features, vk::PhysicalDeviceVulkan12Features,
                     vk::PhysicalDeviceVulkan13Features, vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT,
                     vk::PhysicalDeviceAccelerationStructureFeaturesKHR, vk::PhysicalDeviceRayQueryFeaturesKHR>
      featureChain = {
          // vk::PhysicalDeviceFeatures2; the indirect draw features let one call draw many meshes
          // (shaderClipDistance lets the scene's vertex shader cut geometry off at a plane: the reflections in the water
          // are drawn without what is under the surface; shaderInt64 is for the addresses of the triangles a ray hits.)
          {.features = {.multiDrawIndirect = true,
                        .drawIndirectFirstInstance = true,
                        .fillModeNonSolid = wireframeSupported ? vk::True : vk::False,
                        .samplerAnisotropy = true,
                        .shaderClipDistance = true,
                        .shaderInt64 = rayTracingSupported ? vk::True : vk::False}},
          // (shaderDrawParameters: the sky's and the rain's vertex shaders take the vertex and instance numbers as the HLSL does, without
          // the draw's base, which the compiler works out with the draw's parameters.)
          {.shaderDrawParameters = true},                                    // vk::PhysicalDeviceVulkan11Features
          {.drawIndirectCount = drawIndirectCountSupported ? vk::True : vk::False,
           .bufferDeviceAddress = rayTracingSupported ? vk::True : vk::False}, // vk::PhysicalDeviceVulkan12Features
          {.synchronization2 = true, .dynamicRendering = true},              // vk::PhysicalDeviceVulkan13Features
          {.extendedDynamicState = true},                                    // vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT
          {.accelerationStructure = vk::True},                               // vk::PhysicalDeviceAccelerationStructureFeaturesKHR
          {.rayQuery = vk::True}                                             // vk::PhysicalDeviceRayQueryFeaturesKHR
      };
  if (!rayTracingSupported) {
    featureChain.unlink<vk::PhysicalDeviceAccelerationStructureFeaturesKHR>();
    featureChain.unlink<vk::PhysicalDeviceRayQueryFeaturesKHR>();
  }
  std::vector<char const *> extensions = requiredDeviceExtension;
  if (rayTracingSupported) {
    extensions.push_back(vk::KHRAccelerationStructureExtensionName);
    extensions.push_back(vk::KHRRayQueryExtensionName);
    extensions.push_back(vk::KHRDeferredHostOperationsExtensionName);
    scratchAlignment = std::max<vk::DeviceSize>(
        physicalDevice.template getProperties2<vk::PhysicalDeviceProperties2, vk::PhysicalDeviceAccelerationStructurePropertiesKHR>()
            .template get<vk::PhysicalDeviceAccelerationStructurePropertiesKHR>()
            .minAccelerationStructureScratchOffsetAlignment,
        vk::DeviceSize{1});
  }

  // create a Device
  float queuePriority = 0.5f;
  vk::DeviceQueueCreateInfo deviceQueueCreateInfo{
      .queueFamilyIndex = queueIndex, .queueCount = 1, .pQueuePriorities = &queuePriority};
  vk::DeviceCreateInfo deviceCreateInfo{.pNext = &featureChain.get<vk::PhysicalDeviceFeatures2>(),
                                        .queueCreateInfoCount = 1,
                                        .pQueueCreateInfos = &deviceQueueCreateInfo,
                                        .enabledExtensionCount = static_cast<uint32_t>(extensions.size()),
                                        .ppEnabledExtensionNames = extensions.data()};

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
