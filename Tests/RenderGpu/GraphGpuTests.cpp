// The render graph's executor on a real GPU (Docs/adr/011-render-graph.md, sections D, E and H): what is recorded for a plan, the pool of
// transient images for each frame slot, the imports, and the synchronization validation layer as the judge of the barriers. No shaders:
// passes clear and copy, and the pictures are read back. Every test checks that the layer, with its synchronization checks on, said
// nothing, and one test is the control that shows it can say something about a graph that lies.

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "Assert/Assert.hpp"
#include "Graph/Execute.hpp"
#include "GpuSupport.hpp"
#include "Profiler/Profiler.hpp"
#include "Support/ProfilerSession.hpp"

using namespace rhi;
using namespace rhi::graph;

namespace {

constexpr vk::Format colorFormat = vk::Format::eR8G8B8A8Unorm;

struct Rgba {
  std::uint8_t r, g, b, a;
};

bool near(Rgba p, Rgba expected, int tolerance = 1) {
  auto close = [&](std::uint8_t a, std::uint8_t b) { return std::abs(int{a} - int{b}) <= tolerance; };
  return close(p.r, expected.r) && close(p.g, expected.g) && close(p.b, expected.b) && close(p.a, expected.a);
}

/** A frame loop, an executor and a graph, and the buffer a picture is copied out to. */
struct Rig {
  explicit Rig(gpu::World &world, std::uint32_t frames = 2, std::uint32_t keep = 3, BindlessSet *bindless = nullptr)
      : world(world), loop(*world.device, frames), executor(*world.device, bindless, ExecutorOptions{.framesInFlight = frames, .keepFrames = keep}) {
    auto made = Buffer::create(*world.device, BufferInfo{.size = 1 << 16, .usage = vk::BufferUsageFlagBits::eTransferDst, .use = MemoryUse::Readback});
    REQUIRE_MESSAGE(made.has_value(), made.error());
    readback = std::move(*made);
  }

  /** The first `count` pixels the last copy left in the buffer, once the GPU has finished. */
  std::vector<Rgba> pixels(std::size_t count) {
    readback.invalidate();
    std::vector<Rgba> out(count);
    std::memcpy(out.data(), readback.mapped(), count * sizeof(Rgba));
    return out;
  }

  /** A pass that copies `image` (of this extent) to the readback buffer: reads the image as a transfer source, writes the buffer. */
  void addCopyOut(ImageId image, vk::Extent2D extent, MemoryId out) {
    graph.addPass("copy out", PassKind::Transfer, [&, image, extent, out](PassBuilder &b) {
      b.readImage(image, Usage::TransferSrc);
      b.writeMemory(out, Usage::TransferDst);
      return RecordFunction([this, image, extent](PassContext &context) {
        context.commands().copyImageToBuffer(context.image(image), vk::ImageLayout::eTransferSrcOptimal, readback.handle(),
                                             vk::BufferImageCopy{.imageSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor, .layerCount = 1},
                                                                 .imageExtent = {extent.width, extent.height, 1}});
      });
    });
  }

  MemoryId readbackMemory() {
    return graph.importMemory("readback", MemoryImport{.bytes = readback.size(), .startsIn = std::nullopt, .endsIn = Usage::HostRead});
  }

  /** A frame that clears a transient to `color` and copies it out; the stats say what was recorded. */
  ExecuteStats clearAndCopy(vk::Extent2D extent, std::array<float, 4> color, vk::Image *seen = nullptr) {
    Frame frame = loop.begin();
    graph.clear();
    ImageId const target = graph.createImage("target", ImageDesc{colorFormat, extent});
    MemoryId const out = readbackMemory();
    graph.addPass("clear", PassKind::Raster, [&, target, color](PassBuilder &b) {
      b.colorOutput(target, AttachmentOp::clearColor(color[0], color[1], color[2], color[3]));
      return RecordFunction([seen, target](PassContext &context) {
        if (seen != nullptr) {
          *seen = context.image(target);
        }
      });
    });
    addCopyOut(target, extent, out);
    ExecuteStats const stats = executor.run(graph, frame);
    loop.submit(frame);
    return stats;
  }

  gpu::World &world;
  FrameLoop loop;
  Executor executor;
  Graph graph;
  Buffer readback;
};

} // namespace

TEST_CASE("a_cleared_transient_is_copied_out_by_a_later_pass_and_each_barrier_of_the_plan_is_recorded") {
  GPU_WORLD(world);
  Rig rig(world);
  ExecuteStats const stats = rig.clearAndCopy({4, 4}, {1.0f, 0.5f, 0.0f, 1.0f});
  rig.loop.waitIdle();
  REQUIRE(stats.recorded);
  CHECK(stats.passes == 2);
  CHECK(stats.culled == 0);
  // The image's first use and its change to a transfer source, and the read-back buffer's last: three barriers in three calls.
  CHECK(stats.barriers == 3);
  CHECK(stats.barrierCalls == 3);
  CHECK(stats.transients == 1);
  CHECK(stats.transientsMade == 1);
  for (Rgba const &pixel : rig.pixels(16)) {
    CHECK(near(pixel, {255, 128, 0, 255}));
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_pass_nothing_reads_is_not_recorded_and_its_transient_is_not_made") {
  GPU_WORLD(world);
  Rig rig(world);
  Frame frame = rig.loop.begin();
  ImageId const lonely = rig.graph.createImage("lonely", ImageDesc{colorFormat, {8, 8}});
  bool recorded = false;
  rig.graph.addPass("nobody reads me", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(lonely, AttachmentOp::clearColor(1, 0, 0, 1));
    return RecordFunction([&](PassContext &) { recorded = true; });
  });
  ExecuteStats const stats = rig.executor.run(rig.graph, frame);
  rig.loop.submit(frame);
  rig.loop.waitIdle();
  CHECK(stats.recorded);
  CHECK(stats.passes == 0);
  CHECK(stats.culled == 1);
  CHECK(stats.barriers == 0);
  CHECK(stats.transients == 0);
  CHECK_FALSE(recorded);
  CHECK(rig.executor.pool().stats().images == 0);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_graph_with_a_problem_records_nothing_and_the_frame_can_still_be_submitted") {
  GPU_WORLD(world);
  assertion::ScopedHandler const handler([](assertion::Failure const &) {});
  Rig rig(world);
  Frame frame = rig.loop.begin();
  ImageId const never = rig.graph.createImage("never written", ImageDesc{colorFormat, {4, 4}});
  rig.graph.addPass("reader", PassKind::Transfer, [&](PassBuilder &b) {
    b.readImage(never, Usage::TransferSrc);
    b.keep();
    return RecordFunction([](PassContext &) { FAIL("a pass of a graph with a problem was recorded"); });
  });
  ExecuteStats const stats = rig.executor.run(rig.graph, frame);
  CHECK_FALSE(stats.recorded);
  CHECK(stats.passes == 0);
  CHECK(rig.executor.pool().stats().images == 0);
  rig.loop.submit(frame);
  rig.loop.waitIdle();
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

namespace {

int failedPoolChecks = 0;
void countPoolFailure(assertion::Failure const &) { ++failedPoolChecks; }

} // namespace

TEST_CASE("a_frame_slot_past_the_pools_is_a_failed_check_and_changes_nothing_and_the_last_slot_still_works") {
  GPU_WORLD(world);
  TransientPool pool(*world.device, nullptr, 2, 3);
  vk::ImageUsageFlags const usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc;
  ImageDesc const desc{colorFormat, {4, 4}};
  {
    assertion::ScopedHandler const handler(&countPoolFailure);
    failedPoolChecks = 0;
    // A slot one past the end is the edge that an off-by-one would let through: each call says so and does nothing.
    pool.beginRound(2);
    CHECK(failedPoolChecks == 1);
    CHECK(pool.acquire(2, desc, usage) == nullptr);
    CHECK(failedPoolChecks == 2);
    pool.endRound(2); // an end of a round that never began is quietly nothing: no check, no read past the slots
    CHECK(failedPoolChecks == 2);
    CHECK(pool.imageCount(2) == 0);
    CHECK(pool.stats().made == 0);
    CHECK(pool.stats().images == 0);
    // The last slot of the pool is a slot.
    pool.beginRound(1);
    TransientPool::Entry *const entry = pool.acquire(1, desc, usage);
    CHECK(entry != nullptr);
    pool.endRound(1);
    CHECK(failedPoolChecks == 2);
  }
  CHECK(pool.imageCount(1) == 1);
  CHECK(pool.imageCount(0) == 0);
  CHECK(pool.stats().made == 1);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("an_image_of_the_same_description_is_the_same_image_in_a_slot_and_another_in_the_next_slot") {
  GPU_WORLD(world);
  Rig rig(world, 2);
  std::vector<vk::Image> seen;
  for (int frame = 0; frame < 6; ++frame) {
    vk::Image image{};
    ExecuteStats const stats = rig.clearAndCopy({8, 8}, {0.0f, 1.0f, 0.0f, 1.0f}, &image);
    REQUIRE(stats.recorded);
    seen.push_back(image);
    CHECK(stats.transientsMade == (frame < 2 ? 1u : 0u));
  }
  rig.loop.waitIdle();
  CHECK(seen[0] != seen[1]);
  for (std::size_t frame = 2; frame < seen.size(); ++frame) {
    CHECK(seen[frame] == seen[frame - 2]);
    CHECK(seen[frame] != seen[frame - 1]);
  }
  TransientPoolStats const stats = rig.executor.pool().stats();
  CHECK(stats.made == 2);
  CHECK(stats.reused == 4);
  CHECK(stats.images == 2);
  CHECK(stats.dropped == 0);
  CHECK(stats.bytes == 2 * 8 * 8 * 4);
  // The reused image is cleared and read again with no source stage in its first transition, and the layer is content with that: the
  // frame that used it last has completed when the slot comes round.
  for (Rgba const &pixel : rig.pixels(64)) {
    CHECK(near(pixel, {0, 255, 0, 255}));
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("three_frames_in_flight_give_three_images_and_one_in_flight_gives_one") {
  GPU_WORLD(world);
  for (std::uint32_t frames : {1u, 3u}) {
    Rig rig(world, frames);
    for (int frame = 0; frame < 9; ++frame) {
      REQUIRE(rig.clearAndCopy({4, 4}, {1, 1, 1, 1}).recorded);
    }
    rig.loop.waitIdle();
    CHECK(rig.executor.pool().stats().images == frames);
    CHECK(rig.executor.pool().stats().made == frames);
    CHECK(rig.executor.pool().stats().reused == 9 - frames);
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("two_transients_of_one_description_in_one_frame_are_two_images_and_both_come_back_the_next_round") {
  GPU_WORLD(world);
  Rig rig(world, 1);
  auto frameWithTwo = [&] {
    Frame frame = rig.loop.begin();
    rig.graph.clear();
    ImageId const a = rig.graph.createImage("a", ImageDesc{colorFormat, {4, 4}});
    ImageId const b = rig.graph.createImage("b", ImageDesc{colorFormat, {4, 4}});
    MemoryId const out = rig.readbackMemory();
    rig.graph.addPass("make a", PassKind::Raster, [&](PassBuilder &p) {
      p.colorOutput(a, AttachmentOp::clearColor(1, 0, 0, 1));
      return RecordFunction([](PassContext &) {});
    });
    rig.graph.addPass("make b", PassKind::Raster, [&](PassBuilder &p) {
      p.colorOutput(b, AttachmentOp::clearColor(0, 0, 1, 1));
      return RecordFunction([](PassContext &) {});
    });
    rig.graph.addPass("copy a", PassKind::Transfer, [&](PassBuilder &p) {
      p.readImage(a, Usage::TransferSrc);
      p.writeMemory(out, Usage::TransferDst);
      return RecordFunction([&](PassContext &context) {
        context.commands().copyImageToBuffer(context.image(a), vk::ImageLayout::eTransferSrcOptimal, rig.readback.handle(),
                                             vk::BufferImageCopy{.imageSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor, .layerCount = 1},
                                                                 .imageExtent = {4, 4, 1}});
      });
    });
    rig.graph.addPass("copy b", PassKind::Transfer, [&](PassBuilder &p) {
      p.readImage(b, Usage::TransferSrc);
      p.writeMemory(out, Usage::TransferDst);
      return RecordFunction([&](PassContext &context) {
        context.commands().copyImageToBuffer(context.image(b), vk::ImageLayout::eTransferSrcOptimal, rig.readback.handle(),
                                             vk::BufferImageCopy{.bufferOffset = 64,
                                                                 .imageSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor, .layerCount = 1},
                                                                 .imageExtent = {4, 4, 1}});
      });
    });
    ExecuteStats const stats = rig.executor.run(rig.graph, frame);
    rig.loop.submit(frame);
    return stats;
  };
  ExecuteStats const first = frameWithTwo();
  CHECK(first.transients == 2);
  CHECK(first.transientsMade == 2);
  ExecuteStats const second = frameWithTwo();
  CHECK(second.transientsMade == 0);
  rig.loop.waitIdle();
  CHECK(rig.executor.pool().stats().images == 2);
  std::vector<Rgba> const pixels = rig.pixels(32);
  CHECK(near(pixels[0], {255, 0, 0, 255}));
  CHECK(near(pixels[16], {0, 0, 255, 255}));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("an_image_the_graph_stops_asking_for_is_kept_for_the_rounds_it_is_told_to_and_then_retired") {
  GPU_WORLD(world);
  Rig rig(world, 1, 2);
  auto empty = [&] {
    Frame frame = rig.loop.begin();
    rig.graph.clear();
    ExecuteStats const stats = rig.executor.run(rig.graph, frame);
    CHECK(stats.recorded);
    rig.loop.submit(frame);
  };
  REQUIRE(rig.clearAndCopy({4, 4}, {1, 1, 1, 1}).recorded);
  CHECK(rig.executor.pool().imageCount(0) == 1);
  empty(); // idle for one round
  empty(); // two
  CHECK(rig.executor.pool().imageCount(0) == 1);
  empty(); // three: more than keepFrames
  CHECK(rig.executor.pool().imageCount(0) == 0);
  CHECK(rig.executor.pool().stats().dropped == 1);
  // It is retired, not freed under the frames that may still read it, and is freed once they have completed.
  rig.loop.waitIdle();
  CHECK(world.device->retirer().counters().pending == 0);
  // And it comes back when it is asked for again.
  REQUIRE(rig.clearAndCopy({4, 4}, {1, 1, 1, 1}).recorded);
  CHECK(rig.executor.pool().stats().made == 2);
  rig.loop.waitIdle();
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_size_that_changes_every_seven_frames_for_two_hundred_frames_keeps_at_most_two_sizes_and_frees_what_it_gives_back") {
  GPU_WORLD(world);
  Rig rig(world, 2, 3);
  std::size_t mostImages = 0;
  std::uint64_t seenSizes = 0;
  vk::Extent2D last{};
  for (int frame = 0; frame < 200; ++frame) {
    std::uint32_t const step = static_cast<std::uint32_t>(frame / 7) % 6;
    vk::Extent2D const extent{16 + 8 * step, 16 + 4 * step};
    if (extent != last) {
      ++seenSizes;
      last = extent;
    }
    ExecuteStats const stats = rig.clearAndCopy(extent, {0.25f, 0.5f, 0.75f, 1.0f});
    REQUIRE(stats.recorded);
    for (std::uint32_t slot = 0; slot < 2; ++slot) {
      mostImages = std::max(mostImages, rig.executor.pool().imageCount(slot));
    }
  }
  rig.loop.waitIdle();
  CHECK(seenSizes == 29);
  // One transient: a slot holds the current size and, for the rounds it is told to keep, the one before it.
  CHECK(mostImages <= 2);
  TransientPoolStats const during = rig.executor.pool().stats();
  CHECK(during.made - during.dropped == during.images);
  // After some frames at one size only that size is held, one image for each slot, and nothing retired is left waiting.
  for (int frame = 0; frame < 10; ++frame) {
    REQUIRE(rig.clearAndCopy({16, 16}, {0, 0, 0, 1}).recorded);
  }
  rig.loop.waitIdle();
  CHECK(rig.executor.pool().imageCount(0) == 1);
  CHECK(rig.executor.pool().imageCount(1) == 1);
  CHECK(rig.executor.pool().stats().images == 2);
  CHECK(world.device->retirer().counters().pending == 0);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("an_imported_image_is_left_in_its_final_state_and_a_color_and_a_depth_attachment_are_cleared_and_read_back") {
  GPU_WORLD(world);
  Rig rig(world);
  constexpr vk::Extent2D extent{8, 8};
  auto made = Image::create(*world.device, ImageInfo{.extent = extent,
                                                     .format = colorFormat,
                                                     .usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc});
  REQUIRE_MESSAGE(made.has_value(), made.error());
  Frame frame = rig.loop.begin();
  ImageImport import;
  import.desc = ImageDesc{colorFormat, extent};
  import.image = made->handle();
  import.view = made->view();
  import.startsIn = std::nullopt;
  import.endsIn = Usage::TransferSrc;
  import.usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc;
  ImageId const color = rig.graph.importImage("imported colour", import);
  ImageId const depth = rig.graph.createImage("depth", ImageDesc{vk::Format::eD32Sfloat, extent});
  rig.graph.addPass("draw", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(color, AttachmentOp::clearColor(0.0f, 0.0f, 1.0f, 1.0f));
    b.depthOutput(depth, AttachmentOp::clearDepth(0.0f));
    return RecordFunction([](PassContext &context) {
      CHECK(context.renderArea() == vk::Extent2D{8, 8});
    });
  });
  ExecuteStats const stats = rig.executor.run(rig.graph, frame);
  REQUIRE(stats.recorded);
  CHECK(stats.passes == 1);
  // The two first uses and the import's change to the state it must be left in.
  CHECK(stats.barriers == 3);
  // The test's own copy, after the graph, relies on the final state: the layout the plan says and the stages it waited for.
  frame.commands->copyImageToBuffer(made->handle(), vk::ImageLayout::eTransferSrcOptimal, rig.readback.handle(),
                                    vk::BufferImageCopy{.imageSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor, .layerCount = 1},
                                                        .imageExtent = {8, 8, 1}});
  rig.loop.submit(frame);
  rig.loop.waitIdle();
  for (Rgba const &pixel : rig.pixels(64)) {
    CHECK(near(pixel, {0, 0, 255, 255}));
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_pass_that_reads_a_memory_another_wrote_without_declaring_it_is_a_hazard_the_layer_reports_and_one_that_declares_it_is_not") {
  GPU_WORLD(world);
  if (!world.instance->syncValidationRequested()) {
    MESSAGE("skipped: the loader has no VK_EXT_layer_settings, so the synchronization validation could not be asked for");
    return;
  }
  Rig rig(world);
  auto make = [&](std::uint64_t bytes) {
    auto buffer = Buffer::create(*world.device, BufferInfo{.size = bytes, .usage = vk::BufferUsageFlagBits::eTransferSrc | vk::BufferUsageFlagBits::eTransferDst,
                                                           .use = MemoryUse::GpuOnly});
    REQUIRE_MESSAGE(buffer.has_value(), buffer.error());
    return std::move(*buffer);
  };
  Buffer source = make(1024);
  Buffer middle = make(1024);
  auto twoCopies = [&](bool declared) {
    Frame frame = rig.loop.begin();
    rig.graph.clear();
    MemoryId const sourceMemory = rig.graph.importMemory("source", MemoryImport{.bytes = 1024, .startsIn = Usage::TransferSrc, .endsIn = Usage::TransferSrc});
    MemoryId const middleMemory = rig.graph.importMemory("middle", MemoryImport{.bytes = 1024, .startsIn = std::nullopt, .endsIn = std::nullopt});
    MemoryId const out = rig.readbackMemory();
    rig.graph.addPass("fill middle", PassKind::Transfer, [&](PassBuilder &b) {
      b.readMemory(sourceMemory, Usage::TransferSrc);
      b.writeMemory(middleMemory, Usage::TransferDst);
      b.keep();
      return RecordFunction([&](PassContext &context) {
        context.commands().copyBuffer(source.handle(), middle.handle(), vk::BufferCopy{0, 0, 1024});
      });
    });
    rig.graph.addPass("read middle", PassKind::Transfer, [&](PassBuilder &b) {
      if (declared) {
        b.readMemory(middleMemory, Usage::TransferSrc);
      }
      b.writeMemory(out, Usage::TransferDst);
      b.keep();
      return RecordFunction([&](PassContext &context) {
        context.commands().copyBuffer(middle.handle(), rig.readback.handle(), vk::BufferCopy{0, 0, 1024});
      });
    });
    ExecuteStats const stats = rig.executor.run(rig.graph, frame);
    CHECK(stats.recorded);
    rig.loop.submit(frame);
    rig.loop.waitIdle();
  };
  twoCopies(true);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
  twoCopies(false);
  // The control of every synchronization test: a graph whose declarations are wrong must make the layer say so.
  CHECK(world.validationMessages() >= 1);
  CHECK(world.validationText().find("SYNC-HAZARD-READ-AFTER-WRITE") != std::string::npos);
}

TEST_CASE("a_sampled_transient_has_a_bindless_slot_that_stays_with_its_image_and_goes_back_with_it") {
  GPU_WORLD(world);
  auto bindless = BindlessSet::create(*world.device, {.maxTextures = 64, .anisotropy = 1.0f});
  REQUIRE_MESSAGE(bindless.has_value(), bindless.error());
  Rig rig(world, 1, 1, bindless->get());
  std::uint32_t const liveBefore = (*bindless)->counts().live;
  std::vector<std::uint32_t> indices;
  auto frameWithSampling = [&] {
    Frame frame = rig.loop.begin();
    rig.graph.clear();
    ImageId const hdr = rig.graph.createImage("hdr", ImageDesc{vk::Format::eR16G16B16A16Sfloat, {8, 8}});
    ImageId const back = rig.graph.createImage("back", ImageDesc{colorFormat, {8, 8}});
    rig.graph.addPass("scene", PassKind::Raster, [&](PassBuilder &b) {
      b.colorOutput(hdr, AttachmentOp::clearColor(0.5f, 0.5f, 0.5f, 1.0f));
      return RecordFunction([](PassContext &) {});
    });
    rig.graph.addPass("present", PassKind::Raster, [&](PassBuilder &b) {
      b.sampled(hdr);
      b.colorOutput(back, AttachmentOp::clearColor(0, 0, 0, 1));
      b.keep();
      return RecordFunction([&, hdr](PassContext &context) { indices.push_back(context.textureOf(hdr)); });
    });
    REQUIRE(rig.executor.run(rig.graph, frame).recorded);
    rig.loop.submit(frame);
  };
  frameWithSampling();
  frameWithSampling();
  rig.loop.waitIdle();
  REQUIRE(indices.size() == 2);
  CHECK(indices[0] >= BindlessSet::reservedSlots);
  CHECK(indices[1] == indices[0]); // the same image, so the same slot
  CHECK((*bindless)->counts().live == liveBefore + 1);
  CHECK(rig.executor.pool().stats().textures == 1);
  // Two frames that do not ask for the image (keep is one round) give it back, and the slot with it.
  for (int i = 0; i < 2; ++i) {
    Frame frame = rig.loop.begin();
    rig.graph.clear();
    REQUIRE(rig.executor.run(rig.graph, frame).recorded);
    rig.loop.submit(frame);
  }
  rig.loop.waitIdle();
  CHECK((*bindless)->counts().live == liveBefore);
  CHECK(rig.executor.pool().stats().textures == 0);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_empty_graph_costs_a_frame_next_to_nothing_and_the_barrier_structures_are_the_plan_s_fields") {
  // The conversion from a plan's barrier to the structure Vulkan takes keeps every field.
  Barrier const barrier{.srcStage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        .srcAccess = vk::AccessFlagBits2::eColorAttachmentWrite,
                        .dstStage = vk::PipelineStageFlagBits2::eFragmentShader,
                        .dstAccess = vk::AccessFlagBits2::eShaderSampledRead,
                        .oldLayout = vk::ImageLayout::eColorAttachmentOptimal,
                        .newLayout = vk::ImageLayout::eShaderReadOnlyOptimal};
  vk::ImageMemoryBarrier2 const image = toImageBarrier(barrier, vk::Image{}, vk::ImageAspectFlagBits::eDepth);
  CHECK(image.srcStageMask == barrier.srcStage);
  CHECK(image.srcAccessMask == barrier.srcAccess);
  CHECK(image.dstStageMask == barrier.dstStage);
  CHECK(image.dstAccessMask == barrier.dstAccess);
  CHECK(image.oldLayout == barrier.oldLayout);
  CHECK(image.newLayout == barrier.newLayout);
  CHECK(image.srcQueueFamilyIndex == vk::QueueFamilyIgnored);
  CHECK(image.dstQueueFamilyIndex == vk::QueueFamilyIgnored);
  CHECK(image.subresourceRange.aspectMask == vk::ImageAspectFlagBits::eDepth);
  CHECK(image.subresourceRange.levelCount == vk::RemainingMipLevels);
  CHECK(image.subresourceRange.layerCount == vk::RemainingArrayLayers);
  vk::MemoryBarrier2 const memory = toMemoryBarrier(barrier);
  CHECK(memory.srcStageMask == barrier.srcStage);
  CHECK(memory.srcAccessMask == barrier.srcAccess);
  CHECK(memory.dstStageMask == barrier.dstStage);
  CHECK(memory.dstAccessMask == barrier.dstAccess);

  GPU_WORLD(world);
  Rig rig(world);
  for (int frameNumber = 0; frameNumber < 4; ++frameNumber) {
    Frame frame = rig.loop.begin();
    rig.graph.clear();
    ExecuteStats const stats = rig.executor.run(rig.graph, frame);
    CHECK(stats.recorded);
    CHECK(stats.passes == 0);
    CHECK(stats.barrierCalls == 0);
    rig.loop.submit(frame);
  }
  rig.loop.waitIdle();
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("each_pass_that_is_recorded_is_a_zone_of_the_profiler_named_for_it_and_a_culled_pass_is_not") {
  GPU_WORLD(world);
  Rig rig(world);
  support::ProfilerSession const session;
  Frame frame = rig.loop.begin();
  rig.graph.clear();
  ImageId const shown = rig.graph.createImage("shown", ImageDesc{colorFormat, {4, 4}});
  ImageId const unseen = rig.graph.createImage("unseen", ImageDesc{colorFormat, {4, 4}});
  MemoryId const out = rig.readbackMemory();
  rig.graph.addPass("clear shown", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(shown, AttachmentOp::clearColor(0, 0, 0, 1));
    return RecordFunction([](PassContext &) {});
  });
  rig.graph.addPass("clear unseen", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(unseen, AttachmentOp::clearColor(1, 1, 1, 1));
    return RecordFunction([](PassContext &) {});
  });
  rig.addCopyOut(shown, {4, 4}, out);
  ExecuteStats const stats = rig.executor.run(rig.graph, frame);
  rig.loop.submit(frame);
  rig.loop.waitIdle();
  REQUIRE(stats.recorded);
  CHECK(stats.passes == 2);
  CHECK(stats.culled == 1);

  profiler::Capture const capture = profiler::capture();
  std::map<std::string, int> zones;
  for (profiler::ThreadTrack const &thread : capture.threads) {
    for (profiler::ZoneRecord const &zone : thread.zones) {
      ++zones[capture.names[zone.name]];
    }
  }
  CHECK(zones["render.record.clear shown"] == 1);
  CHECK(zones["render.record.copy out"] == 1);
  CHECK(zones.count("render.record.clear unseen") == 0);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}
