// The upload path on a real GPU (Docs/adr/010-drawing-a-scene.md, section G): bytes copied into a staging ring by the calling thread,
// recorded into a frame within a byte budget, arriving exactly in a buffer or in each level of an image, with the completion run once
// after the frame has finished. No window. Every test ends by asking the validation layer's channel whether it said anything.

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

#include <doctest/doctest.h>

#include "GpuSupport.hpp"
#include "RHI/Barriers.hpp"
#include "RHI/Frames.hpp"
#include "RHI/Resources.hpp"
#include "RHI/Upload.hpp"

using namespace rhi;

namespace {

/** Bytes that tell their own place: no two neighbours are alike and no two seeds give the same run. */
std::vector<std::uint8_t> pattern(std::size_t size, std::uint32_t seed) {
  std::vector<std::uint8_t> bytes(size);
  for (std::size_t i = 0; i < size; ++i) {
    bytes[i] = static_cast<std::uint8_t>(i * 7 + seed * 31 + (i >> 8) * 13 + 3);
  }
  return bytes;
}

std::unique_ptr<Uploader> makeUploader(gpu::World &world, vk::DeviceSize staging, vk::DeviceSize budget) {
  auto uploader = Uploader::create(*world.device, {.stagingBytes = staging, .budgetBytes = budget});
  REQUIRE_MESSAGE(uploader.has_value(), uploader.error());
  return std::move(*uploader);
}

Buffer makeDevice(gpu::World &world, vk::DeviceSize size) {
  auto buffer = Buffer::create(*world.device, BufferInfo{.size = size, .usage = vk::BufferUsageFlagBits::eTransferDst | vk::BufferUsageFlagBits::eTransferSrc, .use = MemoryUse::GpuOnly});
  REQUIRE_MESSAGE(buffer.has_value(), buffer.error());
  return std::move(*buffer);
}

Buffer makeReadback(gpu::World &world, vk::DeviceSize size) {
  auto buffer = Buffer::create(*world.device, BufferInfo{.size = size, .usage = vk::BufferUsageFlagBits::eTransferDst, .use = MemoryUse::Readback});
  REQUIRE_MESSAGE(buffer.has_value(), buffer.error());
  return std::move(*buffer);
}

/** A barrier from the copies of this frame to the host's reads of the readback buffer. */
void makeVisibleToHost(vk::raii::CommandBuffer &commands) {
  vk::MemoryBarrier2 const barrier{.srcStageMask = vk::PipelineStageFlagBits2::eCopy,
                                   .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                                   .dstStageMask = vk::PipelineStageFlagBits2::eHost,
                                   .dstAccessMask = vk::AccessFlagBits2::eHostRead};
  commands.pipelineBarrier2(vk::DependencyInfo{.memoryBarrierCount = 1, .pMemoryBarriers = &barrier});
}

/** One frame: collect what has completed, record the uploads, then whatever `extra` adds, submit and wait for it. */
template <class Extra> std::uint64_t runFrame(FrameLoop &loop, Uploader &uploader, Extra &&extra) {
  Frame frame = loop.begin();
  uploader.collect(loop.completed());
  std::uint64_t const bytes = uploader.record(frame);
  extra(*frame.commands);
  loop.submit(frame);
  loop.waitIdle();
  uploader.collect(loop.completed());
  return bytes;
}

} // namespace

TEST_CASE("a_buffer_upload_arrives_exactly_and_its_completion_runs_once_after_the_frame_and_not_before") {
  GPU_WORLD(world);
  FrameLoop loop(*world.device, 2);
  auto uploader = makeUploader(world, 1 << 20, 16 << 20);
  Buffer target = makeDevice(world, 4096);
  Buffer readback = makeReadback(world, 4096);
  std::vector<std::uint8_t> const bytes = pattern(2048, 1);
  int ran = 0;
  REQUIRE(uploader->upload(BufferTarget{target.handle(), 512}, bytes, [&] { ++ran; }).has_value());
  CHECK(uploader->stats().queued == 1);
  CHECK(uploader->stats().stagingUsed >= 2048);

  Frame frame = loop.begin();
  CHECK(uploader->collect(loop.completed()) == 0);
  CHECK(uploader->record(frame) == 2048);
  CHECK(uploader->stats().queued == 0);
  CHECK(uploader->stats().inFlight == 1);
  frame.commands->copyBuffer(target.handle(), readback.handle(), vk::BufferCopy{512, 0, 2048});
  makeVisibleToHost(*frame.commands);
  loop.submit(frame);
  // Recorded and submitted but not collected: the completion has not run, whatever the GPU has done by now.
  CHECK(ran == 0);
  loop.waitIdle();
  CHECK(ran == 0);
  CHECK(uploader->collect(loop.completed()) == 1);
  CHECK(ran == 1);
  CHECK(uploader->collect(loop.completed()) == 0);
  CHECK(ran == 1);

  readback.invalidate();
  CHECK(std::memcmp(readback.mapped(), bytes.data(), bytes.size()) == 0);
  UploadStats const stats = uploader->stats();
  CHECK(stats.uploads == 1);
  CHECK(stats.bytes == 2048);
  CHECK(stats.inFlight == 0);
  CHECK(stats.stagingUsed == 0);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("an_image_upload_puts_each_level_where_it_belongs_and_a_second_upload_is_rebased_in_the_staging") {
  GPU_WORLD(world);
  FrameLoop loop(*world.device, 2);
  auto uploader = makeUploader(world, 1 << 20, 16 << 20);
  auto makeImage = [&] {
    auto image = Image::create(*world.device, ImageInfo{.extent = {4, 4},
                                                        .format = vk::Format::eR8G8B8A8Unorm,
                                                        .usage = vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eTransferSrc,
                                                        .mipLevels = 3});
    REQUIRE_MESSAGE(image.has_value(), image.error());
    return std::move(*image);
  };
  Image first = makeImage();
  Image second = makeImage();
  // 4 x 4, 2 x 2 and 1 x 1 pixels of four bytes: 64 + 16 + 4 bytes, the levels one after the other.
  auto regionsFor = [] {
    std::vector<vk::BufferImageCopy> regions;
    std::uint32_t offset = 0;
    for (std::uint32_t level = 0; level < 3; ++level) {
      std::uint32_t const side = 4u >> level;
      regions.push_back(vk::BufferImageCopy{.bufferOffset = offset,
                                            .imageSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor, .mipLevel = level, .layerCount = 1},
                                            .imageExtent = {side, side, 1}});
      offset += side * side * 4;
    }
    return regions;
  };
  std::vector<std::uint8_t> const firstBytes = pattern(84, 5);
  std::vector<std::uint8_t> const secondBytes = pattern(84, 9);
  REQUIRE(uploader->upload(ImageTarget{.image = first.handle(), .regions = regionsFor()}, firstBytes).has_value());
  REQUIRE(uploader->upload(ImageTarget{.image = second.handle(), .regions = regionsFor()}, secondBytes).has_value());

  Buffer readback = makeReadback(world, 256);
  runFrame(loop, *uploader, [&](vk::raii::CommandBuffer &commands) {
    // Both images are in ShaderReadOnlyOptimal now; read each level back (the second image after the first one's 84 bytes, from 128).
    for (int which = 0; which < 2; ++which) {
      Image &image = which == 0 ? first : second;
      transitionImage(commands, image.handle(), vk::ImageLayout::eShaderReadOnlyOptimal, vk::ImageLayout::eTransferSrcOptimal);
      std::vector<vk::BufferImageCopy> regions = regionsFor();
      for (vk::BufferImageCopy &region : regions) {
        region.bufferOffset += which == 0 ? 0 : 128;
      }
      commands.copyImageToBuffer(image.handle(), vk::ImageLayout::eTransferSrcOptimal, readback.handle(), regions);
    }
    makeVisibleToHost(commands);
  });
  readback.invalidate();
  CHECK(std::memcmp(readback.mapped(), firstBytes.data(), 84) == 0);
  CHECK(std::memcmp(static_cast<std::uint8_t const *>(readback.mapped()) + 128, secondBytes.data(), 84) == 0);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_frame_records_uploads_up_to_its_budget_and_the_first_always_goes_even_when_it_is_larger") {
  GPU_WORLD(world);
  FrameLoop loop(*world.device, 2);
  auto uploader = makeUploader(world, 1 << 20, 4096);
  Buffer target = makeDevice(world, 64 * 1024);
  std::vector<std::uint8_t> const piece = pattern(1536, 2);
  for (int i = 0; i < 5; ++i) {
    REQUIRE(uploader->upload(BufferTarget{target.handle(), static_cast<vk::DeviceSize>(i) * 2048}, piece).has_value());
  }
  // 1536 x 2 fits in 4096, a third would make 4608.
  CHECK(runFrame(loop, *uploader, [](vk::raii::CommandBuffer &) {}) == 3072);
  CHECK(uploader->stats().queued == 3);
  CHECK(uploader->stats().frameLimited == 1);
  CHECK(runFrame(loop, *uploader, [](vk::raii::CommandBuffer &) {}) == 3072);
  CHECK(runFrame(loop, *uploader, [](vk::raii::CommandBuffer &) {}) == 1536);
  CHECK(uploader->stats().queued == 0);
  CHECK(runFrame(loop, *uploader, [](vk::raii::CommandBuffer &) {}) == 0);

  // Pieces that exactly fill the budget all go (4096 is 2 x 2048) and the next waits.
  std::vector<std::uint8_t> const half = pattern(2048, 8);
  for (int i = 0; i < 3; ++i) {
    REQUIRE(uploader->upload(BufferTarget{target.handle(), static_cast<vk::DeviceSize>(i) * 2048}, half).has_value());
  }
  CHECK(runFrame(loop, *uploader, [](vk::raii::CommandBuffer &) {}) == 4096);
  CHECK(uploader->stats().queued == 1);
  CHECK(runFrame(loop, *uploader, [](vk::raii::CommandBuffer &) {}) == 2048);

  // One larger than the whole budget still arrives, alone.
  std::vector<std::uint8_t> const big = pattern(10000, 3);
  REQUIRE(uploader->upload(BufferTarget{target.handle(), 0}, big).has_value());
  REQUIRE(uploader->upload(BufferTarget{target.handle(), 20000}, piece).has_value());
  CHECK(runFrame(loop, *uploader, [](vk::raii::CommandBuffer &) {}) == 10000);
  CHECK(uploader->stats().queued == 1);
  CHECK(runFrame(loop, *uploader, [](vk::raii::CommandBuffer &) {}) == 1536);
  CHECK(uploader->stats().stagingUsed == 0);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("an_upload_larger_than_the_ring_gets_a_staging_buffer_of_its_own_and_a_full_ring_asks_to_try_again") {
  GPU_WORLD(world);
  FrameLoop loop(*world.device, 2);
  auto uploader = makeUploader(world, 64 * 1024, 16 << 20);
  Buffer target = makeDevice(world, 256 * 1024);
  Buffer readback = makeReadback(world, 256 * 1024);
  std::vector<std::uint8_t> const large = pattern(100 * 1024, 4);
  REQUIRE(uploader->upload(BufferTarget{target.handle(), 0}, large).has_value());
  CHECK(uploader->stats().dedicated == 1);
  // The ring itself is untouched by it.
  CHECK(uploader->stats().stagingUsed == 0);

  std::vector<std::uint8_t> const piece = pattern(40 * 1024, 6);
  REQUIRE(uploader->upload(BufferTarget{target.handle(), 128 * 1024}, piece).has_value());
  auto const refused = uploader->upload(BufferTarget{target.handle(), 192 * 1024}, piece);
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error() == UploadError::StagingFull);
  // One as large as the ring itself fits it when it is empty, so it is not given a buffer of its own: it waits for room like the rest.
  auto const wholeRing = uploader->upload(BufferTarget{target.handle(), 0}, pattern(64 * 1024, 7));
  REQUIRE_FALSE(wholeRing.has_value());
  CHECK(wholeRing.error() == UploadError::StagingFull);
  CHECK(uploader->stats().dedicated == 1);

  runFrame(loop, *uploader, [&](vk::raii::CommandBuffer &commands) {
    commands.copyBuffer(target.handle(), readback.handle(), vk::BufferCopy{0, 0, 256 * 1024});
    makeVisibleToHost(commands);
  });
  readback.invalidate();
  CHECK(std::memcmp(readback.mapped(), large.data(), large.size()) == 0);
  CHECK(std::memcmp(static_cast<std::uint8_t const *>(readback.mapped()) + 128 * 1024, piece.data(), piece.size()) == 0);

  // The frame has completed and been collected: the room is back.
  CHECK(uploader->stats().stagingUsed == 0);
  CHECK(uploader->upload(BufferTarget{target.handle(), 192 * 1024}, piece).has_value());
  runFrame(loop, *uploader, [](vk::raii::CommandBuffer &) {});
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("eight_threads_queueing_uploads_while_the_frame_thread_records_lose_no_byte") {
  GPU_WORLD(world);
  FrameLoop loop(*world.device, 2);
  constexpr int threadCount = 8;
  constexpr int perThread = 500;
  constexpr std::size_t pieceBytes = 128;
  constexpr std::size_t total = std::size_t{threadCount} * perThread * pieceBytes;
  // A ring of 256 KiB and 64 KiB a frame: the threads fill the ring faster than the frames empty it, and wait for room.
  auto uploader = makeUploader(world, 256 * 1024, 64 * 1024);
  Buffer target = makeDevice(world, total);
  Buffer readback = makeReadback(world, total);

  std::atomic<int> finishedThreads{0};
  std::atomic<std::uint64_t> completions{0};
  std::atomic<std::uint64_t> refusals{0};
  std::vector<std::thread> threads;
  for (int t = 0; t < threadCount; ++t) {
    threads.emplace_back([&, t] {
      for (int i = 0; i < perThread; ++i) {
        std::uint32_t const index = static_cast<std::uint32_t>(t * perThread + i);
        std::vector<std::uint8_t> const bytes = pattern(pieceBytes, index);
        for (;;) {
          auto const result = uploader->upload(BufferTarget{target.handle(), index * pieceBytes}, bytes, [&] { completions.fetch_add(1); });
          if (result) {
            break;
          }
          refusals.fetch_add(1);
          std::this_thread::yield();
        }
      }
      finishedThreads.fetch_add(1);
    });
  }
  std::uint64_t frames = 0;
  while (finishedThreads.load() < threadCount || uploader->stats().queued > 0) {
    Frame frame = loop.begin();
    uploader->collect(loop.completed());
    uploader->record(frame);
    loop.submit(frame);
    ++frames;
  }
  for (std::thread &thread : threads) {
    thread.join();
  }
  runFrame(loop, *uploader, [&](vk::raii::CommandBuffer &commands) {
    commands.copyBuffer(target.handle(), readback.handle(), vk::BufferCopy{0, 0, total});
    makeVisibleToHost(commands);
  });
  readback.invalidate();
  std::size_t wrong = 0;
  for (std::uint32_t index = 0; index < threadCount * perThread; ++index) {
    std::vector<std::uint8_t> const expected = pattern(pieceBytes, index);
    if (std::memcmp(static_cast<std::uint8_t const *>(readback.mapped()) + index * pieceBytes, expected.data(), pieceBytes) != 0) {
      ++wrong;
    }
  }
  CHECK(wrong == 0);
  CHECK(completions.load() == std::uint64_t{threadCount} * perThread);
  CHECK(uploader->stats().uploads == std::uint64_t{threadCount} * perThread);
  CHECK(uploader->stats().stagingUsed == 0);
  CHECK(uploader->stats().inFlight == 0);
  // The test is for the case that the ring was full at times and the budget cut a frame.
  CHECK(refusals.load() > 0);
  CHECK(uploader->stats().frameLimited > 0);
  // 512 KiB at 64 KiB a frame cannot take fewer than 8 frames.
  CHECK(frames >= total / (64 * 1024));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_buffer_copy_whose_destination_was_let_go_is_dropped_before_it_is_recorded_and_spends_none_of_the_budget") {
  GPU_WORLD(world);
  FrameLoop loop(*world.device, 2);
  auto uploader = makeUploader(world, 1 << 20, 4096);
  Buffer target = makeDevice(world, 16384);
  Buffer readback = makeReadback(world, 16384);
  auto const token = std::make_shared<std::atomic<bool>>(false);
  std::vector<std::uint8_t> const letGo = pattern(3000, 1);
  std::vector<std::uint8_t> const kept = pattern(3000, 2);
  int ranLetGo = 0;
  int ranKept = 0;
  REQUIRE(uploader->upload(BufferTarget{target.handle(), 0, token}, letGo, [&] { ++ranLetGo; }).has_value());
  REQUIRE(uploader->upload(BufferTarget{target.handle(), 8192}, kept, [&] { ++ranKept; }).has_value());
  CHECK(uploader->stats().queued == 2);
  token->store(true);

  // Without the token the first copy would fill the 4096-byte budget and the second would wait for the next frame.
  std::uint64_t const recorded = runFrame(loop, *uploader, [&](vk::raii::CommandBuffer &commands) {
    commands.copyBuffer(target.handle(), readback.handle(), vk::BufferCopy{8192, 0, 3000});
    makeVisibleToHost(commands);
  });
  CHECK(recorded == 3000);
  UploadStats const stats = uploader->stats();
  CHECK(stats.cancelled == 1);
  CHECK(stats.uploads == 1);
  CHECK(stats.bytes == 3000);
  CHECK(stats.queued == 0);
  CHECK(stats.frameLimited == 0);
  CHECK(stats.stagingUsed == 0); // the dropped copy's staging bytes came back at once, the other's after the frame
  CHECK(ranLetGo == 0);          // destroyed, never called
  CHECK(ranKept == 1);
  readback.invalidate();
  CHECK(std::memcmp(readback.mapped(), kept.data(), kept.size()) == 0);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_token_set_after_the_copy_was_recorded_changes_nothing_and_a_token_that_is_never_set_leaves_its_copy_alone") {
  GPU_WORLD(world);
  FrameLoop loop(*world.device, 2);
  auto uploader = makeUploader(world, 1 << 20, 16 << 20);
  Buffer target = makeDevice(world, 8192);
  Buffer readback = makeReadback(world, 8192);
  auto const late = std::make_shared<std::atomic<bool>>(false);
  auto const never = std::make_shared<std::atomic<bool>>(false);
  std::vector<std::uint8_t> const first = pattern(1024, 3);
  std::vector<std::uint8_t> const second = pattern(1024, 4);
  int ran = 0;
  REQUIRE(uploader->upload(BufferTarget{target.handle(), 0, late}, first, [&] { ++ran; }).has_value());
  REQUIRE(uploader->upload(BufferTarget{target.handle(), 4096, never}, second, [&] { ++ran; }).has_value());

  Frame frame = loop.begin();
  CHECK(uploader->record(frame) == 2048);
  late->store(true); // too late: the copy is in the command buffer, and the range cannot be taken before this frame has completed
  frame.commands->copyBuffer(target.handle(), readback.handle(), vk::BufferCopy{0, 0, 1024});
  frame.commands->copyBuffer(target.handle(), readback.handle(), vk::BufferCopy{4096, 4096, 1024});
  makeVisibleToHost(*frame.commands);
  loop.submit(frame);
  loop.waitIdle();
  CHECK(uploader->collect(loop.completed()) == 2);
  CHECK(ran == 2);
  CHECK(uploader->stats().cancelled == 0);
  readback.invalidate();
  CHECK(std::memcmp(readback.mapped(), first.data(), first.size()) == 0);
  CHECK(std::memcmp(static_cast<std::uint8_t const *>(readback.mapped()) + 4096, second.data(), second.size()) == 0);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_cancelled_copy_that_has_a_staging_buffer_of_its_own_gives_it_back_and_the_ring_is_whole_afterwards") {
  GPU_WORLD(world);
  FrameLoop loop(*world.device, 2);
  auto uploader = makeUploader(world, 4096, 16 << 20);
  Buffer target = makeDevice(world, 16384);
  auto const token = std::make_shared<std::atomic<bool>>(true);
  std::vector<std::uint8_t> const big = pattern(8192, 5); // larger than the ring: a staging buffer of its own
  int ran = 0;
  REQUIRE(uploader->upload(BufferTarget{target.handle(), 0, token}, big, [&] { ++ran; }).has_value());
  CHECK(uploader->stats().dedicated == 1);
  CHECK(runFrame(loop, *uploader, [](vk::raii::CommandBuffer &) {}) == 0);
  CHECK(uploader->stats().cancelled == 1);
  CHECK(uploader->stats().uploads == 0);
  CHECK(ran == 0);
  // The ring still hands out its whole capacity after the dropped copies (a ticket that was never released would hold it).
  std::vector<std::uint8_t> const whole = pattern(4096, 6);
  REQUIRE(uploader->upload(BufferTarget{target.handle(), 0}, whole).has_value());
  CHECK(runFrame(loop, *uploader, [](vk::raii::CommandBuffer &) {}) == 4096);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_synchronization_layer_set_through_the_instance_reports_two_unordered_copies_into_one_range_and_not_two_ordered_ones") {
  GPU_WORLD(world);
  if (!world.instance->syncValidationRequested()) {
    MESSAGE("skipped: the loader has no VK_EXT_layer_settings, so the synchronization validation could not be asked for");
    return;
  }
  FrameLoop loop(*world.device, 2);
  Buffer from = makeDevice(world, 1024);
  Buffer other = makeDevice(world, 1024);
  Buffer target = makeDevice(world, 1024);
  auto twoCopies = [&](bool ordered) {
    Frame frame = loop.begin();
    frame.commands->copyBuffer(from.handle(), target.handle(), vk::BufferCopy{0, 0, 1024});
    if (ordered) {
      vk::MemoryBarrier2 const barrier{.srcStageMask = vk::PipelineStageFlagBits2::eCopy,
                                       .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                                       .dstStageMask = vk::PipelineStageFlagBits2::eCopy,
                                       .dstAccessMask = vk::AccessFlagBits2::eTransferWrite};
      frame.commands->pipelineBarrier2(vk::DependencyInfo{.memoryBarrierCount = 1, .pMemoryBarriers = &barrier});
    }
    frame.commands->copyBuffer(other.handle(), target.handle(), vk::BufferCopy{0, 0, 1024});
    loop.submit(frame);
    loop.waitIdle();
  };
  twoCopies(true);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
  twoCopies(false);
  // The control of every synchronization test: the layer must be able to say something, or its silence means nothing.
  CHECK(world.validationMessages() >= 1);
  CHECK(world.validationText().find("SYNC-HAZARD-WRITE-AFTER-WRITE") != std::string::npos);
}
