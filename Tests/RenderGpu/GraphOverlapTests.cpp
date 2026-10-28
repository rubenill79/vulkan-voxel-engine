// ADR 011 question 2, measured: does a transient pool for each frame slot let frames overlap on the GPU where one shared pool (with the
// full barrier that a reused image needs) does not? A frame is a chain of small dependent passes (a clear and a run of copies), which is
// what leaves bubbles in the pipeline for the next frame to fill. Both forms are run first under the validation layer with its
// synchronization checks, to show that neither is a hazard; the timing runs have no layer (it costs more CPU than a small frame costs the
// GPU) and print what they measure. The only thing asserted about the numbers is that the per-slot form is not slower, with room for noise.

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "Graph/Execute.hpp"
#include "GpuSupport.hpp"
#include "RHI/Instance.hpp"
#include "RHI/Validation.hpp"

using namespace rhi;
using namespace rhi::graph;

namespace {

constexpr vk::Format format = vk::Format::eR8G8B8A8Unorm;

/** A chain of `length` images: the first cleared, each next copied from the one before; the last pass is kept. */
void buildChain(Graph &graph, vk::Extent2D extent, int length, int frameNumber) {
  graph.clear();
  std::vector<ImageId> images;
  for (int i = 0; i < length; ++i) {
    images.push_back(graph.createImage("t" + std::to_string(i), ImageDesc{format, extent}));
  }
  float const level = static_cast<float>(frameNumber % 7) / 7.0f;
  graph.addPass("clear", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(images[0], AttachmentOp::clearColor(level, 0.5f, 0.25f, 1.0f));
    return RecordFunction([](PassContext &) {});
  });
  for (int i = 1; i < length; ++i) {
    bool const last = i == length - 1;
    graph.addPass("copy" + std::to_string(i), PassKind::Transfer, [&, i, last](PassBuilder &b) {
      b.readImage(images[static_cast<std::size_t>(i - 1)], Usage::TransferSrc);
      b.writeImage(images[static_cast<std::size_t>(i)], Usage::TransferDst);
      if (last) {
        b.keep();
      }
      return RecordFunction([extent, from = images[static_cast<std::size_t>(i - 1)], to = images[static_cast<std::size_t>(i)]](PassContext &context) {
        vk::ImageCopy const region{.srcSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor, .layerCount = 1},
                                   .dstSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor, .layerCount = 1},
                                   .extent = {extent.width, extent.height, 1}};
        context.commands().copyImage(context.image(from), vk::ImageLayout::eTransferSrcOptimal, context.image(to), vk::ImageLayout::eTransferDstOptimal,
                                     region);
      });
    });
  }
}

struct Result {
  double millisecondsPerFrame = 0;
  std::uint64_t validationMessages = 0;
};

/** `frames` frames of the chain; `shared` makes every frame use slot 0's images and puts a full barrier in front of each. */
Result run(Device &device, bool shared, vk::Extent2D extent, int length, int frames) {
  FrameLoop loop(device, 2);
  Executor executor(device, nullptr, ExecutorOptions{.framesInFlight = shared ? 1u : 2u, .keepFrames = 3});
  Graph graph;
  ValidationCounts const before = validationCounts();
  auto const oneFrame = [&](int number) {
    Frame frame = loop.begin();
    if (shared) {
      // The same images every frame: a frame's first use must wait for the last use of the frame before it, whatever that was.
      vk::MemoryBarrier2 const everything{.srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
                                          .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite | vk::AccessFlagBits2::eMemoryRead,
                                          .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
                                          .dstAccessMask = vk::AccessFlagBits2::eMemoryWrite | vk::AccessFlagBits2::eMemoryRead};
      frame.commands->pipelineBarrier2(vk::DependencyInfo{.memoryBarrierCount = 1, .pMemoryBarriers = &everything});
      Frame same = frame;
      same.slot = 0;
      buildChain(graph, extent, length, number);
      executor.run(graph, same);
    } else {
      buildChain(graph, extent, length, number);
      executor.run(graph, frame);
    }
    loop.submit(frame);
  };
  for (int i = 0; i < 200; ++i) {
    oneFrame(i);
  }
  loop.waitIdle();
  auto const start = std::chrono::steady_clock::now();
  for (int i = 0; i < frames; ++i) {
    oneFrame(i);
  }
  loop.waitIdle();
  Result result;
  result.millisecondsPerFrame = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / frames;
  result.validationMessages = validationCounts().total() - before.total();
  return result;
}

} // namespace

TEST_CASE("frames_of_a_pool_for_each_slot_overlap_at_least_as_well_as_frames_of_one_shared_pool_with_a_full_barrier") {
  // The two forms under the layer, short: neither makes a hazard.
  {
    InstanceOptions options;
    options.application = "engine-gpu-tests";
    options.validation = true;
    options.syncValidation = true;
    auto instance = Instance::create(options);
    if (!instance) {
      MESSAGE("skipped: ", instance.error());
      return;
    }
    DeviceOptions deviceOptions;
    auto device = Device::create(**instance, deviceOptions);
    if (!device) {
      MESSAGE("skipped: ", device.error());
      return;
    }
    for (bool const shared : {false, true}) {
      Result const checked = run(**device, shared, {640, 360}, 6, 50);
      CAPTURE(shared);
      CHECK(checked.validationMessages == 0);
    }
  }

  InstanceOptions options;
  options.application = "engine-gpu-tests";
  options.validation = false;
  auto instance = Instance::create(options);
  REQUIRE_MESSAGE(instance.has_value(), instance.error());
  DeviceOptions deviceOptions;
  auto device = Device::create(**instance, deviceOptions);
  REQUIRE_MESSAGE(device.has_value(), device.error());
  struct Case {
    vk::Extent2D extent;
    int length;
    int frames;
  };
  // Where an image lands in memory moves the speed of a copy by tens of per cent on this GPU (the same frames ran in 141 and in 182
  // microseconds at 1280 by 720 depending on what was allocated and freed before them), which has nothing to do with overlap. So each form
  // runs three times, the two alternating, and the median of the three is the figure.
  auto median = [](std::array<double, 3> values) {
    std::sort(values.begin(), values.end());
    return values[1];
  };
  double perSlotTotal = 0;
  double sharedTotal = 0;
  for (Case const &each : {Case{{160, 90}, 10, 1000}, Case{{1280, 720}, 10, 1000}, Case{{2560, 1440}, 10, 500}}) {
    std::array<double, 3> perSlot{};
    std::array<double, 3> shared{};
    for (std::size_t round = 0; round < 3; ++round) {
      perSlot[round] = run(**device, false, each.extent, each.length, each.frames).millisecondsPerFrame;
      shared[round] = run(**device, true, each.extent, each.length, each.frames).millisecondsPerFrame;
    }
    double const perSlotMedian = median(perSlot);
    double const sharedMedian = median(shared);
    perSlotTotal += perSlotMedian;
    sharedTotal += sharedMedian;
    MESSAGE(each.extent.width, "x", each.extent.height, ", a chain of ", each.length, ", ", each.frames, " frames, median of three: per slot ", perSlotMedian * 1000,
            " us a frame, one pool and a full barrier ", sharedMedian * 1000, " us (", 100.0 * (sharedMedian / perSlotMedian - 1.0), "% more)");
  }
  // Not a figure to hold the engine to (the gain is a few per cent and moves with the GPU's clocks): a guard that the pool for each slot
  // is not a loss.
  CHECK(perSlotTotal <= sharedTotal * 1.25);
}
