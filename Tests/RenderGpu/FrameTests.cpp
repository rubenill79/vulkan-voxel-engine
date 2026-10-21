// The device, the frame loop, the allocator and the retirement of resources on a real GPU, drawing to an offscreen image: no window,
// no presentation. Each test ends by asking the validation layer's channel whether it said anything.

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <string>

#include <doctest/doctest.h>

#include "GpuSupport.hpp"
#include "RHI/Barriers.hpp"
#include "RHI/Frames.hpp"
#include "RHI/Offscreen.hpp"
#include "RHI/Resources.hpp"

using namespace rhi;

TEST_CASE("a_device_with_no_surface_has_the_features_the_engine_requires_and_counts_its_heaps") {
  GPU_WORLD(world);
  DeviceCaps const &caps = world.device->caps();
  INFO("GPU: ", caps.name);
  CHECK_FALSE(caps.name.empty());
  CHECK(caps.apiVersion >= VK_API_VERSION_1_3);
  CHECK(caps.deviceLocalBytes > 0);
  CHECK(world.device->heapCount() > 0);
  for (std::uint32_t heap = 0; heap < world.device->heapCount(); ++heap) {
    REQUIRE(world.device->heapCategory(heap) != nullptr);
    CHECK(world.device->heapCategory(heap)->liveBytes() == 0);
  }
  CHECK(world.device->allocator() != nullptr);
  CHECK(world.validationMessages() == 0);
}

TEST_CASE("a_cleared_offscreen_image_reads_back_exactly_the_colour_it_was_cleared_to") {
  GPU_WORLD(world);
  FrameLoop loop(*world.device, 2);
  auto target = OffscreenTarget::create(*world.device, {64, 32});
  REQUIRE_MESSAGE(target.has_value(), target.error());

  Frame frame = loop.begin();
  // 0.2 and 0.6 are exactly 51/255 and 153/255 as 8-bit unsigned normalized values: no rounding to argue about.
  target->beginRendering(*frame.commands, {0.2f, 1.0f, 0.0f, 0.6f});
  target->endRendering(*frame.commands);
  target->recordReadback(*frame.commands);
  loop.submit(frame);
  loop.waitIdle();

  std::span<std::uint8_t const> const pixels = target->pixels();
  REQUIRE(pixels.size() == 64u * 32u * 4u);
  std::size_t wrong = 0;
  for (std::size_t i = 0; i < pixels.size(); i += 4) {
    if (pixels[i] != 51 || pixels[i + 1] != 255 || pixels[i + 2] != 0 || pixels[i + 3] != 153) {
      ++wrong;
    }
  }
  CHECK(wrong == 0);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_frame_that_is_skipped_still_advances_the_timeline_so_the_next_ones_do_not_wait_forever") {
  GPU_WORLD(world);
  FrameLoop loop(*world.device, 2);
  // The last frame is a skipped one: if skipping did not signal the timeline, nothing after it would, and the wait for it would
  // never end (a later frame's value would hide that, since the timeline only goes up).
  for (int i = 0; i < 7; ++i) {
    Frame frame = loop.begin();
    if (i % 2 == 0) {
      loop.skip(frame);
    } else {
      loop.submit(frame);
    }
  }
  loop.waitIdle();
  CHECK(loop.current() == 7);
  CHECK(loop.completed() == 7);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

namespace {

struct FrameRun {
  std::uint64_t mostPending = 0;
  /** What the heaps held after 100 frames and after all of them: a leak shows as the second being larger. */
  std::uint64_t heapBytesAt100 = 0;
  std::uint64_t heapBytesAtEnd = 0;
};

/** Frames that each make a buffer and an image, use them in their commands and drop them at once. */
FrameRun runFrames(gpu::World &world, std::uint32_t framesInFlight, int frames) {
  FrameRun run;
  FrameLoop loop(*world.device, framesInFlight);
  auto target = OffscreenTarget::create(*world.device, {32, 32});
  REQUIRE_MESSAGE(target.has_value(), target.error());

  for (int i = 0; i < frames; ++i) {
    Frame frame = loop.begin();
    {
      // Made, used and let go of within the frame: retired after the last command that uses them has been recorded.
      auto buffer = Buffer::create(*world.device, BufferInfo{.size = 4096, .usage = vk::BufferUsageFlagBits::eTransferDst});
      auto scratch = Image::create(*world.device, ImageInfo{.extent = {16, 16}, .format = vk::Format::eR8G8B8A8Unorm,
                                                            .usage = vk::ImageUsageFlagBits::eTransferDst});
      REQUIRE(buffer.has_value());
      REQUIRE(scratch.has_value());
      frame.commands->fillBuffer(buffer->handle(), 0, 4096, static_cast<std::uint32_t>(i));
      transitionImage(*frame.commands, scratch->handle(), vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal);
      frame.commands->clearColorImage(scratch->handle(), vk::ImageLayout::eTransferDstOptimal,
                                      vk::ClearColorValue{std::array<float, 4>{0.0f, 0.0f, 1.0f, 1.0f}},
                                      vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1});
    }
    target->beginRendering(*frame.commands, {0.0f, 0.0f, 0.0f, 1.0f});
    target->endRendering(*frame.commands);
    loop.submit(frame);
    run.mostPending = std::max(run.mostPending, world.device->retirer().counters().pending);
    if (i == 99) {
      run.heapBytesAt100 = world.gpuHeapBytes();
    }
  }
  loop.waitIdle();
  run.heapBytesAtEnd = world.gpuHeapBytes();
  return run;
}

} // namespace

TEST_CASE("a_thousand_frames_at_two_in_flight_free_every_retired_resource_and_leave_no_gpu_memory_counted") {
  GPU_WORLD(world);
  FrameRun const run = runFrames(world, 2, 1000);
  // A buffer and an image each frame, and the offscreen target's image and readback buffer when it goes out of scope; the loop's
  // destructor waits for the last frame and frees them.
  Retirer::Counters const counters = world.device->retirer().counters();
  CHECK(counters.retired == 2000 + 2);
  CHECK(counters.pending == 0);
  // The frames are paced, so what waits to be freed stays within a few frames' worth.
  CHECK(run.mostPending <= 2u * 2u * 3u);
  CHECK(run.heapBytesAt100 > 0);
  CHECK(run.heapBytesAtEnd <= run.heapBytesAt100);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
  world.device.reset();
  CHECK(world.gpuHeapBytes() == 0);
}

TEST_CASE("a_thousand_frames_at_three_in_flight_free_every_retired_resource_and_leave_no_gpu_memory_counted") {
  GPU_WORLD(world);
  FrameRun const run = runFrames(world, 3, 1000);
  CHECK(world.device->retirer().counters().pending == 0);
  CHECK(run.mostPending <= 3u * 2u * 3u);
  CHECK(run.heapBytesAtEnd <= run.heapBytesAt100);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
  world.device.reset();
  CHECK(world.gpuHeapBytes() == 0);
}

TEST_CASE("the_gpu_heap_categories_see_what_the_allocator_takes_and_give_it_all_back_when_the_device_goes") {
  GPU_WORLD(world);
  {
    auto buffer = Buffer::create(*world.device, BufferInfo{.size = 8u << 20, .usage = vk::BufferUsageFlagBits::eStorageBuffer});
    REQUIRE_MESSAGE(buffer.has_value(), buffer.error());
    CHECK(world.gpuHeapBytes() >= (8u << 20));
  }
  // Retired, not freed: the memory is still counted until the GPU is known to be done with it, and after that the allocator may
  // keep an empty block for the next buffer, so only the end of the device brings the count to zero.
  CHECK(world.gpuHeapBytes() >= (8u << 20));
  world.device->retirer().drain();
  CHECK(world.device->retirer().counters().pending == 0);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
  world.device.reset();
  CHECK(world.gpuHeapBytes() == 0);
}

TEST_CASE("an_upload_buffer_is_mapped_and_a_gpu_buffer_is_not_and_the_address_is_there_when_asked_for") {
  GPU_WORLD(world);
  auto upload = Buffer::create(*world.device, BufferInfo{.size = 256, .usage = vk::BufferUsageFlagBits::eTransferSrc, .use = MemoryUse::Upload});
  auto device = Buffer::create(*world.device, BufferInfo{.size = 256, .usage = vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress});
  REQUIRE(upload.has_value());
  REQUIRE(device.has_value());
  CHECK(upload->mapped() != nullptr);
  CHECK(device->mapped() == nullptr);
  CHECK(device->address() != 0);
  CHECK(upload->size() == 256);
  std::memset(upload->mapped(), 0xAB, 256);
  upload->flush();
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}
