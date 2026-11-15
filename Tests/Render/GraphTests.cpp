// The render graph's declaration and compile (Docs/adr/011-render-graph.md), with no GPU: which passes run, how long each transient
// lives, the barriers before each pass, the operations of each attachment, what is refused, and the same questions asked of random graphs
// against a model of the hardware's rules.

#include <doctest/doctest.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <vector>

#include "Assert/Assert.hpp"
#include "Cvar/Console.hpp"
#include "Cvar/Cvar.hpp"
#include "Graph/Graph.hpp"
#include "Graph/GraphCommand.hpp"
#include "GraphSyncModel.hpp"
#include "Math/Random.hpp"

using namespace rhi::graph;
using Access = vk::AccessFlagBits2;
using Stage = vk::PipelineStageFlagBits2;
using Layout = vk::ImageLayout;

namespace {

RecordFunction noop() {
  return [](PassContext &) {};
}

constexpr vk::Extent2D hd{1280, 720};

ImageDesc colorDesc(vk::Extent2D extent = hd) { return ImageDesc{vk::Format::eR16G16B16A16Sfloat, extent}; }
ImageDesc depthDesc(vk::Extent2D extent = hd) { return ImageDesc{vk::Format::eD32Sfloat, extent}; }

ImageImport swapchainImport(vk::Extent2D extent = hd) {
  ImageImport import;
  import.desc = ImageDesc{vk::Format::eB8G8R8A8Srgb, extent};
  import.startsIn = std::nullopt;
  import.endsIn = Usage::Present;
  import.usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eStorage |
                 vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst;
  return import;
}

MemoryImport idleMemory(std::optional<Usage> idle = Usage::AddressRead) {
  MemoryImport import;
  import.bytes = 1 << 20;
  import.startsIn = idle;
  import.endsIn = idle;
  return import;
}

// What a test's failed checks leave: how many, and the last message.
int failedChecks = 0;
std::string lastFailure;

void rememberFailure(assertion::Failure const &failure) {
  ++failedChecks;
  lastFailure = std::string(failure.message);
}

struct Failures {
  Failures() : handler(&rememberFailure) {
    failedChecks = 0;
    lastFailure.clear();
  }
  assertion::ScopedHandler handler;
};

/** The frame of ADR 010 as the graph describes it: an upload, the scene into an HDR image and a depth image, the present pass. */
struct SceneFrame {
  MemoryId pool;
  ImageId hdr;
  ImageId depth;
  ImageId back;
};

SceneFrame addSceneFrame(Graph &graph, vk::Extent2D extent = hd) {
  SceneFrame frame;
  frame.pool = graph.importMemory("mesh.pool", idleMemory());
  frame.back = graph.importImage("backbuffer", swapchainImport(extent));
  frame.hdr = graph.createImage("scene.hdr", colorDesc(extent));
  frame.depth = graph.createImage("scene.depth", depthDesc(extent));
  graph.addPass("upload", PassKind::Transfer, [&](PassBuilder &b) {
    b.writeMemory(frame.pool, Usage::TransferDst);
    b.keep();
    return noop();
  });
  graph.addPass("scene", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(frame.hdr, AttachmentOp::clearColor(0, 0, 0, 1));
    b.depthOutput(frame.depth, AttachmentOp::clearDepth(0));
    b.readMemory(frame.pool, Usage::AddressRead);
    return noop();
  });
  graph.addPass("present", PassKind::Raster, [&](PassBuilder &b) {
    b.sampled(frame.hdr);
    b.colorOutput(frame.back);
    return noop();
  });
  return frame;
}

PlannedBarrier const *barrierOf(PlannedPass const &pass, std::uint32_t resource) {
  for (PlannedBarrier const &barrier : pass.barriers) {
    if (barrier.resource == resource) {
      return &barrier;
    }
  }
  return nullptr;
}

bool mentions(std::vector<std::string> const &lines, std::string_view text) {
  for (std::string const &line : lines) {
    if (line.find(text) != std::string::npos) {
      return true;
    }
  }
  return false;
}

} // namespace

// ---------------------------------------------------------------------------------------------------------------------------------
// Passes and resources
// ---------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("the_passes_of_a_plan_are_the_passes_added_in_the_order_they_were_added_with_what_each_declared") {
  Graph graph;
  SceneFrame const frame = addSceneFrame(graph);
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());
  REQUIRE(plan.passes.size() == 3);
  CHECK(plan.passes[0].name == "upload");
  CHECK(plan.passes[1].name == "scene");
  CHECK(plan.passes[2].name == "present");
  CHECK(plan.passes[0].kind == PassKind::Transfer);
  CHECK(plan.passes[1].kind == PassKind::Raster);
  CHECK(plan.passes[0].kept);
  CHECK_FALSE(plan.passes[1].kept);

  REQUIRE(plan.passes[1].uses.size() == 3);
  CHECK(plan.passes[1].uses[0].resource == frame.hdr.index);
  CHECK(plan.passes[1].uses[0].usage == Usage::ColorWrite);
  CHECK(plan.passes[1].uses[1].resource == frame.depth.index);
  CHECK(plan.passes[1].uses[1].usage == Usage::DepthWrite);
  CHECK(plan.passes[1].uses[2].resource == frame.pool.index);
  CHECK(plan.passes[1].uses[2].usage == Usage::AddressRead);
  CHECK(plan.passes[2].uses[0].usage == Usage::SampledFragment);

  REQUIRE(plan.resources.size() == 4);
  CHECK(plan.resources[frame.pool.index].name == "mesh.pool");
  CHECK(plan.resources[frame.pool.index].kind == ResourceKind::Memory);
  CHECK(plan.resources[frame.hdr.index].name == "scene.hdr");
  CHECK(plan.resources[frame.hdr.index].origin == Origin::Transient);
  CHECK(plan.resources[frame.back.index].origin == Origin::Imported);
  CHECK(graph.passCount() == 3);
  CHECK(graph.resourceCount() == 4);
}

TEST_CASE("a_pass_that_returns_a_function_hands_it_over_once_and_in_the_pass_s_own_place") {
  Failures const failures;
  Graph graph;
  int which = 0;
  ImageId const image = graph.importImage("img", swapchainImport());
  graph.addPass("a", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(image);
    return RecordFunction([&which](PassContext &) { which = 1; });
  });
  graph.addPass("b", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(image, AttachmentOp::keep());
    return RecordFunction([&which](PassContext &) { which = 2; });
  });
  RecordFunction first = graph.takeRecord(0);
  RecordFunction second = graph.takeRecord(1);
  CHECK(static_cast<bool>(first));
  CHECK(static_cast<bool>(second));
  CHECK_FALSE(static_cast<bool>(graph.takeRecord(0))); // moved out already
  CHECK(failedChecks == 0);
  CHECK_FALSE(static_cast<bool>(graph.takeRecord(7)));
  CHECK(failedChecks == 1);
  CHECK(which == 0);
}

TEST_CASE("clearing_a_graph_forgets_everything_and_a_second_compile_gives_the_same_plan") {
  Graph graph;
  addSceneFrame(graph);
  Plan const first = graph.compile();
  Plan const second = graph.compile();
  CHECK(first.barrierCount == second.barrierCount);
  CHECK(first.passes.size() == second.passes.size());
  CHECK(first.transientBytes == second.transientBytes);
  CHECK(formatText(first) == formatText(second));

  graph.clear();
  CHECK(graph.passCount() == 0);
  CHECK(graph.resourceCount() == 0);
  Plan const &empty = graph.compile();
  CHECK(empty.passes.empty());
  CHECK(empty.resources.empty());
  CHECK(empty.ok());
  addSceneFrame(graph);
  CHECK(formatText(graph.compile()) == formatText(first));
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Culling
// ---------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("a_pass_whose_output_nothing_reads_is_culled_with_its_barriers_and_its_transient") {
  Graph graph;
  ImageId const back = graph.importImage("back", swapchainImport());
  ImageId const debug = graph.createImage("debug.view", colorDesc());
  graph.addPass("main", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(back);
    return noop();
  });
  graph.addPass("debug", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(debug, AttachmentOp::clearColor(1, 0, 1, 1));
    return noop();
  });
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());
  CHECK_FALSE(plan.passes[0].culled);
  CHECK(plan.passes[1].culled);
  CHECK(plan.culledPasses == 1);
  CHECK(plan.passes[1].barriers.empty());
  CHECK(plan.passes[1].colors.empty());
  CHECK_FALSE(plan.resources[debug.index].live());
  CHECK(plan.resources[debug.index].firstPass == -1);
  CHECK(plan.resources[debug.index].lastPass == -1);
  CHECK(plan.transientBytes == 0);
  // The culled pass does not count in the barriers either: the swapchain image's two, in and out.
  CHECK(plan.barrierCount == 2);
}

TEST_CASE("a_chain_of_passes_is_live_when_the_last_one_writes_what_must_be_kept_and_a_dead_end_is_not") {
  Graph graph;
  ImageId const back = graph.importImage("back", swapchainImport());
  ImageId const a = graph.createImage("a", colorDesc());
  ImageId const b = graph.createImage("b", colorDesc());
  ImageId const dead = graph.createImage("dead", colorDesc());
  graph.addPass("makeA", PassKind::Raster, [&](PassBuilder &p) {
    p.colorOutput(a, AttachmentOp::clearColor(0, 0, 0, 0));
    return noop();
  });
  graph.addPass("makeDead", PassKind::Raster, [&](PassBuilder &p) {
    p.sampled(a);
    p.colorOutput(dead);
    return noop();
  });
  graph.addPass("makeB", PassKind::Raster, [&](PassBuilder &p) {
    p.sampled(a);
    p.colorOutput(b);
    return noop();
  });
  graph.addPass("final", PassKind::Raster, [&](PassBuilder &p) {
    p.sampled(b);
    p.colorOutput(back);
    return noop();
  });
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());
  CHECK_FALSE(plan.passes[0].culled);
  CHECK(plan.passes[1].culled);
  CHECK_FALSE(plan.passes[2].culled);
  CHECK_FALSE(plan.passes[3].culled);
  // `a` is read by the culled pass too, but its last live use is `makeB`.
  CHECK(plan.resources[a.index].lastPass == 2);
  CHECK_FALSE(plan.resources[dead.index].live());
}

TEST_CASE("a_kept_pass_runs_whatever_reads_it_and_pulls_in_the_passes_it_reads_from") {
  Graph graph;
  MemoryId const pool = graph.importMemory("pool", idleMemory(std::nullopt));
  ImageId const source = graph.createImage("source", colorDesc());
  graph.addPass("makeSource", PassKind::Compute, [&](PassBuilder &b) {
    b.writeImage(source, Usage::StorageWrite);
    return noop();
  });
  graph.addPass("copyOut", PassKind::Transfer, [&](PassBuilder &b) {
    b.readImage(source, Usage::TransferSrc);
    b.writeMemory(pool, Usage::TransferDst);
    b.keep();
    return noop();
  });
  graph.addPass("alone", PassKind::Compute, [&](PassBuilder &b) {
    b.readMemory(pool, Usage::UniformRead);
    return noop();
  });
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());
  CHECK_FALSE(plan.passes[0].culled);
  CHECK_FALSE(plan.passes[1].culled);
  CHECK(plan.passes[2].culled); // reads only, and nothing needs what it does
}

TEST_CASE("a_pass_whose_whole_result_is_overwritten_before_anyone_reads_it_is_culled_and_one_that_is_blended_over_is_not") {
  auto build = [](AttachmentOp second, bool &firstCulled) {
    Graph graph;
    ImageId const back = graph.importImage("back", swapchainImport());
    ImageId const x = graph.createImage("x", colorDesc());
    graph.addPass("first", PassKind::Raster, [&](PassBuilder &b) {
      b.colorOutput(x, AttachmentOp::clearColor(1, 1, 1, 1));
      return noop();
    });
    graph.addPass("second", PassKind::Raster, [&](PassBuilder &b) {
      b.colorOutput(x, second);
      return noop();
    });
    graph.addPass("final", PassKind::Raster, [&](PassBuilder &b) {
      b.sampled(x);
      b.colorOutput(back);
      return noop();
    });
    Plan const &plan = graph.compile();
    firstCulled = plan.passes[0].culled;
    CHECK(plan.ok());
    CHECK_FALSE(plan.passes[1].culled);
  };
  bool culled = false;
  build(AttachmentOp::clearColor(0, 0, 0, 0), culled);
  CHECK(culled);
  build(AttachmentOp::dontCare(), culled);
  CHECK(culled);
  build(AttachmentOp::keep(), culled);
  CHECK_FALSE(culled);
}

TEST_CASE("a_write_to_memory_is_never_taken_for_an_overwrite_so_two_writers_of_a_pool_both_run_when_it_is_read") {
  Graph graph;
  MemoryId const pool = graph.importMemory("pool", idleMemory());
  graph.addPass("uploadA", PassKind::Transfer, [&](PassBuilder &b) {
    b.writeMemory(pool, Usage::TransferDst);
    return noop();
  });
  graph.addPass("uploadB", PassKind::Transfer, [&](PassBuilder &b) {
    b.writeMemory(pool, Usage::TransferDst);
    return noop();
  });
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());
  CHECK_FALSE(plan.passes[0].culled); // a copy writes a range of the pool, not all of it
  CHECK_FALSE(plan.passes[1].culled);
  // The second waits for the first.
  PlannedBarrier const *barrier = barrierOf(plan.passes[1], pool.index);
  REQUIRE(barrier);
  CHECK(barrier->barrier.srcAccess == Access::eTransferWrite);
}

TEST_CASE("an_import_with_no_state_to_be_left_in_is_not_an_output_and_one_with_a_state_is") {
  for (bool const mustEnd : {false, true}) {
    Graph graph;
    ImageImport import = swapchainImport();
    import.endsIn = mustEnd ? std::optional<Usage>(Usage::Present) : std::nullopt;
    ImageId const image = graph.importImage("img", import);
    graph.addPass("draw", PassKind::Raster, [&](PassBuilder &b) {
      b.colorOutput(image);
      return noop();
    });
    Plan const &plan = graph.compile();
    CHECK(plan.ok());
    CHECK(plan.passes[0].culled == !mustEnd);
  }
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Lifetimes
// ---------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("each_resource_has_its_first_and_last_live_pass_and_the_stage_of_its_first_use") {
  Graph graph;
  SceneFrame const frame = addSceneFrame(graph);
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());
  PlannedResource const &hdr = plan.resources[frame.hdr.index];
  CHECK(hdr.firstPass == 1);
  CHECK(hdr.lastPass == 2);
  CHECK(hdr.firstStage == Stage::eColorAttachmentOutput);
  PlannedResource const &depth = plan.resources[frame.depth.index];
  CHECK(depth.firstPass == 1);
  CHECK(depth.lastPass == 1);
  CHECK(depth.firstStage == (Stage::eEarlyFragmentTests | Stage::eLateFragmentTests));
  PlannedResource const &pool = plan.resources[frame.pool.index];
  CHECK(pool.firstPass == 0);
  CHECK(pool.lastPass == 1);
  CHECK(pool.firstStage == Stage::eAllTransfer);
  // The swapchain image is first touched by the present pass, in the colour output stage: what the submit's wait names.
  PlannedResource const &back = plan.resources[frame.back.index];
  CHECK(back.firstPass == 2);
  CHECK(back.firstStage == Stage::eColorAttachmentOutput);
}

TEST_CASE("the_first_barrier_of_an_image_imported_with_no_contents_has_the_stage_of_its_first_use_as_its_source") {
  // The swapchain image is made available by the semaphore of its acquire, which the submit waits on at the stage of the image's first use. The
  // transition out of Undefined is a write that only a barrier with that stage in its first scope orders after the wait: a source of none was
  // the fault that the first windowed run found: SYNC-HAZARD-WRITE-AFTER-READ against vkAcquireNextImageKHR on the swapchain images.
  Graph graph;
  SceneFrame const frame = addSceneFrame(graph);
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());
  PlannedBarrier const *back = barrierOf(plan.passes[2], frame.back.index);
  REQUIRE(back != nullptr);
  CHECK(back->barrier.srcStage == Stage::eColorAttachmentOutput);
  CHECK(back->barrier.srcStage == plan.resources[frame.back.index].firstStage); // the very stage the submit's wait names
  CHECK(back->barrier.srcAccess == vk::AccessFlags2{});                         // nothing to make visible: the image has no contents
  CHECK(back->barrier.dstStage == Stage::eColorAttachmentOutput);
  CHECK(back->barrier.dstAccess == vk::AccessFlagBits2::eColorAttachmentWrite);
  CHECK(back->barrier.oldLayout == vk::ImageLayout::eUndefined);
  CHECK(back->barrier.newLayout == vk::ImageLayout::eColorAttachmentOptimal);
  // A transient is not acquired: its pool's frame slot is idle by the time the frame comes round, and its first transition waits for nothing.
  PlannedBarrier const *hdr = barrierOf(plan.passes[1], frame.hdr.index);
  PlannedBarrier const *depth = barrierOf(plan.passes[1], frame.depth.index);
  REQUIRE(hdr != nullptr);
  REQUIRE(depth != nullptr);
  CHECK(hdr->barrier.srcStage == vk::PipelineStageFlags2{});
  CHECK(depth->barrier.srcStage == vk::PipelineStageFlags2{});
}

TEST_CASE("an_image_imported_with_contents_keeps_the_source_of_the_use_it_was_left_in_and_gains_no_stage") {
  Graph graph;
  ImageImport history = swapchainImport();
  history.startsIn = Usage::SampledFragment;
  history.endsIn = std::nullopt;
  ImageId const image = graph.importImage("history", history);
  graph.addPass("redraw", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(image);
    b.keep();
    return noop();
  });
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());
  PlannedBarrier const *barrier = barrierOf(plan.passes[0], image.index);
  REQUIRE(barrier != nullptr);
  CHECK(barrier->barrier.srcStage == Stage::eFragmentShader); // what the last use read it in, and not the stage of the use that comes
  CHECK(barrier->barrier.dstStage == Stage::eColorAttachmentOutput);
  CHECK(barrier->barrier.oldLayout == vk::ImageLayout::eShaderReadOnlyOptimal);
}

TEST_CASE("a_compute_pass_that_first_uses_the_acquired_image_gives_its_stage_to_the_source_and_to_the_waits_stage") {
  Graph graph;
  ImageId const back = graph.importImage("back", swapchainImport());
  graph.addPass("fill", PassKind::Compute, [&](PassBuilder &b) {
    b.writeImage(back, Usage::StorageWrite);
    return noop();
  });
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());
  PlannedBarrier const *barrier = barrierOf(plan.passes[0], back.index);
  REQUIRE(barrier != nullptr);
  CHECK(plan.resources[back.index].firstStage == Stage::eComputeShader);
  CHECK(barrier->barrier.srcStage == Stage::eComputeShader);
  CHECK(barrier->barrier.srcStage == plan.resources[back.index].firstStage);
  CHECK(barrier->barrier.oldLayout == vk::ImageLayout::eUndefined);
  CHECK(barrier->barrier.newLayout == vk::ImageLayout::eGeneral);
}

TEST_CASE("only_the_first_barrier_of_an_acquired_image_starts_from_the_stage_of_its_first_use") {
  // A source stage that is wider than the use before it is a wait for nothing: harmless to the hazard model, a cost to the GPU. The later
  // barriers of an image that was acquired start from what the passes did to it, and the stage of the first use is not among them.
  Graph graph;
  ImageId const back = graph.importImage("back", swapchainImport());
  ImageId const side = graph.createImage("side", colorDesc());
  graph.addPass("fill", PassKind::Compute, [&](PassBuilder &b) {
    b.writeImage(back, Usage::StorageWrite);
    return noop();
  });
  graph.addPass("draw", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(back, AttachmentOp::keep());
    return noop();
  });
  graph.addPass("sample", PassKind::Raster, [&](PassBuilder &b) {
    b.sampled(back);
    b.colorOutput(side, AttachmentOp::clearColor(0, 0, 0, 0));
    b.keep();
    return noop();
  });
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());
  REQUIRE(plan.culledPasses == 0);
  PlannedBarrier const *first = barrierOf(plan.passes[0], back.index);
  PlannedBarrier const *second = barrierOf(plan.passes[1], back.index);
  PlannedBarrier const *third = barrierOf(plan.passes[2], back.index);
  REQUIRE(first != nullptr);
  REQUIRE(second != nullptr);
  REQUIRE(third != nullptr);
  CHECK(first->barrier.srcStage == Stage::eComputeShader); // the acquire
  CHECK(second->barrier.srcStage == Stage::eComputeShader); // what the compute pass did
  CHECK(second->barrier.srcAccess == Access::eShaderStorageWrite);
  CHECK(third->barrier.srcStage == Stage::eColorAttachmentOutput); // what the draw did, and not the compute stage of the first use
  CHECK(third->barrier.srcAccess == Access::eColorAttachmentWrite);
}

TEST_CASE("a_transient_is_made_with_the_flags_of_the_live_passes_that_use_it_and_a_culled_pass_adds_none") {
  Graph graph;
  ImageId const back = graph.importImage("back", swapchainImport());
  ImageId const x = graph.createImage("x", colorDesc());
  graph.addPass("make", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(x, AttachmentOp::clearColor(0, 0, 0, 0));
    return noop();
  });
  graph.addPass("use", PassKind::Raster, [&](PassBuilder &b) {
    b.sampled(x);
    b.colorOutput(back);
    return noop();
  });
  graph.addPass("debugStorage", PassKind::Compute, [&](PassBuilder &b) {
    b.readImage(x, Usage::StorageRead);
    return noop();
  });
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());
  CHECK(plan.passes[2].culled);
  CHECK(plan.resources[x.index].usage == (vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled));
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Barriers
// ---------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("the_scene_frame_has_the_barriers_its_declarations_need_and_no_other") {
  Graph graph;
  SceneFrame const frame = addSceneFrame(graph);
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());
  CHECK(plan.barrierCount == 7);

  // upload: the pool's reads of the frame before are waited for (an execution dependency).
  REQUIRE(plan.passes[0].barriers.size() == 1);
  PlannedBarrier const &upload = plan.passes[0].barriers[0];
  CHECK(upload.resource == frame.pool.index);
  CHECK(upload.kind == ResourceKind::Memory);
  CHECK(upload.from == Usage::AddressRead);
  CHECK(upload.to == Usage::TransferDst);
  CHECK(upload.barrier.srcStage == (Stage::eVertexShader | Stage::eFragmentShader | Stage::eComputeShader));
  CHECK(upload.barrier.srcAccess == vk::AccessFlags2{});
  CHECK(upload.barrier.dstStage == Stage::eAllTransfer);
  CHECK(upload.barrier.dstAccess == Access::eTransferWrite);

  // scene: the two transients' first uses, which wait for nothing, and the pool made visible to the draw.
  REQUIRE(plan.passes[1].barriers.size() == 3);
  PlannedBarrier const *hdr = barrierOf(plan.passes[1], frame.hdr.index);
  REQUIRE(hdr);
  CHECK_FALSE(hdr->from);
  CHECK(hdr->barrier.srcStage == vk::PipelineStageFlags2{});
  CHECK(hdr->barrier.srcAccess == vk::AccessFlags2{});
  CHECK(hdr->barrier.dstStage == Stage::eColorAttachmentOutput);
  CHECK(hdr->barrier.oldLayout == Layout::eUndefined);
  CHECK(hdr->barrier.newLayout == Layout::eColorAttachmentOptimal);
  PlannedBarrier const *depth = barrierOf(plan.passes[1], frame.depth.index);
  REQUIRE(depth);
  CHECK(depth->barrier.srcStage == vk::PipelineStageFlags2{});
  CHECK(depth->barrier.newLayout == Layout::eDepthStencilAttachmentOptimal);
  PlannedBarrier const *pool = barrierOf(plan.passes[1], frame.pool.index);
  REQUIRE(pool);
  CHECK(pool->from == Usage::TransferDst);
  CHECK(pool->to == Usage::AddressRead);
  CHECK(pool->barrier.srcStage == Stage::eAllTransfer);
  CHECK(pool->barrier.srcAccess == Access::eTransferWrite);
  CHECK(pool->barrier.dstAccess == Access::eShaderStorageRead);

  // present: the HDR image becomes a sampled image, and the swapchain image is taken from its acquired state.
  REQUIRE(plan.passes[2].barriers.size() == 2);
  PlannedBarrier const *sampled = barrierOf(plan.passes[2], frame.hdr.index);
  REQUIRE(sampled);
  CHECK(sampled->from == Usage::ColorWrite);
  CHECK(sampled->to == Usage::SampledFragment);
  CHECK(sampled->barrier.srcStage == Stage::eColorAttachmentOutput);
  CHECK(sampled->barrier.srcAccess == Access::eColorAttachmentWrite);
  CHECK(sampled->barrier.dstStage == Stage::eFragmentShader);
  CHECK(sampled->barrier.oldLayout == Layout::eColorAttachmentOptimal);
  CHECK(sampled->barrier.newLayout == Layout::eShaderReadOnlyOptimal);
  PlannedBarrier const *back = barrierOf(plan.passes[2], frame.back.index);
  REQUIRE(back);
  // Its source is the stage the submit waits on the acquire at (the colour output), so that the transition is ordered after the wait.
  CHECK(back->barrier.srcStage == Stage::eColorAttachmentOutput);
  CHECK(back->barrier.srcAccess == vk::AccessFlags2{});
  CHECK(back->barrier.oldLayout == Layout::eUndefined);
  CHECK(back->barrier.newLayout == Layout::eColorAttachmentOptimal);

  // After the last pass: the swapchain image goes to the presentation engine; the pool is already in the state it must be left in.
  REQUIRE(plan.finalBarriers.size() == 1);
  CHECK(plan.finalBarriers[0].resource == frame.back.index);
  CHECK(plan.finalBarriers[0].to == Usage::Present);
  CHECK(plan.finalBarriers[0].barrier.srcStage == Stage::eColorAttachmentOutput);
  CHECK(plan.finalBarriers[0].barrier.srcAccess == Access::eColorAttachmentWrite);
  CHECK(plan.finalBarriers[0].barrier.dstStage == vk::PipelineStageFlags2{});
  CHECK(plan.finalBarriers[0].barrier.newLayout == Layout::ePresentSrcKHR);
}

TEST_CASE("an_image_used_by_two_passes_in_the_same_layout_and_a_read_after_a_read_need_no_barrier_between_them") {
  Graph graph;
  ImageId const back = graph.importImage("back", swapchainImport());
  ImageId const x = graph.createImage("x", colorDesc());
  graph.addPass("make", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(x, AttachmentOp::clearColor(0, 0, 0, 0));
    return noop();
  });
  graph.addPass("readA", PassKind::Raster, [&](PassBuilder &b) {
    b.sampled(x);
    b.colorOutput(back);
    return noop();
  });
  graph.addPass("readB", PassKind::Raster, [&](PassBuilder &b) {
    b.sampled(x);
    b.colorOutput(back, AttachmentOp::keep());
    return noop();
  });
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());
  CHECK(barrierOf(plan.passes[1], x.index));
  CHECK_FALSE(barrierOf(plan.passes[2], x.index));
  // The second pass blends over the first one's colour: a write after a write, with the same layout.
  PlannedBarrier const *blend = barrierOf(plan.passes[2], back.index);
  REQUIRE(blend);
  CHECK(blend->barrier.srcAccess == Access::eColorAttachmentWrite);
  CHECK_FALSE(blend->barrier.changesLayout());
}

TEST_CASE("an_import_that_is_left_where_it_started_has_no_final_barrier_and_one_left_elsewhere_has_one") {
  Graph graph;
  MemoryId const pool = graph.importMemory("pool", idleMemory(std::nullopt));
  MemoryId const readback = graph.importMemory("readback", MemoryImport{.bytes = 4096, .startsIn = std::nullopt, .endsIn = Usage::HostRead});
  graph.addPass("fill", PassKind::Transfer, [&](PassBuilder &b) {
    b.writeMemory(pool, Usage::TransferDst);
    b.writeMemory(readback, Usage::TransferDst);
    return noop();
  });
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());
  // `pool` has no state it must end in, so nothing needs the pass but the read-back; both are written by the same pass, which runs.
  REQUIRE(plan.finalBarriers.size() == 1);
  CHECK(plan.finalBarriers[0].resource == readback.index);
  CHECK(plan.finalBarriers[0].from == Usage::TransferDst);
  CHECK(plan.finalBarriers[0].to == Usage::HostRead);
  CHECK(plan.finalBarriers[0].barrier.srcStage == Stage::eAllTransfer);
  CHECK(plan.finalBarriers[0].barrier.srcAccess == Access::eTransferWrite);
  CHECK(plan.finalBarriers[0].barrier.dstStage == Stage::eHost);
  CHECK(plan.finalBarriers[0].barrier.dstAccess == Access::eHostRead);
}

TEST_CASE("an_import_no_live_pass_touches_is_left_alone_even_when_it_has_a_state_to_end_in") {
  Graph graph;
  ImageId const back = graph.importImage("back", swapchainImport());
  MemoryId const untouched = graph.importMemory("untouched", idleMemory());
  ImageId const other = graph.importImage("other", swapchainImport());
  graph.addPass("draw", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(back);
    return noop();
  });
  (void)untouched;
  (void)other;
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());
  REQUIRE(plan.finalBarriers.size() == 1);
  CHECK(plan.finalBarriers[0].resource == back.index);
  CHECK(plan.barrierCount == 2);
}

TEST_CASE("a_depth_image_tested_and_sampled_in_one_pass_takes_the_read_only_depth_layout_once") {
  Graph graph;
  ImageId const back = graph.importImage("back", swapchainImport());
  ImageId const depth = graph.createImage("depth", depthDesc());
  ImageId const color = graph.createImage("color", colorDesc());
  graph.addPass("depthPre", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(color, AttachmentOp::clearColor(0, 0, 0, 0));
    b.depthOutput(depth, AttachmentOp::clearDepth(0));
    return noop();
  });
  graph.addPass("resolve", PassKind::Raster, [&](PassBuilder &b) {
    b.sampled(color);
    b.depthTest(depth);
    b.sampled(depth);
    b.colorOutput(back);
    return noop();
  });
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());
  PlannedBarrier const *barrier = barrierOf(plan.passes[1], depth.index);
  REQUIRE(barrier);
  CHECK(barrier->barrier.oldLayout == Layout::eDepthStencilAttachmentOptimal);
  CHECK(barrier->barrier.newLayout == Layout::eDepthStencilReadOnlyOptimal);
  CHECK(barrier->barrier.srcAccess == Access::eDepthStencilAttachmentWrite);
  CHECK(barrier->barrier.dstStage == (Stage::eEarlyFragmentTests | Stage::eLateFragmentTests | Stage::eFragmentShader));
  CHECK(barrier->barrier.dstAccess == (Access::eDepthStencilAttachmentRead | Access::eShaderSampledRead));
  // One barrier for the one resource, and the read-only attachment is neither cleared nor stored.
  int forDepth = 0;
  for (PlannedBarrier const &each : plan.passes[1].barriers) {
    forDepth += each.resource == depth.index;
  }
  CHECK(forDepth == 1);
  REQUIRE(plan.passes[1].depth);
  CHECK(plan.passes[1].depth->readOnly);
  CHECK_FALSE(plan.passes[1].depth->store);
  CHECK(plan.passes[1].depth->op.load == AttachmentLoad::Load);
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Attachments
// ---------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("an_attachment_clears_what_it_is_told_to_and_stores_only_what_a_later_pass_or_the_owner_wants") {
  Graph graph;
  SceneFrame const frame = addSceneFrame(graph);
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());

  PlannedPass const &scene = plan.passes[1];
  REQUIRE(scene.colors.size() == 1);
  CHECK(scene.colors[0].image == frame.hdr);
  CHECK(scene.colors[0].op.load == AttachmentLoad::Clear);
  CHECK(scene.colors[0].op.color == std::array<float, 4>{0, 0, 0, 1});
  CHECK(scene.colors[0].store); // the present pass samples it
  REQUIRE(scene.depth);
  CHECK(scene.depth->image == frame.depth);
  CHECK(scene.depth->op.load == AttachmentLoad::Clear);
  CHECK(scene.depth->op.depth == 0.0f); // reverse-Z
  CHECK_FALSE(scene.depth->store);      // nothing reads it after the pass: the graph found that out, nobody said so
  CHECK_FALSE(scene.depth->readOnly);
  CHECK(scene.renderArea == hd);

  PlannedPass const &present = plan.passes[2];
  REQUIRE(present.colors.size() == 1);
  CHECK(present.colors[0].image == frame.back);
  CHECK(present.colors[0].op.load == AttachmentLoad::DontCare);
  CHECK(present.colors[0].store); // an import that must be left with its picture
  CHECK_FALSE(present.depth);
}

TEST_CASE("a_depth_image_a_later_pass_samples_is_stored_and_one_it_only_tests_is_not") {
  Graph graph;
  ImageId const back = graph.importImage("back", swapchainImport());
  ImageId const shadow = graph.createImage("shadow", depthDesc({1024, 1024}));
  ImageId const color = graph.createImage("color", colorDesc());
  graph.addPass("shadow", PassKind::Raster, [&](PassBuilder &b) {
    b.depthOutput(shadow, AttachmentOp::clearDepth(1));
    return noop();
  });
  graph.addPass("main", PassKind::Raster, [&](PassBuilder &b) {
    b.sampled(shadow);
    b.colorOutput(color, AttachmentOp::clearColor(0, 0, 0, 0));
    return noop();
  });
  graph.addPass("final", PassKind::Raster, [&](PassBuilder &b) {
    b.sampled(color);
    b.colorOutput(back);
    return noop();
  });
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());
  REQUIRE(plan.passes[0].depth);
  CHECK(plan.passes[0].depth->store);
  CHECK(plan.passes[0].colors.empty());
  CHECK(plan.passes[0].renderArea == vk::Extent2D{1024, 1024});
  CHECK(plan.passes[1].colors[0].store);
}

TEST_CASE("a_color_attachment_that_keeps_what_is_there_is_a_blend_and_loads_it") {
  Graph graph;
  ImageId const back = graph.importImage("back", swapchainImport());
  graph.addPass("first", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(back, AttachmentOp::clearColor(0.25f, 0.5f, 0.75f, 1));
    return noop();
  });
  graph.addPass("overlay", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(back, AttachmentOp::keep());
    return noop();
  });
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());
  CHECK(plan.passes[0].uses[0].usage == Usage::ColorWrite);
  CHECK(plan.passes[1].uses[0].usage == Usage::ColorBlend);
  CHECK(plan.passes[0].colors[0].store);
  CHECK(plan.passes[1].colors[0].op.load == AttachmentLoad::Load);
  CHECK(plan.passes[0].colors[0].op.color == std::array<float, 4>{0.25f, 0.5f, 0.75f, 1});
}

TEST_CASE("an_external_pass_declares_its_usages_and_gets_no_attachments_of_the_graph") {
  Graph graph;
  ImageId const back = graph.importImage("back", swapchainImport());
  graph.addPass("own rendering", PassKind::External, [&](PassBuilder &b) {
    b.writeImage(back, Usage::StorageWrite);
    return noop();
  });
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());
  CHECK(plan.passes[0].colors.empty());
  CHECK_FALSE(plan.passes[0].depth);
  PlannedBarrier const *barrier = barrierOf(plan.passes[0], back.index);
  REQUIRE(barrier);
  CHECK(barrier->barrier.newLayout == Layout::eGeneral);
}

// ---------------------------------------------------------------------------------------------------------------------------------
// What is refused
// ---------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("a_read_of_a_transient_that_nothing_wrote_is_refused_with_the_pass_and_the_resource") {
  Failures const failures;
  Graph graph;
  ImageId const back = graph.importImage("back", swapchainImport());
  ImageId const x = graph.createImage("never.written", colorDesc());
  graph.addPass("reader", PassKind::Raster, [&](PassBuilder &b) {
    b.sampled(x);
    b.colorOutput(back);
    return noop();
  });
  Plan const &plan = graph.compile();
  CHECK_FALSE(plan.ok());
  CHECK(failedChecks == 1);
  CHECK(mentions(plan.problems, "pass 'reader' reads 'never.written' with SampledFragment and nothing before it wrote"));
  CHECK(lastFailure.find("never.written") != std::string::npos);
  CHECK(lastFailure.find("the render graph is wrong") != std::string::npos);
}

TEST_CASE("a_blend_or_a_load_as_the_first_use_of_an_image_with_no_contents_is_refused") {
  Failures const failures;
  for (AttachmentOp const &op : {AttachmentOp::keep()}) {
    Graph graph;
    ImageId const back = graph.importImage("back", swapchainImport());
    ImageId const x = graph.createImage("x", colorDesc());
    graph.addPass("blendFirst", PassKind::Raster, [&](PassBuilder &b) {
      b.colorOutput(x, op);
      return noop();
    });
    graph.addPass("final", PassKind::Raster, [&](PassBuilder &b) {
      b.sampled(x);
      b.colorOutput(back);
      return noop();
    });
    Plan const &plan = graph.compile();
    CHECK_FALSE(plan.ok());
    CHECK(mentions(plan.problems, "pass 'blendFirst' reads 'x' with ColorBlend"));
  }
  // The swapchain image has no contents when it is acquired either.
  Graph graph;
  ImageId const back = graph.importImage("back", swapchainImport());
  graph.addPass("overlay", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(back, AttachmentOp::keep());
    return noop();
  });
  CHECK(mentions(graph.compile().problems, "pass 'overlay' reads 'back'"));
}

TEST_CASE("an_import_that_starts_in_a_state_may_be_read_first") {
  Graph graph;
  ImageImport import = swapchainImport();
  import.startsIn = Usage::SampledFragment;
  import.endsIn = Usage::SampledFragment;
  ImageId const history = graph.importImage("history", import);
  ImageId const back = graph.importImage("back", swapchainImport());
  graph.addPass("use", PassKind::Raster, [&](PassBuilder &b) {
    b.sampled(history);
    b.colorOutput(back);
    return noop();
  });
  Plan const &plan = graph.compile();
  CHECK(plan.ok());
  // Already in the layout, with no write outstanding: no barrier, and none at the end.
  CHECK_FALSE(barrierOf(plan.passes[0], history.index));
  for (PlannedBarrier const &barrier : plan.finalBarriers) {
    CHECK(barrier.resource != history.index);
  }
}

TEST_CASE("a_usage_the_kind_of_the_pass_cannot_do_is_refused") {
  Failures const failures;
  Graph graph;
  ImageId const x = graph.createImage("x", colorDesc());
  MemoryId const m = graph.importMemory("m", idleMemory());
  graph.addPass("transferDrawing", PassKind::Transfer, [&](PassBuilder &b) {
    b.colorOutput(x);
    return noop();
  });
  graph.addPass("computeDrawing", PassKind::Compute, [&](PassBuilder &b) {
    b.readMemory(m, Usage::VertexRead);
    return noop();
  });
  graph.addPass("rasterCopy", PassKind::Raster, [&](PassBuilder &b) {
    b.writeMemory(m, Usage::TransferDst);
    return noop();
  });
  Plan const &plan = graph.compile();
  CHECK_FALSE(plan.ok());
  CHECK(mentions(plan.problems, "pass 'transferDrawing' is transfer and cannot declare ColorWrite on 'x'"));
  CHECK(mentions(plan.problems, "pass 'computeDrawing' is compute and cannot declare VertexRead on 'm'"));
  CHECK(mentions(plan.problems, "pass 'rasterCopy' is raster and cannot declare TransferDst on 'm'"));
}

TEST_CASE("an_image_usage_on_a_memory_and_a_memory_usage_on_an_image_are_refused_and_so_is_the_wrong_kind_of_handle") {
  Failures const failures;
  Graph graph;
  ImageId const image = graph.createImage("image", colorDesc());
  MemoryId const memory = graph.importMemory("memory", idleMemory());
  graph.addPass("mixed", PassKind::External, [&](PassBuilder &b) {
    b.readMemory(memory, Usage::SampledFragment);
    b.readImage(image, Usage::VertexRead);
    b.readMemory(MemoryId{image.index}, Usage::UniformRead);
    b.readImage(ImageId{memory.index}, Usage::SampledFragment);
    b.readImage(ImageId{99}, Usage::SampledFragment);
    return noop();
  });
  Plan const &plan = graph.compile();
  CHECK_FALSE(plan.ok());
  CHECK(mentions(plan.problems, "declares SampledFragment on 'memory', which is not a use of a memory"));
  CHECK(mentions(plan.problems, "declares VertexRead on 'image', which is not a use of an image"));
  CHECK(mentions(plan.problems, "uses 'image' as a memory and it is an image"));
  CHECK(mentions(plan.problems, "uses 'memory' as an image and it is a memory"));
  CHECK(mentions(plan.problems, "uses a resource that is not in this graph"));
}

TEST_CASE("a_read_that_names_a_usage_that_writes_and_a_write_that_names_one_that_does_not_are_refused") {
  Failures const failures;
  Graph graph;
  ImageId const image = graph.createImage("image", colorDesc());
  MemoryId const memory = graph.importMemory("memory", idleMemory());
  graph.addPass("confused", PassKind::External, [&](PassBuilder &b) {
    b.readImage(image, Usage::StorageWrite);
    b.writeImage(image, Usage::StorageRead);
    b.readMemory(memory, Usage::TransferDst);
    b.writeMemory(memory, Usage::UniformRead);
    return noop();
  });
  Plan const &plan = graph.compile();
  CHECK_FALSE(plan.ok());
  CHECK(mentions(plan.problems, "reads an image with StorageWrite, which writes"));
  CHECK(mentions(plan.problems, "writes an image with StorageRead, which does not write"));
  CHECK(mentions(plan.problems, "reads a memory with TransferDst, which writes"));
  CHECK(mentions(plan.problems, "writes a memory with UniformRead, which does not write"));
}

TEST_CASE("a_transfer_pass_cannot_sample") {
  Failures const failures;
  Graph graph;
  ImageId const image = graph.importImage("image", swapchainImport());
  graph.addPass("copy", PassKind::Transfer, [&](PassBuilder &b) {
    b.sampled(image);
    return noop();
  });
  CHECK(mentions(graph.compile().problems, "pass 'copy' is transfer and cannot sample"));
}

TEST_CASE("sampling_an_image_the_pass_also_draws_into_is_refused_with_both_uses_named") {
  Failures const failures;
  Graph graph;
  ImageId const x = graph.createImage("x", colorDesc());
  graph.addPass("feedback", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(x, AttachmentOp::clearColor(0, 0, 0, 0));
    b.sampled(x);
    b.keep();
    return noop();
  });
  Plan const &plan = graph.compile();
  CHECK_FALSE(plan.ok());
  CHECK(mentions(plan.problems, "pass 'feedback' uses 'x' as ColorWrite and as SampledFragment at once, in different layouts"));
}

TEST_CASE("a_depth_attachment_on_a_colour_format_and_a_colour_attachment_on_a_depth_format_are_refused") {
  Failures const failures;
  Graph graph;
  ImageId const color = graph.createImage("color", colorDesc());
  ImageId const depth = graph.createImage("depth", depthDesc());
  graph.addPass("wrongWay", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(depth, AttachmentOp::clearColor(0, 0, 0, 0));
    b.depthOutput(color, AttachmentOp::clearDepth(0));
    b.keep();
    return noop();
  });
  Plan const &plan = graph.compile();
  CHECK_FALSE(plan.ok());
  CHECK(mentions(plan.problems, "uses 'depth' (D32Sfloat) as a colour attachment"));
  CHECK(mentions(plan.problems, "uses 'color' (R16G16B16A16Sfloat) as a depth attachment"));
}

TEST_CASE("attachments_of_different_sizes_are_refused_and_so_is_a_raster_pass_with_none_and_one_with_two_depth_images") {
  Failures const failures;
  Graph graph;
  ImageId const big = graph.createImage("big", colorDesc({1280, 720}));
  ImageId const small = graph.createImage("small", colorDesc({640, 360}));
  ImageId const depthA = graph.createImage("depthA", depthDesc());
  ImageId const depthB = graph.createImage("depthB", depthDesc());
  MemoryId const m = graph.importMemory("m", idleMemory());
  graph.addPass("mismatch", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(big, AttachmentOp::clearColor(0, 0, 0, 0));
    b.colorOutput(small, AttachmentOp::clearColor(0, 0, 0, 0));
    b.keep();
    return noop();
  });
  graph.addPass("twoDepths", PassKind::Raster, [&](PassBuilder &b) {
    b.depthOutput(depthA, AttachmentOp::clearDepth(0));
    b.depthOutput(depthB, AttachmentOp::clearDepth(0));
    b.keep();
    return noop();
  });
  graph.addPass("nothingToDrawInto", PassKind::Raster, [&](PassBuilder &b) {
    b.readMemory(m, Usage::AddressRead);
    b.keep();
    return noop();
  });
  Plan const &plan = graph.compile();
  CHECK_FALSE(plan.ok());
  CHECK(mentions(plan.problems, "pass 'mismatch' has attachments of different sizes or sample counts ('small' is 640x360)"));
  CHECK(mentions(plan.problems, "pass 'twoDepths' has two depth attachments"));
  CHECK(mentions(plan.problems, "raster pass 'nothingToDrawInto' has no attachment to draw into"));
}

TEST_CASE("a_depth_test_that_neither_clears_nor_loads_is_refused") {
  Failures const failures;
  Graph graph;
  ImageId const depth = graph.createImage("depth", depthDesc());
  graph.addPass("depthOnly", PassKind::Raster, [&](PassBuilder &b) {
    b.depthOutput(depth, AttachmentOp::dontCare());
    b.keep();
    return noop();
  });
  CHECK(mentions(graph.compile().problems, "pass 'depthOnly' depth-tests an image it does not clear or load"));
}

TEST_CASE("a_pass_that_returns_no_function_is_refused") {
  Failures const failures;
  Graph graph;
  graph.addPass("empty", PassKind::Raster, [&](PassBuilder &b) {
    b.keep();
    return RecordFunction{};
  });
  CHECK(mentions(graph.compile().problems, "pass 'empty' returned no function to record with"));
}

TEST_CASE("an_import_made_without_a_flag_a_live_pass_needs_is_refused_and_one_with_no_flags_given_is_not_checked") {
  Failures const failures;
  Graph graph;
  ImageImport weak = swapchainImport();
  weak.usage = vk::ImageUsageFlagBits::eColorAttachment;
  ImageId const back = graph.importImage("weak.back", weak);
  ImageId const x = graph.createImage("x", colorDesc());
  graph.addPass("make", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(x, AttachmentOp::clearColor(0, 0, 0, 0));
    return noop();
  });
  graph.addPass("sampleIt", PassKind::Raster, [&](PassBuilder &b) {
    b.sampled(x);
    b.colorOutput(back);
    return noop();
  });
  graph.addPass("sampleBack", PassKind::Raster, [&](PassBuilder &b) {
    b.sampled(back);
    b.colorOutput(x, AttachmentOp::keep());
    b.keep();
    return noop();
  });
  CHECK(mentions(graph.compile().problems, "imported image 'weak.back' was made without"));

  Failures const again;
  Graph unchecked;
  ImageImport anything = swapchainImport();
  anything.usage = {};
  ImageId const free = unchecked.importImage("free", anything);
  unchecked.addPass("use", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(free);
    return noop();
  });
  CHECK(unchecked.compile().ok());
  CHECK(failedChecks == 0);
}

TEST_CASE("an_empty_description_a_wrong_import_state_and_a_pass_inside_a_setup_are_refused") {
  Failures const failures;
  Graph graph;
  graph.createImage("no.format", ImageDesc{vk::Format::eUndefined, hd});
  graph.createImage("no.extent", ImageDesc{vk::Format::eR8G8B8A8Unorm, {0, 720}});
  ImageImport import = swapchainImport();
  import.endsIn = Usage::UniformRead;
  graph.importImage("wrong.state", import);
  graph.importMemory("wrong.memory.state", MemoryImport{.bytes = 1, .startsIn = Usage::Present, .endsIn = std::nullopt});
  Plan const &plan = graph.compile();
  CHECK(mentions(plan.problems, "transient image 'no.format' has no format or an empty extent"));
  CHECK(mentions(plan.problems, "transient image 'no.extent' has no format or an empty extent"));
  CHECK(mentions(plan.problems, "imported image 'wrong.state' starts or ends in UniformRead, which is not a use of an image"));
  CHECK(mentions(plan.problems, "imported memory 'wrong.memory.state' starts or ends in Present, which is not a use of a memory"));

  Failures const nested;
  Graph graph2;
  graph2.addPass("outer", PassKind::External, [&](PassBuilder &) {
    graph2.addPass("inner", PassKind::External, [](PassBuilder &) { return noop(); });
    return noop();
  });
  CHECK(failedChecks == 1);
}

TEST_CASE("a_transient_that_is_written_and_never_read_is_a_warning_and_not_an_error") {
  Failures const failures;
  Graph graph;
  ImageId const lonely = graph.createImage("lonely", colorDesc());
  ImageId const used = graph.createImage("used", colorDesc());
  ImageId const back = graph.importImage("back", swapchainImport());
  graph.addPass("writeLonely", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(lonely, AttachmentOp::clearColor(0, 0, 0, 0));
    b.keep();
    return noop();
  });
  graph.addPass("makeUsed", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(used, AttachmentOp::clearColor(0, 0, 0, 0));
    return noop();
  });
  graph.addPass("final", PassKind::Raster, [&](PassBuilder &b) {
    b.sampled(used);
    b.colorOutput(back);
    return noop();
  });
  Plan const &plan = graph.compile();
  CHECK(plan.ok());
  CHECK(failedChecks == 0);
  CHECK(plan.warnings.size() == 1);
  CHECK(mentions(plan.warnings, "transient 'lonely' is written and never read"));
  // A depth buffer that only the pass's own test reads is not "never read".
  Graph depthOnly;
  ImageId const depth = depthOnly.createImage("depth", depthDesc());
  ImageId const target = depthOnly.importImage("target", swapchainImport());
  depthOnly.addPass("draw", PassKind::Raster, [&](PassBuilder &b) {
    b.depthOutput(depth, AttachmentOp::clearDepth(0));
    b.colorOutput(target);
    return noop();
  });
  CHECK(depthOnly.compile().warnings.empty());
}

TEST_CASE("every_problem_is_listed_in_the_one_check_that_fails_and_a_clean_graph_fails_none") {
  Failures const failures;
  Graph clean;
  addSceneFrame(clean);
  CHECK(clean.compile().ok());
  CHECK(failedChecks == 0);

  Graph broken;
  ImageId const a = broken.createImage("a", colorDesc());
  ImageId const b = broken.createImage("b", colorDesc());
  broken.addPass("p", PassKind::Raster, [&](PassBuilder &pass) {
    pass.sampled(a);
    pass.sampled(b);
    pass.colorOutput(a, AttachmentOp::keep());
    pass.keep();
    return noop();
  });
  Plan const &plan = broken.compile();
  CHECK(failedChecks == 1);
  CHECK(plan.problems.size() >= 2);
  for (std::string const &problem : plan.problems) {
    CHECK(lastFailure.find(problem) != std::string::npos);
  }
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Memory, aliasing and cost
// ---------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("the_transients_of_the_scene_frame_are_alive_together_so_nothing_could_alias") {
  Graph graph;
  addSceneFrame(graph);
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());
  CHECK(plan.transientBytes == 1280ull * 720 * 8 + 1280ull * 720 * 4);
  CHECK(plan.peakBytes == plan.transientBytes);
  CHECK(plan.aliasableBytes == 0);
}

TEST_CASE("two_transients_that_are_never_alive_together_could_share_the_smaller_one_s_bytes") {
  Graph graph;
  ImageId const back = graph.importImage("back", swapchainImport());
  ImageId const first = graph.createImage("first", colorDesc());
  ImageId const second = graph.createImage("second", ImageDesc{vk::Format::eR8G8B8A8Unorm, hd});
  graph.addPass("makeFirst", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(first, AttachmentOp::clearColor(0, 0, 0, 0));
    return noop();
  });
  graph.addPass("useFirst", PassKind::Raster, [&](PassBuilder &b) {
    b.sampled(first);
    b.colorOutput(back);
    return noop();
  });
  graph.addPass("makeSecond", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(second, AttachmentOp::clearColor(0, 0, 0, 0));
    return noop();
  });
  graph.addPass("useSecond", PassKind::Raster, [&](PassBuilder &b) {
    b.sampled(second);
    b.colorOutput(back, AttachmentOp::keep());
    return noop();
  });
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());
  std::uint64_t const firstBytes = 1280ull * 720 * 8;
  std::uint64_t const secondBytes = 1280ull * 720 * 4;
  CHECK(plan.transientBytes == firstBytes + secondBytes);
  CHECK(plan.peakBytes == firstBytes);
  CHECK(plan.aliasableBytes == secondBytes);
}

TEST_CASE("an_image_is_sized_by_its_format_extent_and_samples") {
  CHECK(bytesOf(ImageDesc{vk::Format::eR16G16B16A16Sfloat, {2560, 1440}}) == 2560ull * 1440 * 8);
  CHECK(bytesOf(ImageDesc{vk::Format::eD32Sfloat, {2560, 1440}}) == 2560ull * 1440 * 4);
  CHECK(bytesOf(ImageDesc{vk::Format::eR8G8B8A8Unorm, {3, 5}}) == 60);
  CHECK(bytesOf(ImageDesc{vk::Format::eR8G8B8A8Unorm, {3, 5}, vk::SampleCountFlagBits::e4}) == 240);
  CHECK(bytesOf(ImageDesc{vk::Format::eUndefined, {3, 5}}) == 0);
  CHECK(isDepthFormat(vk::Format::eD32Sfloat));
  CHECK(isDepthFormat(vk::Format::eD24UnormS8Uint));
  CHECK_FALSE(isDepthFormat(vk::Format::eR32Sfloat));
  CHECK(aspectOf(vk::Format::eD32Sfloat) == vk::ImageAspectFlagBits::eDepth);
  CHECK(aspectOf(vk::Format::eD24UnormS8Uint) == (vk::ImageAspectFlagBits::eDepth | vk::ImageAspectFlagBits::eStencil));
  CHECK(aspectOf(vk::Format::eR8G8B8A8Unorm) == vk::ImageAspectFlagBits::eColor);
}

namespace {

/**
 * A chain of `passes` raster passes over about 1.2 images and 0.25 memories each: pass p samples what p - 1 drew and reads a memory, and the
 * last one draws into the swapchain image. `resources` comes out near 1.5 times `passes` (30 for 20, 300 for 200).
 */
void buildChain(Graph &graph, int passes, int images, int memories) {
  ImageId const back = graph.importImage("back", swapchainImport());
  std::vector<ImageId> image;
  for (int i = 0; i < images; ++i) {
    image.push_back(graph.createImage("t" + std::to_string(i), colorDesc()));
  }
  std::vector<MemoryId> memory;
  for (int i = 0; i < memories; ++i) {
    memory.push_back(graph.importMemory("m" + std::to_string(i), idleMemory()));
  }
  for (int p = 0; p < passes; ++p) {
    graph.addPass("pass" + std::to_string(p), PassKind::Raster, [&](PassBuilder &b) {
      if (p == passes - 1) {
        b.sampled(image[static_cast<std::size_t>(p - 1)]);
        b.colorOutput(back);
      } else {
        if (p > 0) {
          b.sampled(image[static_cast<std::size_t>(p - 1)]);
        }
        b.colorOutput(image[static_cast<std::size_t>(p)], AttachmentOp::clearColor(0, 0, 0, 0));
      }
      b.readMemory(memory[static_cast<std::size_t>(p % memories)], Usage::AddressRead);
      return noop();
    });
  }
}

struct ChainCost {
  double compileMicroseconds = 0;
  double buildAndCompileMicroseconds = 0;
};

/** The mean cost, over `rounds`, of `compile()` alone and of declaring the whole graph again (`clear`, every pass) and compiling it. */
ChainCost measureChain(int passes, int images, int memories, int rounds) {
  Graph graph;
  buildChain(graph, passes, images, memories);
  Plan const &first = graph.compile();
  REQUIRE(first.ok());
  CHECK(first.passes.size() == static_cast<std::size_t>(passes));
  CHECK(first.resources.size() == static_cast<std::size_t>(images + memories + 1));
  CHECK(first.culledPasses == 0);
  ChainCost cost;
  auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < rounds; ++i) {
    graph.compile();
  }
  cost.compileMicroseconds = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count() / rounds;
  start = std::chrono::steady_clock::now();
  for (int i = 0; i < rounds; ++i) {
    graph.clear();
    buildChain(graph, passes, images, memories);
    graph.compile();
  }
  cost.buildAndCompileMicroseconds = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count() / rounds;
  return cost;
}

} // namespace

TEST_CASE("compiling_twenty_passes_over_thirty_resources_costs_next_to_nothing") {
  // The gate of the record is 50 microseconds in Release (a frame is 6,000 at 164 Hz); a Debug build is 10 to 20 times slower, so the bound
  // is that gate only where optimization is on, and a guard against something quadratic or an allocation in a loop everywhere else.
  ChainCost const cost = measureChain(20, 24, 5, 400);
  MESSAGE("20 passes, 30 resources: compile ", cost.compileMicroseconds, " us; declare and compile ", cost.buildAndCompileMicroseconds, " us");
#ifdef NDEBUG
  CHECK(cost.compileMicroseconds < 50.0);
#else
  CHECK(cost.compileMicroseconds < 2000.0);
#endif
  CHECK(cost.buildAndCompileMicroseconds < 5000.0);
}

TEST_CASE("compiling_two_hundred_passes_over_three_hundred_resources_grows_in_proportion_to_their_number") {
  ChainCost const small = measureChain(20, 24, 5, 400);
  ChainCost const large = measureChain(200, 240, 59, 40);
  MESSAGE("200 passes, 300 resources: compile ", large.compileMicroseconds, " us; declare and compile ", large.buildAndCompileMicroseconds, " us");
  // Ten times the passes and resources cost about ten times: nothing quadratic. The bound is twenty times, for a noisy machine.
  CHECK(large.compileMicroseconds < 20.0 * small.compileMicroseconds + 50.0);
  CHECK(large.buildAndCompileMicroseconds < 20.0 * small.buildAndCompileMicroseconds + 500.0);
#ifdef NDEBUG
  CHECK(large.compileMicroseconds < 500.0);
#endif
}

// ---------------------------------------------------------------------------------------------------------------------------------
// The text, and the dot
// ---------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("the_text_of_a_plan_names_the_passes_the_barriers_the_attachments_and_the_culled") {
  Graph graph;
  addSceneFrame(graph);
  ImageId const extra = graph.createImage("debug.view", colorDesc());
  graph.addPass("debug", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(extra, AttachmentOp::clearColor(1, 0, 1, 1));
    return noop();
  });
  std::string const text = formatText(graph.compile());
  CHECK(text.find("render graph: 4 passes (1 culled), 7 barriers") != std::string::npos);
  CHECK(text.find("0 upload [transfer] kept") != std::string::npos);
  CHECK(text.find("1 scene [raster]") != std::string::npos);
  CHECK(text.find("3 debug [raster] CULLED") != std::string::npos);
  CHECK(text.find("uses mesh.pool as TransferDst") != std::string::npos);
  CHECK(text.find("scene.hdr: (nothing) -> ColorWrite, Undefined -> ColorAttachmentOptimal") != std::string::npos);
  CHECK(text.find("scene.hdr: ColorWrite -> SampledFragment, ColorAttachmentOptimal -> ShaderReadOnlyOptimal") != std::string::npos);
  CHECK(text.find("colour scene.hdr load clear store") != std::string::npos);
  CHECK(text.find("depth scene.depth load clear don't store") != std::string::npos);
  CHECK(text.find("after the last pass:") != std::string::npos);
  CHECK(text.find("backbuffer: ColorWrite -> Present") != std::string::npos);
  CHECK(text.find("scene.hdr [transient,") != std::string::npos);
  CHECK(text.find("debug.view [transient,") != std::string::npos);
  CHECK(text.find("not used") != std::string::npos);
  CHECK(text.find("0.0 MiB aliasable") != std::string::npos);
}

TEST_CASE("the_text_of_a_plan_with_a_problem_says_so") {
  Failures const failures;
  Graph graph;
  ImageId const x = graph.createImage("x", colorDesc());
  graph.addPass("reader", PassKind::Raster, [&](PassBuilder &b) {
    b.sampled(x);
    b.colorOutput(x);
    b.keep();
    return noop();
  });
  std::string const text = formatText(graph.compile());
  CHECK(text.find("ERROR: ") != std::string::npos);
}

TEST_CASE("the_dot_of_a_plan_has_a_node_for_each_pass_and_an_edge_from_each_writer_to_the_passes_that_use_what_it_wrote") {
  Graph graph;
  addSceneFrame(graph);
  ImageId const extra = graph.createImage("debug.view", colorDesc());
  graph.addPass("debug", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(extra, AttachmentOp::clearColor(1, 0, 1, 1));
    return noop();
  });
  std::string const dot = formatDot(graph.compile());
  CHECK(dot.rfind("digraph render_graph {", 0) == 0);
  CHECK(dot.find("p0 [label=\"upload\\ntransfer\"];") != std::string::npos);
  CHECK(dot.find("p3 [label=\"debug\\nraster\", style=dashed];") != std::string::npos);
  CHECK(dot.find("p0 -> p1 [label=\"mesh.pool\"];") != std::string::npos);
  CHECK(dot.find("p1 -> p2 [label=\"scene.hdr\"];") != std::string::npos);
  CHECK(dot.find("-> p3") == std::string::npos); // nothing reads the debug view, and it is culled
  CHECK(dot.find("}\n") == dot.size() - 2);
}

TEST_CASE("the_text_of_the_scene_frame_is_the_golden_text") {
  Graph graph;
  addSceneFrame(graph);
  std::string const expected = R"graph(render graph: 3 passes (0 culled), 7 barriers, transients 10.5 MiB (at most 10.5 MiB alive, 0.0 MiB aliasable)
  0 upload [transfer] kept
      uses mesh.pool as TransferDst
    barrier before:
      mesh.pool: AddressRead -> TransferDst, { VertexShader | FragmentShader | ComputeShader } None -> { AllTransfer } { TransferWrite }
  1 scene [raster]
      uses scene.hdr as ColorWrite
      uses scene.depth as DepthWrite
      uses mesh.pool as AddressRead
    barrier before:
      scene.hdr: (nothing) -> ColorWrite, Undefined -> ColorAttachmentOptimal, None None -> { ColorAttachmentOutput } { ColorAttachmentWrite }
      scene.depth: (nothing) -> DepthWrite, Undefined -> DepthStencilAttachmentOptimal, None None -> { EarlyFragmentTests | LateFragmentTests } { DepthStencilAttachmentRead | DepthStencilAttachmentWrite }
      mesh.pool: TransferDst -> AddressRead, { AllTransfer } { TransferWrite } -> { VertexShader | FragmentShader | ComputeShader } { ShaderStorageRead }
      colour scene.hdr load clear store
      depth scene.depth load clear don't store
  2 present [raster]
      uses scene.hdr as SampledFragment
      uses backbuffer as ColorWrite
    barrier before:
      scene.hdr: ColorWrite -> SampledFragment, ColorAttachmentOptimal -> ShaderReadOnlyOptimal, { ColorAttachmentOutput } { ColorAttachmentWrite } -> { FragmentShader } { ShaderSampledRead }
      backbuffer: (nothing) -> ColorWrite, Undefined -> ColorAttachmentOptimal, { ColorAttachmentOutput } None -> { ColorAttachmentOutput } { ColorAttachmentWrite }
      colour backbuffer load don't care store
  after the last pass:
      backbuffer: ColorWrite -> Present, ColorAttachmentOptimal -> PresentSrcKHR, { ColorAttachmentOutput } { ColorAttachmentWrite } -> None None
resources:
  mesh.pool [imported, memory, 1.0 MiB] passes 0 to 1
  backbuffer [imported, B8G8R8A8Srgb 1280x720, 3.5 MiB] passes 2 to 2
  scene.hdr [transient, R16G16B16A16Sfloat 1280x720, 7.0 MiB] passes 1 to 2
  scene.depth [transient, D32Sfloat 1280x720, 3.5 MiB] passes 1 to 1
)graph";
  // Read in the order the passes were added, so the text is the same on every machine and every run.
  CHECK(formatText(graph.compile()) == expected);
  CHECK(formatText(graph.compile()) == expected);
}

namespace {

/** Whether the text is the subset of Graphviz `formatDot` writes: a header, one statement to a line, edges between declared nodes. */
bool parsesAsTheDotSubset(std::string const &text) {
  std::vector<std::string> lines;
  std::size_t from = 0;
  while (from < text.size()) {
    std::size_t const end = text.find('\n', from);
    if (end == std::string::npos) {
      return false; // every line, the last included, ends with a line end
    }
    lines.push_back(text.substr(from, end - from));
    from = end + 1;
  }
  if (lines.size() < 3 || lines.front() != "digraph render_graph {" || lines.back() != "}") {
    return false;
  }
  static std::regex const attribute(R"(^  (rankdir=LR|node \[shape=box\]);$)");
  static std::regex const node(R"re(^  p(\d+) \[label="([^"\\]|\\.)*"(, style=dashed)?\];$)re");
  static std::regex const edge(R"re(^  p(\d+) -> p(\d+) \[label="([^"\\]|\\.)*"\];$)re");
  std::set<std::string> declared;
  for (std::size_t i = 1; i + 1 < lines.size(); ++i) {
    std::smatch match;
    if (std::regex_match(lines[i], attribute)) {
      continue;
    }
    if (std::regex_match(lines[i], match, node)) {
      declared.insert(match[1].str());
      continue;
    }
    if (std::regex_match(lines[i], match, edge)) {
      if (declared.count(match[1].str()) == 0 || declared.count(match[2].str()) == 0) {
        return false;
      }
      continue;
    }
    return false;
  }
  return !declared.empty();
}

} // namespace

TEST_CASE("the_dot_of_a_plan_parses_as_the_graphviz_subset_it_writes_and_the_checker_refuses_what_is_not") {
  Graph graph;
  addSceneFrame(graph);
  ImageId const extra = graph.createImage("debug.view", colorDesc());
  graph.addPass("debug", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(extra, AttachmentOp::clearColor(1, 0, 1, 1));
    return noop();
  });
  std::string const dot = formatDot(graph.compile());
  CHECK(parsesAsTheDotSubset(dot));
  // A resource or a pass whose name needs escaping stays one valid line.
  Graph odd;
  ImageId const quoted = odd.createImage("a \"quoted\" name\\", colorDesc());
  odd.addPass("pass \"one\"\nsecond line", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(quoted, AttachmentOp::clearColor(0, 0, 0, 1));
    b.keep();
    return noop();
  });
  ImageId const sink = odd.createImage("sink", colorDesc());
  odd.addPass("two", PassKind::Raster, [&](PassBuilder &b) {
    b.sampled(quoted);
    b.colorOutput(sink, AttachmentOp::clearColor(0, 0, 0, 1));
    b.keep();
    return noop();
  });
  std::string const oddDot = formatDot(odd.compile());
  CHECK(parsesAsTheDotSubset(oddDot));
  CHECK(oddDot.find("p0 [label=\"pass \\\"one\\\" second line\\nraster\"];") != std::string::npos);
  CHECK(oddDot.find("p0 -> p1 [label=\"a \\\"quoted\\\" name\\\\\"];") != std::string::npos);

  // The checker is not a rubber stamp: each of these breaks one rule.
  CHECK_FALSE(parsesAsTheDotSubset(""));
  CHECK_FALSE(parsesAsTheDotSubset("digraph render_graph {\n}\n"));
  CHECK_FALSE(parsesAsTheDotSubset(dot.substr(0, dot.size() - 2)));                              // no closing brace line end
  CHECK_FALSE(parsesAsTheDotSubset("graph render_graph {\n  p0 [label=\"x\"];\n}\n"));            // not a digraph
  CHECK_FALSE(parsesAsTheDotSubset("digraph render_graph {\n  p0 [label=\"x\"]\n}\n"));           // a statement with no semicolon
  CHECK_FALSE(parsesAsTheDotSubset("digraph render_graph {\n  p0 [label=\"x];\n}\n"));            // an unterminated string
  CHECK_FALSE(parsesAsTheDotSubset("digraph render_graph {\n  p0 [label=\"x\"];\n  p0 -> p9 [label=\"y\"];\n}\n")); // an edge to nothing
  CHECK(parsesAsTheDotSubset("digraph render_graph {\n  p0 [label=\"x\"];\n  p1 [label=\"y\"];\n  p0 -> p1 [label=\"z\"];\n}\n"));
}

TEST_CASE("render_graph_in_the_console_prints_the_text_and_the_dot_of_the_plan_and_refuses_what_it_does_not_know") {
  Graph graph;
  addSceneFrame(graph);
  Plan const &plan = graph.compile();
  cvar::Registry registry;
  cvar::Console console{registry};
  Plan const *shown = &plan;
  REQUIRE(console.addCommand("render", renderUsage, "Show the render graph.",
                             [&shown](std::span<std::string const> arguments) { return renderCommand(arguments, shown); }));

  auto const trimmed = [](std::string text) {
    while (!text.empty() && text.back() == '\n') {
      text.pop_back();
    }
    return text;
  };
  cvar::CommandResult const bare = console.execute("render graph");
  CHECK(bare.ok);
  CHECK(bare.text == trimmed(formatText(plan)));
  CHECK(console.execute("render graph text").text == bare.text);
  cvar::CommandResult const dot = console.execute("render graph dot");
  CHECK(dot.ok);
  CHECK(dot.text == trimmed(formatDot(plan)));
  CHECK(parsesAsTheDotSubset(dot.text + "\n"));
  CHECK(dot.text != bare.text);

  for (char const *line : {"render", "render passes", "render graph svg", "render graph dot extra", "render graph text dot"}) {
    cvar::CommandResult const refused = console.execute(line);
    CAPTURE(line);
    CHECK_FALSE(refused.ok);
    CHECK(refused.text.find(renderUsage) != std::string::npos);
  }
  CHECK(console.execute("render passes").text.find("'passes'") != std::string::npos);
  CHECK(console.execute("render graph svg").text.find("'svg'") != std::string::npos);

  // Nothing compiled yet is said, and is not a failure.
  shown = nullptr;
  cvar::CommandResult const none = console.execute("render graph dot");
  CHECK(none.ok);
  CHECK(none.text == "no render graph has been compiled yet");
  CHECK(console.execute("help render").ok);
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Random graphs, against the model
// ---------------------------------------------------------------------------------------------------------------------------------

namespace {

enum class Api : std::uint8_t { Color, Depth, DepthTest, Sampled, ReadImage, WriteImage, ReadMemory, WriteMemory };

struct UseDesc {
  Api api = Api::Color;
  std::uint32_t resource = 0;
  Usage usage = Usage::ColorWrite;
  AttachmentOp op;
};

struct PassDesc {
  PassKind kind = PassKind::Raster;
  bool keep = false;
  std::vector<UseDesc> uses;
};

struct ResourceDesc {
  bool image = true;
  bool depth = false;
  bool imported = false;
  std::optional<Usage> startsIn;
  std::optional<Usage> endsIn;
};

struct GraphDesc {
  std::vector<ResourceDesc> resources;
  std::vector<PassDesc> passes;
};

/** The image and memory usages a pass of each kind may declare, split by what they do to the contents. */
struct Choices {
  std::vector<Usage> imageWrites;
  std::vector<Usage> imageReads;
  std::vector<Usage> memoryWrites;
  std::vector<Usage> memoryReads;
};

Choices choicesFor(PassKind kind) {
  Choices choices;
  for (Usage usage : {Usage::StorageRead, Usage::StorageWrite, Usage::StorageReadWrite, Usage::TransferSrc, Usage::TransferDst, Usage::SampledCompute,
                      Usage::VertexRead, Usage::IndexRead, Usage::IndirectRead, Usage::UniformRead, Usage::AddressRead}) {
    UsageInfo const &row = info(usage);
    if (!allowedIn(kind, usage)) {
      continue;
    }
    (row.scope.writes ? (row.onImage ? choices.imageWrites : choices.memoryWrites) : (row.onImage ? choices.imageReads : choices.memoryReads)).push_back(usage);
    if (row.onImage && row.onMemory) {
      (row.scope.writes ? choices.memoryWrites : choices.memoryReads).push_back(usage);
    }
  }
  return choices;
}

GraphDesc randomGraph(math::Stream &random) {
  GraphDesc desc;
  // The swapchain-like import first, then 2 to 4 colour images, a depth image and 1 or 2 memories.
  desc.resources.push_back(ResourceDesc{true, false, true, std::nullopt, Usage::Present});
  std::uint32_t const colors = 2 + random.below(3u);
  for (std::uint32_t i = 0; i < colors; ++i) {
    ResourceDesc resource;
    resource.imported = random.below(4u) == 0;
    if (resource.imported && random.below(2u) == 0) {
      resource.startsIn = Usage::SampledFragment;
      resource.endsIn = Usage::SampledFragment;
    } else if (resource.imported) {
      resource.endsIn = random.below(2u) == 0 ? std::optional<Usage>(Usage::SampledFragment) : std::nullopt;
    }
    desc.resources.push_back(resource);
  }
  desc.resources.push_back(ResourceDesc{true, true, false, std::nullopt, std::nullopt});
  std::uint32_t const memories = 1 + random.below(2u);
  for (std::uint32_t i = 0; i < memories; ++i) {
    ResourceDesc resource;
    resource.image = false;
    resource.imported = true;
    if (random.below(2u) == 0) {
      resource.startsIn = Usage::AddressRead;
      resource.endsIn = Usage::AddressRead;
    }
    desc.resources.push_back(resource);
  }

  std::vector<char> hasContents(desc.resources.size(), 0);
  for (std::size_t i = 0; i < desc.resources.size(); ++i) {
    hasContents[i] = desc.resources[i].image && desc.resources[i].startsIn.has_value();
  }
  std::vector<std::uint32_t> colorIds;
  std::uint32_t depthId = 0;
  std::vector<std::uint32_t> memoryIds;
  for (std::uint32_t i = 0; i < desc.resources.size(); ++i) {
    if (!desc.resources[i].image) {
      memoryIds.push_back(i);
    } else if (desc.resources[i].depth) {
      depthId = i;
    } else {
      colorIds.push_back(i);
    }
  }

  std::uint32_t const passCount = 3 + random.below(9u);
  for (std::uint32_t p = 0; p < passCount; ++p) {
    PassDesc pass;
    std::uint32_t const kindPick = random.below(4u);
    pass.kind = kindPick < 2 ? PassKind::Raster : kindPick == 2 ? PassKind::Compute : PassKind::Transfer;
    pass.keep = random.below(6u) == 0;
    std::vector<char> usedHere(desc.resources.size(), 0);
    Choices const choices = choicesFor(pass.kind);

    auto pickColor = [&](bool needContents) -> std::optional<std::uint32_t> {
      for (int tries = 0; tries < 8; ++tries) {
        std::uint32_t const id = colorIds[random.below(static_cast<std::uint32_t>(colorIds.size()))];
        if (!usedHere[id] && (!needContents || hasContents[id])) {
          return id;
        }
      }
      return std::nullopt;
    };

    if (pass.kind == PassKind::Raster) {
      // One or two colour attachments (the first may be the swapchain-like import), maybe the depth image.
      std::uint32_t const targets = 1 + random.below(2u);
      for (std::uint32_t t = 0; t < targets; ++t) {
        std::uint32_t const id = (t == 0 && random.below(3u) == 0) ? 0u : pickColor(false).value_or(0u);
        if (usedHere[id]) {
          continue;
        }
        UseDesc use;
        use.api = Api::Color;
        use.resource = id;
        std::uint32_t const op = random.below(hasContents[id] ? 3u : 2u);
        use.op = op == 0 ? AttachmentOp::dontCare() : op == 1 ? AttachmentOp::clearColor(0, 0, 0, 1) : AttachmentOp::keep();
        use.usage = op == 2 ? Usage::ColorBlend : Usage::ColorWrite;
        pass.uses.push_back(use);
        usedHere[id] = 1;
        hasContents[id] = 1;
      }
      if (random.below(2u) == 0 && !usedHere[depthId]) {
        UseDesc use;
        use.api = Api::Depth;
        use.resource = depthId;
        use.usage = Usage::DepthWrite;
        use.op = hasContents[depthId] && random.below(2u) == 0 ? AttachmentOp::keep() : AttachmentOp::clearDepth(0);
        pass.uses.push_back(use);
        usedHere[depthId] = 1;
        hasContents[depthId] = 1;
      } else if (hasContents[depthId] && !usedHere[depthId] && random.below(3u) == 0) {
        UseDesc use;
        use.api = Api::DepthTest;
        use.resource = depthId;
        use.usage = Usage::DepthRead;
        pass.uses.push_back(use);
        usedHere[depthId] = 1;
      }
      if (random.below(2u) == 0) {
        if (std::optional<std::uint32_t> const id = pickColor(true)) {
          UseDesc use;
          use.api = Api::Sampled;
          use.resource = *id;
          use.usage = Usage::SampledFragment;
          pass.uses.push_back(use);
          usedHere[*id] = 1;
        }
      }
    } else {
      std::uint32_t const imageUses = random.below(3u);
      for (std::uint32_t u = 0; u < imageUses; ++u) {
        bool const write = random.below(2u) == 0;
        std::vector<Usage> const &pool = write ? choices.imageWrites : choices.imageReads;
        std::optional<std::uint32_t> const id = pickColor(!write);
        if (!id || pool.empty()) {
          continue;
        }
        Usage const usage = pool[random.below(static_cast<std::uint32_t>(pool.size()))];
        if (!write && !info(usage).onImage) {
          continue;
        }
        bool const readsContents = !scopeOf(usage).writes || usage == Usage::StorageReadWrite;
        if (readsContents && !hasContents[*id]) {
          continue;
        }
        UseDesc use;
        use.api = write ? Api::WriteImage : Api::ReadImage;
        use.resource = *id;
        use.usage = usage;
        pass.uses.push_back(use);
        usedHere[*id] = 1;
        hasContents[*id] = hasContents[*id] || write;
      }
    }
    std::uint32_t const memoryUses = random.below(3u);
    for (std::uint32_t u = 0; u < memoryUses; ++u) {
      std::uint32_t const id = memoryIds[random.below(static_cast<std::uint32_t>(memoryIds.size()))];
      if (usedHere[id]) {
        continue;
      }
      bool const write = pass.kind != PassKind::Raster && random.below(2u) == 0;
      std::vector<Usage> const &pool = write ? choices.memoryWrites : choices.memoryReads;
      if (pool.empty()) {
        continue;
      }
      UseDesc use;
      use.api = write ? Api::WriteMemory : Api::ReadMemory;
      use.resource = id;
      use.usage = pool[random.below(static_cast<std::uint32_t>(pool.size()))];
      pass.uses.push_back(use);
      usedHere[id] = 1;
    }
    if (!pass.uses.empty()) {
      desc.passes.push_back(std::move(pass));
    }
  }
  return desc;
}

void build(Graph &graph, GraphDesc const &desc, std::vector<char> const &skip = {}) {
  for (std::size_t i = 0; i < desc.resources.size(); ++i) {
    ResourceDesc const &resource = desc.resources[i];
    std::string const name = "r" + std::to_string(i);
    if (!resource.image) {
      graph.importMemory(name, MemoryImport{.bytes = 4096, .startsIn = resource.startsIn, .endsIn = resource.endsIn});
    } else if (resource.imported) {
      ImageImport import = swapchainImport();
      import.startsIn = resource.startsIn;
      import.endsIn = resource.endsIn;
      graph.importImage(name, import);
    } else {
      graph.createImage(name, resource.depth ? depthDesc() : colorDesc());
    }
  }
  for (std::size_t p = 0; p < desc.passes.size(); ++p) {
    if (!skip.empty() && skip[p]) {
      continue;
    }
    PassDesc const &pass = desc.passes[p];
    graph.addPass("p" + std::to_string(p), pass.kind, [&](PassBuilder &b) {
      for (UseDesc const &use : pass.uses) {
        switch (use.api) {
        case Api::Color:
          b.colorOutput(ImageId{use.resource}, use.op);
          break;
        case Api::Depth:
          b.depthOutput(ImageId{use.resource}, use.op);
          break;
        case Api::DepthTest:
          b.depthTest(ImageId{use.resource});
          break;
        case Api::Sampled:
          b.sampled(ImageId{use.resource});
          break;
        case Api::ReadImage:
          b.readImage(ImageId{use.resource}, use.usage);
          break;
        case Api::WriteImage:
          b.writeImage(ImageId{use.resource}, use.usage);
          break;
        case Api::ReadMemory:
          b.readMemory(MemoryId{use.resource}, use.usage);
          break;
        case Api::WriteMemory:
          b.writeMemory(MemoryId{use.resource}, use.usage);
          break;
        }
      }
      if (pass.keep) {
        b.keep();
      }
      return noop();
    });
  }
}

/** The steps the model reads for one resource: the merged scope of each live pass that uses it and the barrier made before that pass. */
std::vector<graphtest::Step> stepsOf(Plan const &plan, std::uint32_t resource) {
  std::vector<graphtest::Step> steps;
  for (PlannedPass const &pass : plan.passes) {
    if (pass.culled) {
      continue;
    }
    std::optional<Scope> merged;
    for (PlannedUse const &use : pass.uses) {
      if (use.resource != resource) {
        continue;
      }
      merged = merged ? merge(*merged, scopeOf(use.usage)) : scopeOf(use.usage);
    }
    if (!merged) {
      continue;
    }
    graphtest::Step step;
    step.use = *merged;
    if (PlannedBarrier const *barrier = barrierOf(pass, resource)) {
      step.barrier = barrier->barrier;
    }
    steps.push_back(step);
  }
  return steps;
}

std::optional<std::string> hazardIn(Plan const &plan, std::uint32_t resource) {
  PlannedResource const &r = plan.resources[resource];
  std::optional<Scope> handedOver;
  if (r.origin == Origin::Imported && r.startsIn) {
    handedOver = scopeOf(*r.startsIn);
  } else if (r.origin == Origin::Imported && r.kind == ResourceKind::Image && r.live()) {
    // An image with no contents is made available by what the owner waits for at the stage of its first use (the swapchain's acquire, which the
    // submit waits on at `firstStage`), and the validation layer counts the acquire as an access of the image: the first transition must be
    // ordered after it. A model that took "no contents" for "nothing happened before" could not see a transition with no source stage.
    Scope acquire;
    acquire.stage = r.firstStage;
    handedOver = acquire;
  }
  return graphtest::findHazard(handedOver, r.kind == ResourceKind::Image, stepsOf(plan, resource));
}

bool sameBarrier(PlannedBarrier const &a, PlannedBarrier const &b) {
  return a.resource == b.resource && a.kind == b.kind && a.from == b.from && a.to == b.to && a.barrier == b.barrier;
}

} // namespace

TEST_CASE("random_graphs_compile_without_a_problem_and_every_barrier_of_every_resource_leaves_no_hazard") {
  math::Stream random(0x6A4A0001, 1);
  std::uint64_t barriers = 0;
  std::uint64_t culled = 0;
  std::uint64_t passes = 0;
  for (int round = 0; round < 1500; ++round) {
    GraphDesc const desc = randomGraph(random);
    Graph graph;
    build(graph, desc);
    Plan const &plan = graph.compile();
    REQUIRE_MESSAGE(plan.ok(), "round ", round, ": ", (plan.problems.empty() ? std::string{} : plan.problems.front()));
    for (std::uint32_t r = 0; r < plan.resources.size(); ++r) {
      std::optional<std::string> const hazard = hazardIn(plan, r);
      CHECK_MESSAGE(!hazard, "round ", round, ", resource ", plan.resources[r].name, ": ", (hazard ? *hazard : std::string{}));
    }
    barriers += plan.barrierCount;
    culled += plan.culledPasses;
    passes += plan.passes.size();
    // The structure of the plan itself.
    for (PlannedPass const &pass : plan.passes) {
      if (pass.culled) {
        CHECK(pass.barriers.empty());
        CHECK(pass.colors.empty());
        CHECK_FALSE(pass.depth);
        continue;
      }
      std::vector<std::uint32_t> seen;
      for (PlannedBarrier const &barrier : pass.barriers) {
        CHECK(std::find(seen.begin(), seen.end(), barrier.resource) == seen.end()); // one barrier for each resource
        seen.push_back(barrier.resource);
        bool used = false;
        for (PlannedUse const &use : pass.uses) {
          used = used || use.resource == barrier.resource;
        }
        CHECK(used);
      }
    }
    for (PlannedResource const &resource : plan.resources) {
      CHECK(resource.firstPass <= resource.lastPass);
      if (resource.live()) {
        CHECK_FALSE(plan.passes[static_cast<std::size_t>(resource.firstPass)].culled);
        CHECK_FALSE(plan.passes[static_cast<std::size_t>(resource.lastPass)].culled);
      }
    }
    CHECK(plan.peakBytes <= plan.transientBytes);
    CHECK(plan.aliasableBytes == plan.transientBytes - plan.peakBytes);
  }
  // The graphs are not trivial: passes are culled and barriers are made.
  CHECK(passes > 6000);
  CHECK(culled > 500);
  CHECK(barriers > 4000);
}

TEST_CASE("an_acquired_image_whose_first_barrier_has_no_source_stage_is_a_hazard_the_model_sees") {
  // The control of the acquire in the model: it was added after the first windowed run found the plan's fault, and a model that took "no
  // contents" for "nothing happened before" had said nothing about it.
  Graph graph;
  SceneFrame const frame = addSceneFrame(graph);
  Plan plan = graph.compile();
  REQUIRE(plan.ok());
  CHECK_FALSE(hazardIn(plan, frame.back.index));
  bool found = false;
  for (PlannedBarrier &barrier : plan.passes[2].barriers) {
    if (barrier.resource == frame.back.index) {
      barrier.barrier.srcStage = vk::PipelineStageFlags2{};
      found = true;
    }
  }
  REQUIRE(found);
  std::optional<std::string> const hazard = hazardIn(plan, frame.back.index);
  REQUIRE(hazard.has_value());
  CHECK(hazard->find("the transition is not ordered after a read") != std::string::npos);
  // The transients are not acquired: the same change to theirs is no hazard.
  for (PlannedBarrier &barrier : plan.passes[1].barriers) {
    barrier.barrier.srcStage = vk::PipelineStageFlags2{};
  }
  CHECK_FALSE(hazardIn(plan, frame.hdr.index));
  CHECK_FALSE(hazardIn(plan, frame.depth.index));
}

TEST_CASE("taking_any_one_barrier_out_of_a_random_plan_is_a_hazard_the_model_sees") {
  // The control of the test above: a model that never complains would pass it.
  math::Stream random(0x6A4A0002, 2);
  std::uint64_t removed = 0;
  std::uint64_t seen = 0;
  for (int round = 0; round < 800; ++round) {
    GraphDesc const desc = randomGraph(random);
    Graph graph;
    build(graph, desc);
    Plan plan = graph.compile();
    REQUIRE(plan.ok());
    std::vector<std::pair<std::size_t, std::size_t>> all;
    for (std::size_t p = 0; p < plan.passes.size(); ++p) {
      for (std::size_t b = 0; b < plan.passes[p].barriers.size(); ++b) {
        all.emplace_back(p, b);
      }
    }
    if (all.empty()) {
      continue;
    }
    auto const [pass, index] = all[random.below(static_cast<std::uint32_t>(all.size()))];
    std::uint32_t const resource = plan.passes[pass].barriers[index].resource;
    plan.passes[pass].barriers.erase(plan.passes[pass].barriers.begin() + static_cast<std::ptrdiff_t>(index));
    ++removed;
    if (hazardIn(plan, resource)) {
      ++seen;
    }
  }
  CHECK(removed > 700);
  CHECK(seen == removed);
}

TEST_CASE("the_passes_the_graph_culled_are_not_needed_a_graph_without_them_has_the_same_plan_and_culls_nothing") {
  math::Stream random(0x6A4A0003, 3);
  std::uint64_t compared = 0;
  for (int round = 0; round < 1200; ++round) {
    GraphDesc const desc = randomGraph(random);
    Graph full;
    build(full, desc);
    Plan const &fullPlan = full.compile();
    REQUIRE(fullPlan.ok());
    std::vector<char> skip(desc.passes.size(), 0);
    std::vector<std::size_t> liveOrder;
    for (std::size_t p = 0; p < fullPlan.passes.size(); ++p) {
      skip[p] = fullPlan.passes[p].culled;
      if (!fullPlan.passes[p].culled) {
        liveOrder.push_back(p);
      }
    }
    Graph reduced;
    build(reduced, desc, skip);
    Plan const &reducedPlan = reduced.compile();
    REQUIRE(reducedPlan.ok());
    CHECK(reducedPlan.culledPasses == 0);
    REQUIRE(reducedPlan.passes.size() == liveOrder.size());
    CHECK(reducedPlan.barrierCount == fullPlan.barrierCount);
    CHECK(reducedPlan.transientBytes == fullPlan.transientBytes);
    for (std::size_t i = 0; i < liveOrder.size(); ++i) {
      PlannedPass const &a = fullPlan.passes[liveOrder[i]];
      PlannedPass const &b = reducedPlan.passes[i];
      REQUIRE(a.barriers.size() == b.barriers.size());
      for (std::size_t k = 0; k < a.barriers.size(); ++k) {
        CHECK(sameBarrier(a.barriers[k], b.barriers[k]));
      }
      REQUIRE(a.colors.size() == b.colors.size());
      for (std::size_t k = 0; k < a.colors.size(); ++k) {
        CHECK(a.colors[k].image == b.colors[k].image);
        CHECK(a.colors[k].store == b.colors[k].store);
        CHECK(a.colors[k].op.load == b.colors[k].op.load);
      }
      CHECK(a.depth.has_value() == b.depth.has_value());
      if (a.depth && b.depth) {
        CHECK(a.depth->store == b.depth->store);
      }
      ++compared;
    }
    REQUIRE(fullPlan.finalBarriers.size() == reducedPlan.finalBarriers.size());
    for (std::size_t k = 0; k < fullPlan.finalBarriers.size(); ++k) {
      CHECK(sameBarrier(fullPlan.finalBarriers[k], reducedPlan.finalBarriers[k]));
    }
  }
  CHECK(compared > 3000);
}

// ---------------------------------------------------------------------------------------------------------------------------------
// What the mutation testing of the graph's pure code found missing (ADR 011, Result)
// ---------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("a_graph_says_whether_its_plan_is_of_the_graph_as_it_is_now") {
  Graph graph;
  CHECK_FALSE(graph.compiled());
  addSceneFrame(graph);
  CHECK_FALSE(graph.compiled());
  graph.compile();
  CHECK(graph.compiled());
  graph.compile();
  CHECK(graph.compiled());

  graph.createImage("another", colorDesc());
  CHECK_FALSE(graph.compiled());
  graph.compile();
  CHECK(graph.compiled());
  graph.importImage("another.import", swapchainImport());
  CHECK_FALSE(graph.compiled());
  graph.compile();
  CHECK(graph.compiled());
  graph.importMemory("another.memory", idleMemory());
  CHECK_FALSE(graph.compiled());
  graph.compile();
  CHECK(graph.compiled());
  graph.addPass("another.pass", PassKind::Transfer, [&](PassBuilder &b) {
    b.keep();
    return noop();
  });
  CHECK_FALSE(graph.compiled());
  graph.compile();
  CHECK(graph.compiled());
  graph.clear();
  CHECK_FALSE(graph.compiled());
}

TEST_CASE("clearing_a_graph_forgets_its_plan_its_totals_its_warnings_and_its_problems_as_well") {
  Failures const failures;
  Graph graph;
  addSceneFrame(graph);
  ImageId const lonely = graph.createImage("lonely", colorDesc());
  graph.addPass("writeLonely", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(lonely, AttachmentOp::clearColor(0, 0, 0, 0));
    b.keep();
    return noop();
  });
  Plan const &before = graph.compile();
  REQUIRE(before.ok());
  CHECK_FALSE(before.passes.empty());
  CHECK_FALSE(before.resources.empty());
  CHECK_FALSE(before.finalBarriers.empty());
  CHECK_FALSE(before.warnings.empty());
  CHECK(before.transientBytes > 0);
  CHECK(before.peakBytes > 0);
  CHECK(before.barrierCount > 0);

  graph.clear();
  Plan const &after = graph.plan();
  CHECK(after.passes.empty());
  CHECK(after.resources.empty());
  CHECK(after.finalBarriers.empty());
  CHECK(after.problems.empty());
  CHECK(after.warnings.empty());
  CHECK(after.transientBytes == 0);
  CHECK(after.peakBytes == 0);
  CHECK(after.aliasableBytes == 0);
  CHECK(after.barrierCount == 0);
  CHECK(after.culledPasses == 0);

  // A problem of the declarations does not outlive the graph it was found in.
  graph.createImage("empty", ImageDesc{});
  CHECK_FALSE(graph.compile().ok());
  CHECK(failedChecks == 1);
  graph.clear();
  CHECK(graph.plan().problems.empty());
  addSceneFrame(graph);
  CHECK(graph.compile().ok());
  CHECK(failedChecks == 1);
}

TEST_CASE("a_use_of_a_resource_that_is_not_in_the_graph_is_refused_even_the_one_just_past_the_end") {
  Failures const failures;
  Graph graph;
  ImageId const real = graph.createImage("real", colorDesc());
  ImageId const pastTheEnd{static_cast<std::uint32_t>(graph.resourceCount())};
  graph.addPass("stray", PassKind::Transfer, [&](PassBuilder &b) {
    b.readImage(pastTheEnd, Usage::TransferSrc);
    b.writeImage(real, Usage::TransferDst);
    b.keep();
    return noop();
  });
  Plan const &plan = graph.compile();
  CHECK_FALSE(plan.ok());
  CHECK(mentions(plan.problems, "pass 'stray' uses a resource that is not in this graph"));
}

TEST_CASE("a_record_function_is_taken_once_and_a_pass_that_is_not_in_the_graph_gives_none") {
  Failures const failures;
  Graph graph;
  graph.addPass("only", PassKind::Transfer, [&](PassBuilder &b) {
    b.keep();
    return noop();
  });
  CHECK(static_cast<bool>(graph.takeRecord(0)));
  CHECK(failedChecks == 0);
  CHECK_FALSE(static_cast<bool>(graph.takeRecord(0))); // already moved out
  CHECK(failedChecks == 0);
  CHECK_FALSE(static_cast<bool>(graph.takeRecord(1))); // one past the end
  CHECK(failedChecks == 1);
}

TEST_CASE("attachments_of_one_size_and_different_sample_counts_are_refused") {
  Failures const failures;
  Graph graph;
  ImageDesc multisampled = colorDesc();
  multisampled.samples = vk::SampleCountFlagBits::e4;
  ImageId const msaa = graph.createImage("msaa", multisampled); // the first attachment is the one the others are held to
  ImageId const single = graph.createImage("single", colorDesc());
  graph.addPass("unresolved", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(msaa, AttachmentOp::clearColor(0, 0, 0, 0));
    b.colorOutput(single, AttachmentOp::clearColor(0, 0, 0, 0));
    b.keep();
    return noop();
  });
  Plan const &plan = graph.compile();
  CHECK_FALSE(plan.ok());
  CHECK(mentions(plan.problems, "pass 'unresolved' has attachments of different sizes or sample counts ('single' is 1280x720)"));
}

TEST_CASE("the_failed_check_of_a_compile_lists_each_problem_on_a_line_of_its_own") {
  Failures const failures;
  Graph graph;
  graph.createImage("first", ImageDesc{});
  graph.createImage("second", ImageDesc{});
  graph.compile();
  CHECK(failedChecks == 1);
  CHECK(lastFailure == "the render graph is wrong:\n  transient image 'first' has no format or an empty extent (Undefined, 0x0)\n"
                       "  transient image 'second' has no format or an empty extent (Undefined, 0x0)");
}

TEST_CASE("a_transient_image_is_refused_for_a_width_of_zero_or_a_height_of_zero_and_not_for_a_size_of_one") {
  Failures const failures;
  Graph graph;
  graph.createImage("noWidth", ImageDesc{vk::Format::eR8G8B8A8Unorm, {0, 720}});
  graph.createImage("noHeight", ImageDesc{vk::Format::eR8G8B8A8Unorm, {1280, 0}});
  graph.createImage("tiny", ImageDesc{vk::Format::eR8G8B8A8Unorm, {1, 1}});
  Plan const &plan = graph.compile();
  CHECK_FALSE(plan.ok());
  CHECK(plan.problems.size() == 2);
  CHECK(mentions(plan.problems, "transient image 'noWidth' has no format or an empty extent (R8G8B8A8Unorm, 0x720)"));
  CHECK(mentions(plan.problems, "transient image 'noHeight' has no format or an empty extent (R8G8B8A8Unorm, 1280x0)"));
  CHECK_FALSE(mentions(plan.problems, "'tiny'"));
}

TEST_CASE("a_transient_that_only_a_compute_shader_or_a_copy_writes_is_never_read_as_well") {
  Failures const failures;
  Graph graph;
  ImageId const stored = graph.createImage("storedOnly", colorDesc());
  ImageId const copied = graph.createImage("copiedOnly", colorDesc());
  graph.addPass("store", PassKind::Compute, [&](PassBuilder &b) {
    b.writeImage(stored, Usage::StorageWrite);
    b.keep();
    return noop();
  });
  graph.addPass("fill", PassKind::Transfer, [&](PassBuilder &b) {
    b.writeImage(copied, Usage::TransferDst);
    b.keep();
    return noop();
  });
  Plan const &plan = graph.compile();
  CHECK(plan.ok());
  CHECK(failedChecks == 0);
  CHECK(plan.warnings.size() == 2);
  CHECK(mentions(plan.warnings, "transient 'storedOnly' is written and never read"));
  CHECK(mentions(plan.warnings, "transient 'copiedOnly' is written and never read"));
}

TEST_CASE("an_image_is_sized_by_its_blocks_when_its_format_is_compressed") {
  // BC1 is 8 bytes for each 4 x 4 block (half a byte a texel); BC7 is 16 bytes for each block (one).
  CHECK(bytesOf(ImageDesc{vk::Format::eBc1RgbUnormBlock, {64, 64}}) == 64ull * 64 / 2);
  CHECK(bytesOf(ImageDesc{vk::Format::eBc7UnormBlock, {64, 64}}) == 64ull * 64);
}

TEST_CASE("an_id_is_valid_when_a_graph_made_it_and_not_when_it_is_the_default") {
  CHECK(invalidIndex == 0xFFFFFFFFu);
  CHECK_FALSE(ImageId{}.valid());
  CHECK_FALSE(MemoryId{}.valid());
  CHECK(ImageId{}.index == invalidIndex);
  CHECK(ImageId{} == ImageId{});
  Graph graph;
  ImageId const first = graph.createImage("first", colorDesc());
  MemoryId const pool = graph.importMemory("pool", idleMemory());
  CHECK(first.valid());
  CHECK(pool.valid());
  CHECK(first != ImageId{});
  CHECK(pool != MemoryId{});
}

TEST_CASE("the_attachment_operations_say_what_they_clear_and_keep_nothing_else") {
  AttachmentOp const none = AttachmentOp::dontCare();
  CHECK(none.load == AttachmentLoad::DontCare);
  CHECK(none.depth == 0.0f);
  CHECK(none.stencil == 0);
  CHECK(none.color == std::array<float, 4>{});
  CHECK(AttachmentOp::keep().load == AttachmentLoad::Load);
  AttachmentOp const color = AttachmentOp::clearColor(0.25f, 0.5f, 0.75f, 1.0f);
  CHECK(color.load == AttachmentLoad::Clear);
  CHECK(color.color == std::array<float, 4>{0.25f, 0.5f, 0.75f, 1.0f});
  AttachmentOp const depth = AttachmentOp::clearDepth(0.5f);
  CHECK(depth.load == AttachmentLoad::Clear);
  CHECK(depth.depth == 0.5f);
  CHECK(depth.stencil == 0);
  CHECK(AttachmentOp::clearDepth(1.0f, 7).stencil == 7);
}

TEST_CASE("an_import_nobody_asked_to_have_left_with_its_contents_is_not_stored_by_its_last_pass") {
  Graph graph;
  ImageImport scratch = swapchainImport();
  scratch.startsIn = std::nullopt;
  scratch.endsIn = std::nullopt; // the owner does not care what it holds afterwards
  ImageId const image = graph.importImage("scratch", scratch);
  graph.addPass("draw", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(image, AttachmentOp::clearColor(0, 0, 0, 0));
    b.keep();
    return noop();
  });
  ImageImport kept = swapchainImport();
  ImageId const output = graph.importImage("output", kept);
  graph.addPass("drawOutput", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(output, AttachmentOp::clearColor(0, 0, 0, 0));
    return noop();
  });
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());
  REQUIRE(plan.passes[0].colors.size() == 1);
  REQUIRE(plan.passes[1].colors.size() == 1);
  CHECK_FALSE(plan.passes[0].colors[0].store);
  CHECK(plan.passes[1].colors[0].store); // an output must keep what it drew: the owner reads it
}

TEST_CASE("an_imported_image_keeps_the_handles_it_came_with_in_the_plan") {
  ImageImport import = swapchainImport();
  import.image = vk::Image{reinterpret_cast<VkImage>(std::uintptr_t{0x1234})};
  import.view = vk::ImageView{reinterpret_cast<VkImageView>(std::uintptr_t{0x5678})};
  Graph graph;
  ImageId const back = graph.importImage("back", import);
  graph.addPass("draw", PassKind::Raster, [&](PassBuilder &b) {
    b.colorOutput(back);
    return noop();
  });
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());
  CHECK(plan.resources[back.index].image == import.image);
  CHECK(plan.resources[back.index].view == import.view);
}

TEST_CASE("a_memory_with_no_size_is_described_without_one_and_one_with_a_size_with_it") {
  Graph graph;
  MemoryImport unsized;
  unsized.startsIn = Usage::TransferSrc;
  unsized.endsIn = Usage::TransferSrc;
  MemoryId const unknown = graph.importMemory("unsized", unsized);
  MemoryId const sized = graph.importMemory("sized", idleMemory(Usage::TransferSrc));
  graph.addPass("read", PassKind::Transfer, [&](PassBuilder &b) {
    b.readMemory(unknown, Usage::TransferSrc);
    b.readMemory(sized, Usage::TransferSrc);
    b.keep();
    return noop();
  });
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());
  CHECK(plan.resources[unknown.index].bytes == 0);
  std::string const text = formatText(plan);
  CHECK(text.find("  unsized [imported, memory] passes 0 to 0") != std::string::npos);
  CHECK(text.find("  sized [imported, memory, 1.0 MiB] passes 0 to 0") != std::string::npos);
}

TEST_CASE("the_dot_of_a_plan_has_no_edge_for_resources_nobody_wrote") {
  Graph graph;
  MemoryId const pool = graph.importMemory("pool", idleMemory(Usage::TransferSrc));
  for (char const *name : {"first", "second", "third"}) {
    graph.addPass(name, PassKind::Transfer, [&](PassBuilder &b) {
      b.readMemory(pool, Usage::TransferSrc);
      b.keep();
      return noop();
    });
  }
  Plan const &plan = graph.compile();
  REQUIRE(plan.ok());
  CHECK(formatDot(plan).find("->") == std::string::npos);
}
