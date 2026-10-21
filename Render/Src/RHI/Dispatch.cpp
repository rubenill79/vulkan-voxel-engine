// The one place that defines the storage of Vulkan-Hpp's default dynamic dispatcher (VULKAN_HPP_DISPATCH_LOADER_DYNAMIC is set for
// the whole of Render). The engine calls Vulkan through the vk::raii classes, which carry their own dispatchers; this exists
// because the non-raii classes name the default one in their signatures, so the program does not link without it.
#include <vulkan/vulkan.hpp>

VULKAN_HPP_DEFAULT_DISPATCH_LOADER_DYNAMIC_STORAGE
