#pragma once

#include <memory>
#include <string>

#include <doctest/doctest.h>

#include "Logging/Log.hpp"
#include "Memory/Tracker.hpp"
#include "RHI/Device.hpp"
#include "RHI/Instance.hpp"
#include "RHI/Validation.hpp"

/**
 * @file
 * What the GPU tests share (Docs/adr/009-graphics-foundation.md, section G). They need a Vulkan GPU, run only when the build was
 * configured with -DENGINE_GPU_TESTS=ON (`ctest -L gpu`), and open no window: a device made for no surface, images drawn to and
 * read back. A machine with no usable GPU makes each test say `skipped` and return.
 */
namespace gpu {

/**
 * @brief An instance with the validation layer (when the machine has it), a device, and a tracker for the memory heaps, made for one
 * test. The log lines of the validation channel are kept, so a test that sees a message can show it.
 */
class World {
public:
  World() {
    logging::addSink(sink);
    rhi::InstanceOptions options;
    options.application = "engine-gpu-tests";
    options.validation = true;
    options.syncValidation = true; // a hazard between two commands is a validation message, so every test below checks for it too
    auto made = rhi::Instance::create(options);
    if (!made) {
      skipReason = made.error();
      return;
    }
    instance = std::move(*made);
    rhi::DeviceOptions deviceOptions;
    deviceOptions.tracker = &tracker;
    auto created = rhi::Device::create(*instance, deviceOptions);
    if (!created) {
      skipReason = created.error();
      return;
    }
    device = std::move(*created);
    before = rhi::validationCounts();
  }

  ~World() { logging::removeSink(sink.get()); }
  World(World const &) = delete;
  World &operator=(World const &) = delete;

  bool ok() const noexcept { return device != nullptr; }

  /** @brief How many warnings and errors the validation layer has written since the world was made. */
  std::uint64_t validationMessages() const { return rhi::validationCounts().total() - before.total(); }

  /** @brief The lines of the validation channel, for a failure message. */
  std::string validationText() const {
    std::string text;
    for (auto const &entry : sink->entries()) {
      if (entry.channel == "vulkan.validation" && entry.level >= logging::Level::Warning) {
        text += entry.message + "\n";
      }
    }
    return text;
  }

  /**
   * @brief The bytes counted by the heap categories `gpu.heapN`, all heaps together: what the allocator holds from the GPU, which
   * includes the empty block it keeps for the next allocation. It is exactly zero only once the device is gone (`device.reset()`).
   */
  std::uint64_t gpuHeapBytes() const {
    std::uint64_t total = 0;
    for (memory::CategoryStats const &category : tracker.snapshot()) {
      if (category.name.starts_with("gpu.heap")) {
        total += category.liveBytes;
      }
    }
    return total;
  }

  std::shared_ptr<logging::MemorySink> sink = std::make_shared<logging::MemorySink>(256);
  memory::Tracker tracker;
  // Destroyed first: the device, then the instance it was made from.
  std::unique_ptr<rhi::Instance> instance;
  std::unique_ptr<rhi::Device> device;
  rhi::ValidationCounts before;
  std::string skipReason;
};

} // namespace gpu

/** Starts a GPU test: the world, or `skipped` and a return when this machine has no usable GPU. */
#define GPU_WORLD(name)                                              \
  gpu::World name;                                                   \
  if (!name.ok()) {                                                  \
    MESSAGE("skipped: no usable GPU here: ", name.skipReason);       \
    return;                                                          \
  }
