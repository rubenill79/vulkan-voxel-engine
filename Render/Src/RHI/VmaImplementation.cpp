// The one translation unit that holds the Vulkan Memory Allocator's implementation (Docs/adr/009-graphics-foundation.md,
// section C). Its entry points are loaded through vkGetInstanceProcAddr and vkGetDeviceProcAddr, which Device.cpp hands over,
// because the engine does not link the Vulkan loader's functions. The compile options of this file turn warnings off (Render's
// CMakeLists.txt): the library is not ours.
#define VMA_STATIC_VULKAN_FUNCTIONS 0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 1
#define VMA_IMPLEMENTATION
#include <vk_mem_alloc.h>
