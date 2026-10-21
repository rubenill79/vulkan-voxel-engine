#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "RHI/DeviceSelection.hpp"

using namespace rhi;

namespace {

GpuCandidate capable(std::string name, vk::PhysicalDeviceType type, std::uint64_t gigabytes) {
  GpuCandidate gpu;
  gpu.name = std::move(name);
  gpu.type = type;
  gpu.apiVersion = VK_API_VERSION_1_3;
  gpu.deviceLocalBytes = gigabytes << 30;
  gpu.shaderDrawParameters = gpu.dynamicRendering = gpu.synchronization2 = gpu.timelineSemaphore = gpu.bufferDeviceAddress = gpu.descriptorIndexing = true;
  gpu.hasGraphicsComputeQueue = gpu.swapchainExtension = gpu.canPresent = true;
  return gpu;
}

} // namespace

TEST_CASE("a_capable_device_lacks_nothing_and_each_missing_requirement_is_the_one_reported") {
  GpuCandidate const good = capable("good", vk::PhysicalDeviceType::eDiscreteGpu, 8);
  CHECK_FALSE(firstMissing(good, true).has_value());
  CHECK_FALSE(firstMissing(good, false).has_value());

  auto lacking = [&](auto &&remove) {
    GpuCandidate gpu = good;
    remove(gpu);
    return firstMissing(gpu, true);
  };
  CHECK(lacking([](GpuCandidate &g) { g.apiVersion = VK_API_VERSION_1_2; })->contains("1.2"));
  CHECK(lacking([](GpuCandidate &g) { g.shaderDrawParameters = false; })->contains("draw parameters"));
  CHECK(lacking([](GpuCandidate &g) { g.dynamicRendering = false; })->contains("dynamic rendering"));
  CHECK(lacking([](GpuCandidate &g) { g.synchronization2 = false; })->contains("synchronization2"));
  CHECK(lacking([](GpuCandidate &g) { g.timelineSemaphore = false; })->contains("timeline"));
  CHECK(lacking([](GpuCandidate &g) { g.bufferDeviceAddress = false; })->contains("device address"));
  CHECK(lacking([](GpuCandidate &g) { g.descriptorIndexing = false; })->contains("descriptor indexing"));
  CHECK(lacking([](GpuCandidate &g) { g.hasGraphicsComputeQueue = false; })->contains("graphics and compute"));
  CHECK(lacking([](GpuCandidate &g) { g.swapchainExtension = false; })->contains("VK_KHR_swapchain"));
  CHECK(lacking([](GpuCandidate &g) { g.canPresent = false; })->contains("present"));
}

TEST_CASE("a_device_for_offscreen_work_needs_neither_the_swapchain_extension_nor_a_presenting_queue") {
  GpuCandidate gpu = capable("offscreen", vk::PhysicalDeviceType::eDiscreteGpu, 8);
  gpu.swapchainExtension = false;
  gpu.canPresent = false;
  CHECK(firstMissing(gpu, true).has_value());
  CHECK_FALSE(firstMissing(gpu, false).has_value());
  // Everything else is still asked for.
  gpu.timelineSemaphore = false;
  CHECK(firstMissing(gpu, false).has_value());
}

TEST_CASE("the_oldest_api_version_that_will_do_is_1_3_whatever_the_patch_level") {
  GpuCandidate gpu = capable("versions", vk::PhysicalDeviceType::eDiscreteGpu, 8);
  gpu.apiVersion = VK_MAKE_API_VERSION(0, 1, 3, 0);
  CHECK_FALSE(firstMissing(gpu, false).has_value());
  gpu.apiVersion = VK_MAKE_API_VERSION(0, 1, 4, 351);
  CHECK_FALSE(firstMissing(gpu, false).has_value());
  gpu.apiVersion = VK_MAKE_API_VERSION(0, 1, 2, 999);
  CHECK(firstMissing(gpu, false).has_value());
  gpu.apiVersion = VK_MAKE_API_VERSION(0, 2, 0, 0);
  CHECK_FALSE(firstMissing(gpu, false).has_value());
}

TEST_CASE("devices_are_ranked_by_kind_first_and_by_local_memory_among_the_same_kind") {
  auto const s = [](vk::PhysicalDeviceType type, std::uint64_t gigabytes) { return score(capable("x", type, gigabytes)); };
  // A discrete card with little memory still beats an integrated one with a lot (shared memory is counted as local on those).
  CHECK(s(vk::PhysicalDeviceType::eDiscreteGpu, 1) > s(vk::PhysicalDeviceType::eIntegratedGpu, 64));
  CHECK(s(vk::PhysicalDeviceType::eIntegratedGpu, 1) > s(vk::PhysicalDeviceType::eVirtualGpu, 64));
  CHECK(s(vk::PhysicalDeviceType::eVirtualGpu, 1) > s(vk::PhysicalDeviceType::eCpu, 64));
  CHECK(s(vk::PhysicalDeviceType::eCpu, 1) > s(vk::PhysicalDeviceType::eOther, 64));
  CHECK(s(vk::PhysicalDeviceType::eDiscreteGpu, 12) > s(vk::PhysicalDeviceType::eDiscreteGpu, 8));
  CHECK(s(vk::PhysicalDeviceType::eOther, 0) == 0);
  CHECK(s(vk::PhysicalDeviceType::eDiscreteGpu, 8) == (std::int64_t{4} << 40) + 8192);
  CHECK(s(vk::PhysicalDeviceType::eIntegratedGpu, 8) == (std::int64_t{3} << 40) + 8192);
}

TEST_CASE("the_best_capable_device_is_chosen_and_one_that_cannot_run_the_engine_never_is") {
  std::vector<GpuCandidate> gpus;
  gpus.push_back(capable("integrated", vk::PhysicalDeviceType::eIntegratedGpu, 16)); // the loader lists it first, on a laptop
  gpus.push_back(capable("small discrete", vk::PhysicalDeviceType::eDiscreteGpu, 4));
  gpus.push_back(capable("big discrete", vk::PhysicalDeviceType::eDiscreteGpu, 12));
  CHECK(chooseGpu(gpus, true, "") == 2);

  // The best card is too old: the next best.
  gpus[2].apiVersion = VK_API_VERSION_1_2;
  CHECK(chooseGpu(gpus, true, "") == 1);

  // Equal devices: the first.
  std::vector<GpuCandidate> twins;
  twins.push_back(capable("twin", vk::PhysicalDeviceType::eDiscreteGpu, 8));
  twins.push_back(capable("twin #2", vk::PhysicalDeviceType::eDiscreteGpu, 8));
  CHECK(chooseGpu(twins, false, "") == 0);

  CHECK_FALSE(chooseGpu({}, false, "").has_value());
  gpus[0].dynamicRendering = gpus[1].dynamicRendering = false;
  CHECK_FALSE(chooseGpu(gpus, true, "").has_value());
}

TEST_CASE("a_device_asked_for_by_name_is_chosen_if_it_can_run_the_engine_and_the_best_one_otherwise") {
  std::vector<GpuCandidate> gpus;
  gpus.push_back(capable("integrated", vk::PhysicalDeviceType::eIntegratedGpu, 16));
  gpus.push_back(capable("discrete", vk::PhysicalDeviceType::eDiscreteGpu, 8));
  CHECK(chooseGpu(gpus, true, "integrated") == 0);
  CHECK(chooseGpu(gpus, true, "discrete") == 1);
  CHECK(chooseGpu(gpus, true, "no such card") == 1);
  // The name matches a card that cannot present to the window: not that one.
  gpus[0].canPresent = false;
  CHECK(chooseGpu(gpus, true, "integrated") == 1);
  CHECK(chooseGpu(gpus, false, "integrated") == 0);
}
