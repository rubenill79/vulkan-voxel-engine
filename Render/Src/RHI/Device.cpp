#include "RHI/Device.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <format>
#include <optional>

#include <vk_mem_alloc.h>

#include "Assert/Assert.hpp"
#include "Logging/Log.hpp"
#include "RHI/DeviceSelection.hpp"

namespace rhi {

namespace {

logging::Channel const renderChannel{"render"};

bool hasExtension(std::vector<vk::ExtensionProperties> const &list, char const *name) {
  return std::ranges::any_of(list, [name](vk::ExtensionProperties const &p) { return std::strcmp(p.extensionName, name) == 0; });
}

/** Everything about one physical device that the choice and the log need. */
struct Inspected {
  GpuCandidate candidate;
  DeviceCaps caps;
  std::uint32_t queueFamily = 0;
};

Inspected inspect(vk::raii::PhysicalDevice &physical, vk::SurfaceKHR surface) {
  Inspected result;
  vk::PhysicalDeviceProperties const properties = physical.getProperties();
  GpuCandidate &gpu = result.candidate;
  gpu.name = properties.deviceName.data();
  gpu.type = properties.deviceType;
  gpu.apiVersion = properties.apiVersion;

  vk::PhysicalDeviceMemoryProperties const memory = physical.getMemoryProperties();
  for (std::uint32_t i = 0; i < memory.memoryHeapCount; ++i) {
    if (memory.memoryHeaps[i].flags & vk::MemoryHeapFlagBits::eDeviceLocal) {
      gpu.deviceLocalBytes = std::max<std::uint64_t>(gpu.deviceLocalBytes, memory.memoryHeaps[i].size);
    }
  }

  std::vector<vk::ExtensionProperties> const extensions = physical.enumerateDeviceExtensionProperties();
  gpu.swapchainExtension = hasExtension(extensions, VK_KHR_SWAPCHAIN_EXTENSION_NAME);

  if (gpu.apiVersion >= requiredApiVersion) {
    // The Vulkan 1.3 structures may only be asked of a device that speaks 1.3.
    auto const chain = physical.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan11Features, vk::PhysicalDeviceVulkan12Features,
                                             vk::PhysicalDeviceVulkan13Features>();
    auto const &f11 = chain.get<vk::PhysicalDeviceVulkan11Features>();
    auto const &f12 = chain.get<vk::PhysicalDeviceVulkan12Features>();
    auto const &f13 = chain.get<vk::PhysicalDeviceVulkan13Features>();
    gpu.shaderDrawParameters = f11.shaderDrawParameters == vk::True;
    gpu.dynamicRendering = f13.dynamicRendering == vk::True;
    gpu.synchronization2 = f13.synchronization2 == vk::True;
    gpu.timelineSemaphore = f12.timelineSemaphore == vk::True;
    gpu.bufferDeviceAddress = f12.bufferDeviceAddress == vk::True;
    gpu.descriptorIndexing = f12.descriptorIndexing == vk::True && f12.runtimeDescriptorArray == vk::True &&
                             f12.descriptorBindingPartiallyBound == vk::True && f12.descriptorBindingSampledImageUpdateAfterBind == vk::True &&
                             f12.shaderSampledImageArrayNonUniformIndexing == vk::True;

    vk::PhysicalDeviceFeatures const &core = chain.get<vk::PhysicalDeviceFeatures2>().features;
    result.caps.samplerAnisotropy = core.samplerAnisotropy == vk::True;
    result.caps.maxSamplerAnisotropy = result.caps.samplerAnisotropy ? properties.limits.maxSamplerAnisotropy : 1.0f;
    result.caps.multiDrawIndirect = core.multiDrawIndirect == vk::True;
    result.caps.drawIndirectFirstInstance = core.drawIndirectFirstInstance == vk::True;
    result.caps.shaderInt64 = core.shaderInt64 == vk::True;
    auto const limits = physical.getProperties2<vk::PhysicalDeviceProperties2, vk::PhysicalDeviceVulkan12Properties>();
    auto const &p12 = limits.get<vk::PhysicalDeviceVulkan12Properties>();
    result.caps.maxBindlessSampledImages =
        std::min(p12.maxPerStageDescriptorUpdateAfterBindSampledImages, p12.maxDescriptorSetUpdateAfterBindSampledImages);
    result.caps.maxBindlessSamplers = std::min(p12.maxPerStageDescriptorUpdateAfterBindSamplers, p12.maxDescriptorSetUpdateAfterBindSamplers);

    // The optional features, each asked only if its extension is listed.
    if (hasExtension(extensions, VK_KHR_RAY_QUERY_EXTENSION_NAME)) {
      auto const rayQuery = physical.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceRayQueryFeaturesKHR>();
      gpu.rayQuery = rayQuery.get<vk::PhysicalDeviceRayQueryFeaturesKHR>().rayQuery == vk::True;
    }
    if (hasExtension(extensions, VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME)) {
      auto const as = physical.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceAccelerationStructureFeaturesKHR>();
      gpu.accelerationStructure = as.get<vk::PhysicalDeviceAccelerationStructureFeaturesKHR>().accelerationStructure == vk::True;
    }
    if (hasExtension(extensions, VK_EXT_MESH_SHADER_EXTENSION_NAME)) {
      auto const mesh = physical.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceMeshShaderFeaturesEXT>();
      gpu.meshShader = mesh.get<vk::PhysicalDeviceMeshShaderFeaturesEXT>().meshShader == vk::True;
    }
  }

  // The first queue family with graphics and compute, and the first of those that also presents when there is a surface.
  std::vector<vk::QueueFamilyProperties> const families = physical.getQueueFamilyProperties();
  std::optional<std::uint32_t> any;
  std::optional<std::uint32_t> presenting;
  for (std::uint32_t i = 0; i < families.size(); ++i) {
    constexpr vk::QueueFlags both = vk::QueueFlagBits::eGraphics | vk::QueueFlagBits::eCompute;
    if ((families[i].queueFlags & both) != both) {
      continue;
    }
    if (!any) {
      any = i;
    }
    if (!presenting && surface != vk::SurfaceKHR{} && physical.getSurfaceSupportKHR(i, surface) == vk::True) {
      presenting = i;
    }
  }
  gpu.hasGraphicsComputeQueue = any.has_value();
  gpu.canPresent = presenting.has_value();
  result.queueFamily = presenting ? *presenting : any.value_or(0);
  if (result.queueFamily < families.size()) {
    result.caps.timestampValidBits = families[result.queueFamily].timestampValidBits;
  }

  // Calibrated timestamps: optional, so a GPU without them is not refused. The extension must list the device domain, which is the one used.
  if (hasExtension(extensions, VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME) &&
      physical.getDispatcher()->vkGetPhysicalDeviceCalibrateableTimeDomainsKHR != nullptr) {
    std::vector<vk::TimeDomainKHR> const domains = physical.getCalibrateableTimeDomainsKHR();
    result.caps.calibratedTimestamps = std::ranges::find(domains, vk::TimeDomainKHR::eDevice) != domains.end();
  }

  // (The core features and the update-after-bind limits of `caps` were filled in above, where the features were read.)
  result.caps.name = gpu.name;
  result.caps.type = gpu.type;
  result.caps.apiVersion = gpu.apiVersion;
  result.caps.driverVersion = properties.driverVersion;
  result.caps.deviceLocalBytes = gpu.deviceLocalBytes;
  result.caps.timestampPeriod = properties.limits.timestampPeriod;
  result.caps.rayQuery = gpu.rayQuery;
  result.caps.accelerationStructure = gpu.accelerationStructure;
  result.caps.meshShader = gpu.meshShader;
  return result;
}

} // namespace

/** What the allocator's callbacks need to count a block of device memory against its heap's category. */
struct Device::Accounting {
  std::array<memory::Category *, VK_MAX_MEMORY_HEAPS> heaps{};
  std::array<std::uint32_t, VK_MAX_MEMORY_TYPES> heapOfType{};
};

Device::Device(Instance &instance, vk::raii::PhysicalDevice physical, vk::raii::Device device, vk::raii::Queue queue, std::uint32_t queueFamily,
               DeviceCaps caps)
    : instance_(instance), physical_(std::move(physical)), device_(std::move(device)), queue_(std::move(queue)), queueFamily_(queueFamily),
      caps_(std::move(caps)) {}

Device::~Device() {
  waitIdle();
  retirer_.drain();
  if (allocator_ != nullptr) {
    vmaDestroyAllocator(allocator_);
    allocator_ = nullptr;
  }
}

void Device::waitIdle() {
  try {
    device_.waitIdle();
  } catch (vk::SystemError const &error) {
    logging::error(renderChannel, "waiting for the GPU failed: {}", error.what());
  }
}

std::expected<std::unique_ptr<Device>, std::string> Device::create(Instance &instance, DeviceOptions const &options) {
  try {
    vk::raii::PhysicalDevices physicals(instance.vulkan());
    if (physicals.empty()) {
      return std::unexpected("the Vulkan loader lists no GPU");
    }

    std::vector<Inspected> inspected;
    std::vector<GpuCandidate> candidates;
    bool const needsSurface = options.surface != vk::SurfaceKHR{};
    for (vk::raii::PhysicalDevice &physical : physicals) {
      inspected.push_back(inspect(physical, options.surface));
      candidates.push_back(inspected.back().candidate);
    }

    std::string refusals;
    for (std::size_t i = 0; i < candidates.size(); ++i) {
      if (std::optional<std::string> const missing = firstMissing(candidates[i], needsSurface)) {
        logging::info(renderChannel, "GPU {}: {}: {}", i, candidates[i].name, *missing);
        refusals += std::format("\n  {}: {}", candidates[i].name, *missing);
      } else {
        logging::info(renderChannel, "GPU {}: {} ({}, {} MiB, Vulkan {}.{}) can run the engine", i, candidates[i].name,
                      vk::to_string(candidates[i].type), candidates[i].deviceLocalBytes >> 20, VK_API_VERSION_MAJOR(candidates[i].apiVersion),
                      VK_API_VERSION_MINOR(candidates[i].apiVersion));
      }
    }
    std::optional<std::size_t> const chosen = chooseGpu(candidates, needsSurface, options.preferredGpu);
    if (!chosen) {
      return std::unexpected("no GPU can run the engine:" + refusals);
    }
    Inspected const &gpu = inspected[*chosen];
    logging::info(renderChannel, "using {}", gpu.caps.name);

    // The queue.
    float const priority = 1.0f;
    vk::DeviceQueueCreateInfo const queueInfo{.queueFamilyIndex = gpu.queueFamily, .queueCount = 1, .pQueuePriorities = &priority};

    // The features of A8, and the extensions: only the swapchain when there is a window.
    vk::PhysicalDeviceVulkan11Features features11{.shaderDrawParameters = vk::True};
    vk::PhysicalDeviceVulkan12Features features12{
        .pNext = &features11,
        .descriptorIndexing = vk::True,
        .shaderSampledImageArrayNonUniformIndexing = vk::True,
        .descriptorBindingSampledImageUpdateAfterBind = vk::True,
        .descriptorBindingPartiallyBound = vk::True,
        .runtimeDescriptorArray = vk::True,
        .timelineSemaphore = vk::True,
        .bufferDeviceAddress = vk::True,
    };
    vk::PhysicalDeviceVulkan13Features features13{.pNext = &features12, .synchronization2 = vk::True, .dynamicRendering = vk::True};
    // The core features that are only asked for when the GPU has them.
    vk::PhysicalDeviceFeatures2 features2{.pNext = &features13};
    features2.features.samplerAnisotropy = gpu.caps.samplerAnisotropy ? vk::True : vk::False;
    features2.features.multiDrawIndirect = gpu.caps.multiDrawIndirect ? vk::True : vk::False;
    features2.features.drawIndirectFirstInstance = gpu.caps.drawIndirectFirstInstance ? vk::True : vk::False;
    features2.features.shaderInt64 = gpu.caps.shaderInt64 ? vk::True : vk::False;
    std::vector<char const *> extensions;
    if (needsSurface) {
      extensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    }
    if (gpu.caps.calibratedTimestamps) {
      extensions.push_back(VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME);
    }
    vk::DeviceCreateInfo const deviceInfo{
        .pNext = &features2,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queueInfo,
        .enabledExtensionCount = static_cast<std::uint32_t>(extensions.size()),
        .ppEnabledExtensionNames = extensions.data(),
    };
    vk::raii::PhysicalDevice &physical = physicals[*chosen];
    vk::raii::Device device(physical, deviceInfo);
    vk::raii::Queue queue(device, gpu.queueFamily, 0);

    std::unique_ptr<Device> result(new Device(instance, std::move(physical), std::move(device), std::move(queue), gpu.queueFamily, gpu.caps));

    // The allocator, with a callback that counts what it takes from each heap (Docs/adr/009 section C).
    vk::PhysicalDeviceMemoryProperties const memory = result->physical_.getMemoryProperties();
    result->accounting_ = std::make_unique<Accounting>();
    result->heaps_.assign(memory.memoryHeapCount, nullptr);
    if (options.tracker != nullptr) {
      for (std::uint32_t heap = 0; heap < memory.memoryHeapCount; ++heap) {
        result->heaps_[heap] = &options.tracker->category(std::format("gpu.heap{}", heap));
        result->accounting_->heaps[heap] = result->heaps_[heap];
      }
    }
    for (std::uint32_t type = 0; type < memory.memoryTypeCount; ++type) {
      result->accounting_->heapOfType[type] = memory.memoryTypes[type].heapIndex;
    }

    VmaDeviceMemoryCallbacks callbacks{};
    callbacks.pUserData = result->accounting_.get();
    callbacks.pfnAllocate = [](VmaAllocator, std::uint32_t type, VkDeviceMemory, VkDeviceSize size, void *user) {
      auto const &accounting = *static_cast<Accounting const *>(user);
      if (memory::Category *const category = accounting.heaps[accounting.heapOfType[type]]) {
        category->note(size);
      }
    };
    callbacks.pfnFree = [](VmaAllocator, std::uint32_t type, VkDeviceMemory, VkDeviceSize size, void *user) {
      auto const &accounting = *static_cast<Accounting const *>(user);
      if (memory::Category *const category = accounting.heaps[accounting.heapOfType[type]]) {
        category->unnote(size);
      }
    };

    VmaVulkanFunctions functions{};
    functions.vkGetInstanceProcAddr = instance.vulkan().getDispatcher()->vkGetInstanceProcAddr;
    functions.vkGetDeviceProcAddr = result->device_.getDispatcher()->vkGetDeviceProcAddr;
    VmaAllocatorCreateInfo allocatorInfo{};
    allocatorInfo.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
    allocatorInfo.physicalDevice = static_cast<VkPhysicalDevice>(*result->physical_);
    allocatorInfo.device = static_cast<VkDevice>(*result->device_);
    allocatorInfo.instance = static_cast<VkInstance>(*instance.vulkan());
    allocatorInfo.vulkanApiVersion = VK_API_VERSION_1_3;
    allocatorInfo.pVulkanFunctions = &functions;
    allocatorInfo.pDeviceMemoryCallbacks = &callbacks;
    if (VkResult const created = vmaCreateAllocator(&allocatorInfo, &result->allocator_); created != VK_SUCCESS) {
      return std::unexpected(std::format("cannot make the memory allocator: {}", vk::to_string(static_cast<vk::Result>(created))));
    }
    return result;
  } catch (vk::SystemError const &error) {
    return std::unexpected(std::format("cannot make the Vulkan device: {}", error.what()));
  }
}

} // namespace rhi
