// GPU timestamps on a real GPU (Docs/adr/012-input-ui-and-gpu-timing.md, section F): a boundary between a frame's passes, read back when the slot
// comes round again, converted to the profiler's clock and put on a GPU track. Passes here are transfers that fill a buffer, so that one is
// measurably longer than another, and every test checks that the validation layer, with its synchronization checks, said nothing.

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "Graph/Execute.hpp"
#include "GpuSupport.hpp"
#include "Profiler/Profiler.hpp"
#include "RHI/Timestamps.hpp"
#include "Support/ProfilerSession.hpp"

using namespace rhi;
using namespace rhi::graph;

namespace {

constexpr vk::DeviceSize bigBytes = vk::DeviceSize{256} << 20;

/** A frame loop, a pool of timestamps, an executor that uses it, and a buffer for the passes to fill. */
struct TimedRig {
  explicit TimedRig(gpu::World &world, std::uint32_t frames = 2, std::uint32_t boundaries = 128) : TimedRig(*world.device, frames, boundaries) {}

  explicit TimedRig(Device &device, std::uint32_t frames = 2, std::uint32_t boundaries = 128) : loop(device, frames) {
    auto made = TimestampPool::create(device, {.framesInFlight = frames, .boundariesPerFrame = boundaries});
    REQUIRE_MESSAGE(made.has_value(), made.error());
    pool = std::move(*made);
    executor = std::make_unique<Executor>(device, nullptr, ExecutorOptions{.framesInFlight = frames, .timestamps = pool.get()});
    auto buffer = Buffer::create(device, BufferInfo{.size = bigBytes, .usage = vk::BufferUsageFlagBits::eTransferDst, .use = MemoryUse::GpuOnly});
    REQUIRE_MESSAGE(buffer.has_value(), buffer.error());
    target = std::move(*buffer);
  }

  /**
   * One frame of transfer passes, each filling `bytes` of the big buffer, one after the other; with `finalBarrier` the buffer ends in a state that
   * the graph has to leave it in, which makes a barrier after the last pass. Submitted, not waited for.
   */
  ExecuteStats frame(std::vector<std::pair<std::string, vk::DeviceSize>> const &passes, bool finalBarrier = false) {
    Frame frame = loop.begin();
    graph.clear();
    MemoryId const memory = graph.importMemory(
        "target", MemoryImport{.bytes = bigBytes, .startsIn = std::nullopt, .endsIn = finalBarrier ? std::optional<Usage>(Usage::TransferSrc) : std::nullopt});
    for (auto const &[name, bytes] : passes) {
      graph.addPass(name, PassKind::Transfer, [this, memory, bytes](PassBuilder &builder) {
        builder.writeMemory(memory, Usage::TransferDst);
        builder.keep();
        return RecordFunction([this, bytes](PassContext &context) { context.commands().fillBuffer(target.handle(), 0, bytes, 0xABCDABCDu); });
      });
    }
    ExecuteStats const stats = executor->run(graph, frame);
    loop.submit(frame);
    return stats;
  }

  FrameLoop loop;
  std::unique_ptr<TimestampPool> pool;
  std::unique_ptr<Executor> executor;
  Graph graph;
  Buffer target;
};

constexpr vk::DeviceSize small = 1 << 12;

} // namespace

TEST_CASE("a_pool_of_timestamps_is_made_for_a_queue_that_writes_them_and_says_what_the_clock_is") {
  GPU_WORLD(world);
  REQUIRE(world.device->caps().timestampValidBits > 0);
  auto made = TimestampPool::create(*world.device, {.framesInFlight = 2});
  REQUIRE_MESSAGE(made.has_value(), made.error());
  TimestampPool const &pool = **made;
  CHECK(pool.enabled());
  CHECK(pool.latest() == nullptr);
  CHECK(pool.clock().validBits == world.device->caps().timestampValidBits);
  CHECK(pool.clock().periodNs == doctest::Approx(world.device->caps().timestampPeriod));
  CHECK(pool.stats().frames == 0);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_pool_refuses_what_it_cannot_make") {
  GPU_WORLD(world);
  CHECK_FALSE(TimestampPool::create(*world.device, {.framesInFlight = 0}).has_value());
  CHECK_FALSE(TimestampPool::create(*world.device, {.framesInFlight = 9}).has_value());
  CHECK_FALSE(TimestampPool::create(*world.device, {.framesInFlight = 2, .boundariesPerFrame = 2}).has_value());
}

TEST_CASE("a_frame_is_read_back_when_its_slot_comes_round_and_each_pass_has_a_time_of_its_own") {
  GPU_WORLD(world);
  TimedRig rig(world);
  REQUIRE(rig.frame({{"light", small}, {"heavy", bigBytes}}).recorded);
  CHECK(rig.pool->latest() == nullptr); // nothing is read before the slot is used again
  REQUIRE(rig.frame({{"light", small}}).recorded);
  rig.loop.waitIdle();
  CHECK(rig.pool->latest() == nullptr);
  // The third frame uses the first frame's slot: its `begin` reads the first frame.
  REQUIRE(rig.frame({{"light", small}}).recorded);
  GpuFrameTimes const *const first = rig.pool->latest();
  REQUIRE(first != nullptr);
  CHECK(first->frame == 1);
  CHECK_FALSE(first->truncated);
  REQUIRE(first->passes.size() == 2);
  CHECK(first->passes[0].name == "light");
  CHECK(first->passes[1].name == "heavy");
  // 256 MiB of writes against 4 KiB: the heavy pass is where the time went.
  CHECK(first->passes[1].milliseconds > 5.0 * first->passes[0].milliseconds);
  CHECK(first->passes[1].milliseconds > 0.05);
  // The boundaries are shared, so the passes add up to the frame exactly (in ticks: the doubles agree to rounding).
  CHECK(first->passes[0].milliseconds + first->passes[1].milliseconds == doctest::Approx(first->milliseconds).epsilon(1e-9));
  CHECK(first->passes[0].endTicks == first->passes[1].beginTicks);
  CHECK(rig.pool->passMilliseconds("heavy") == first->passes[1].milliseconds);
  CHECK_FALSE(rig.pool->passMilliseconds("nothing of the kind").has_value());
  rig.loop.waitIdle();
  CHECK(rig.pool->stats().frames == 1);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_numbers_follow_the_frames_one_slot_at_a_time") {
  GPU_WORLD(world);
  TimedRig rig(world);
  for (std::uint32_t i = 0; i < 6; ++i) {
    // Frame i has i + 1 passes, so a frame is told apart from the others by its count of passes.
    std::vector<std::pair<std::string, vk::DeviceSize>> passes;
    for (std::uint32_t p = 0; p <= i; ++p) {
      passes.emplace_back("pass " + std::to_string(p), small);
    }
    REQUIRE(rig.frame(passes).recorded);
    rig.loop.waitIdle();
    if (i >= 2) {
      // Frame i + 1 (number) is in slot i % 2; the frame read at the start of this one was number i - 1, which had i - 1 passes.
      GpuFrameTimes const *const latest = rig.pool->latest();
      REQUIRE(latest != nullptr);
      CHECK(latest->frame == i - 1);
      CHECK(latest->passes.size() == i - 1);
    }
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_pool_that_is_off_writes_nothing_and_reads_nothing_new") {
  GPU_WORLD(world);
  TimedRig rig(world);
  rig.pool->setEnabled(false);
  for (int i = 0; i < 5; ++i) {
    REQUIRE(rig.frame({{"light", small}}).recorded);
    rig.loop.waitIdle();
  }
  CHECK(rig.pool->latest() == nullptr);
  CHECK(rig.pool->stats().frames == 0);
  CHECK(rig.pool->stats().discarded == 0);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("turning_the_pool_off_still_reads_the_frame_that_was_written_and_the_next_frames_write_nothing") {
  GPU_WORLD(world);
  TimedRig rig(world);
  REQUIRE(rig.frame({{"light", small}, {"heavy", bigBytes}}).recorded);
  REQUIRE(rig.frame({{"light", small}}).recorded);
  rig.loop.waitIdle();
  rig.pool->setEnabled(false);
  REQUIRE(rig.frame({{"light", small}}).recorded); // slot 0 again: reads frame 1, writes nothing
  REQUIRE(rig.pool->latest() != nullptr);
  CHECK(rig.pool->latest()->frame == 1);
  REQUIRE(rig.frame({{"light", small}}).recorded); // slot 1: reads frame 2
  CHECK(rig.pool->latest()->frame == 2);
  rig.loop.waitIdle();
  REQUIRE(rig.frame({{"light", small}}).recorded); // slot 0: its last frame (3) wrote nothing, so nothing new
  REQUIRE(rig.frame({{"light", small}}).recorded);
  CHECK(rig.pool->latest()->frame == 2);
  CHECK(rig.pool->stats().frames == 2);
  rig.loop.waitIdle();
  // And on again: the next frames are timed.
  rig.pool->setEnabled(true);
  REQUIRE(rig.frame({{"after", small}}).recorded); // frame 7, slot 0 (writes)
  REQUIRE(rig.frame({{"after", small}}).recorded); // frame 8, slot 1 (writes)
  REQUIRE(rig.frame({{"after", small}}).recorded); // frame 9, slot 0: reads frame 7
  REQUIRE(rig.pool->latest() != nullptr);
  CHECK(rig.pool->latest()->frame == 7);
  CHECK(rig.pool->latest()->passes.at(0).name == "after");
  rig.loop.waitIdle();
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_final_barriers_of_a_frame_are_a_pass_of_their_own") {
  GPU_WORLD(world);
  TimedRig rig(world);
  REQUIRE(rig.frame({{"only", small}}, /*finalBarrier*/ true).recorded);
  REQUIRE(rig.frame({{"only", small}}, true).recorded);
  rig.loop.waitIdle();
  REQUIRE(rig.frame({{"only", small}}, true).recorded);
  GpuFrameTimes const *const times = rig.pool->latest();
  REQUIRE(times != nullptr);
  REQUIRE(times->passes.size() == 2);
  CHECK(times->passes[0].name == "only");
  CHECK(times->passes[1].name == "final barriers");
  rig.loop.waitIdle();
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_frame_with_more_passes_than_boundaries_is_cut_short_and_counted") {
  GPU_WORLD(world);
  TimedRig rig(world, 2, /*boundaries*/ 4); // the start and three passes
  std::vector<std::pair<std::string, vk::DeviceSize>> const passes{{"a", small}, {"b", small}, {"c", small}, {"d", small}, {"e", small}};
  REQUIRE(rig.frame(passes).recorded);
  REQUIRE(rig.frame(passes).recorded);
  rig.loop.waitIdle();
  REQUIRE(rig.frame(passes).recorded);
  GpuFrameTimes const *const times = rig.pool->latest();
  REQUIRE(times != nullptr);
  CHECK(times->truncated);
  REQUIRE(times->passes.size() == 3);
  CHECK(times->passes[2].name == "c");
  CHECK(rig.pool->stats().truncated == 1);
  rig.loop.waitIdle();
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_slot_that_was_reset_and_never_submitted_is_thrown_away_not_read") {
  GPU_WORLD(world);
  TimedRig rig(world);
  // A frame recorded and given up: `skip` submits an empty batch, so the recorded commands never run and its queries stay unavailable.
  {
    Frame frame = rig.loop.begin();
    rig.graph.clear();
    MemoryId const memory = rig.graph.importMemory("target", MemoryImport{.bytes = bigBytes, .startsIn = std::nullopt, .endsIn = std::nullopt});
    rig.graph.addPass("never runs", PassKind::Transfer, [&, memory](PassBuilder &builder) {
      builder.writeMemory(memory, Usage::TransferDst);
      builder.keep();
      return RecordFunction([&](PassContext &context) { context.commands().fillBuffer(rig.target.handle(), 0, small, 0u); });
    });
    REQUIRE(rig.executor->run(rig.graph, frame).recorded);
    rig.loop.skip(frame);
  }
  REQUIRE(rig.frame({{"light", small}}).recorded);
  rig.loop.waitIdle();
  REQUIRE(rig.frame({{"light", small}}).recorded); // slot 0 again: the skipped frame's queries were never written
  CHECK(rig.pool->latest() == nullptr);
  CHECK(rig.pool->stats().discarded == 1);
  CHECK(rig.pool->stats().frames == 0);
  rig.loop.waitIdle();
}

TEST_CASE("the_profiler_gets_a_gpu_track_in_its_own_time_when_it_is_on_and_nothing_when_it_is_off") {
  GPU_WORLD(world);
  {
    // Off: the frames are read and the numbers are there, but the track is not made.
    support::ProfilerSession::reset();
    TimedRig rig(world);
    for (int i = 0; i < 3; ++i) {
      REQUIRE(rig.frame({{"light", small}}).recorded);
    }
    rig.loop.waitIdle();
    CHECK(rig.pool->latest() != nullptr);
    CHECK(profiler::capture().gpuTracks.empty());
  }
  support::ProfilerSession session;
  TimedRig rig(world);
  std::uint64_t const before = profiler::now();
  REQUIRE(rig.frame({{"light", small}, {"heavy", bigBytes}}).recorded);
  REQUIRE(rig.frame({{"light", small}}).recorded);
  rig.loop.waitIdle();
  REQUIRE(rig.frame({{"light", small}}).recorded); // reads frame 1
  std::uint64_t const after = profiler::now();
  rig.loop.waitIdle();

  profiler::Capture const capture = profiler::capture();
  REQUIRE(capture.gpuTracks.size() == 1);
  profiler::ThreadTrack const &gpuTrack = capture.gpuTracks[0];
  CHECK(gpuTrack.name == "GPU");
  REQUIRE(gpuTrack.zones.size() == 3); // gpu.frame, gpu.pass.light, gpu.pass.heavy
  auto const nameOf = [&](std::size_t i) { return capture.names[gpuTrack.zones[i].name]; };
  CHECK(nameOf(0) == "gpu.frame");
  CHECK(nameOf(1) == "gpu.pass.light");
  CHECK(nameOf(2) == "gpu.pass.heavy");
  // The passes are inside the frame and follow one another.
  CHECK(gpuTrack.zones[1].beginNs == gpuTrack.zones[0].beginNs);
  CHECK(gpuTrack.zones[1].endNs == gpuTrack.zones[2].beginNs);
  CHECK(gpuTrack.zones[2].endNs == gpuTrack.zones[0].endNs);
  // The length is the GPU's: what `latest()` says, to the rounding of a nanosecond for each end.
  GpuFrameTimes const *const times = rig.pool->latest();
  REQUIRE(times != nullptr);
  double const frameMs = static_cast<double>(gpuTrack.zones[0].endNs - gpuTrack.zones[0].beginNs) * 1e-6;
  CHECK(frameMs == doctest::Approx(times->milliseconds).epsilon(0.001).scale(0.001));
  // And the place is the profiler's clock: the frame ran between the moment the first frame was recorded and the moment it was read, give or take what
  // the calibration could not tell (the width of its bracket), or, when the device cannot calibrate, from the moment the frame was recorded.
  std::uint64_t const slack = rig.pool->clock().calibrated ? rig.pool->stats().uncertaintyNs + 100'000 : 0;
  CHECK(gpuTrack.zones[0].beginNs + slack >= before);
  CHECK(gpuTrack.zones[0].endNs <= after + slack + 5'000'000); // the readback may come a little after `after`'s own clock read
  MESSAGE("calibrated: " << rig.pool->clock().calibrated << ", uncertainty " << rig.pool->stats().uncertaintyNs << " ns, calibrations "
                         << rig.pool->stats().calibrations);
  if (world.device->caps().calibratedTimestamps) {
    CHECK(rig.pool->clock().calibrated);
    CHECK(rig.pool->stats().calibrations >= 1);
    CHECK(rig.pool->stats().uncertaintyNs < 5'000'000); // a bracket of 5 ms is a driver call gone wrong
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_gpu_frame_is_never_longer_than_the_wall_clock_time_it_took") {
  GPU_WORLD(world);
  TimedRig rig(world);
  // Frames 1 and 2 are the two slots; the time from the submit of 1 to the idle queue bounds what the GPU did in it.
  auto const start = std::chrono::steady_clock::now();
  REQUIRE(rig.frame({{"heavy", bigBytes}, {"heavy again", bigBytes}}).recorded);
  rig.loop.waitIdle();
  double const wallMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  REQUIRE(rig.frame({{"light", small}}).recorded);
  rig.loop.waitIdle();
  REQUIRE(rig.frame({{"light", small}}).recorded);
  GpuFrameTimes const *const times = rig.pool->latest();
  REQUIRE(times != nullptr);
  CHECK(times->frame == 1);
  CHECK(times->milliseconds > 0.1);
  CHECK(times->milliseconds <= wallMs);
  MESSAGE("two fills of 256 MiB: GPU " << times->milliseconds << " ms, wall " << wallMs << " ms");
  rig.loop.waitIdle();
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_profiler_clock_is_taken_again_after_a_second") {
  GPU_WORLD(world);
  if (!world.device->caps().calibratedTimestamps) {
    MESSAGE("skipped: the device has no calibrated timestamps");
    return;
  }
  support::ProfilerSession session;
  TimedRig rig(world);
  auto const pump = [&] {
    REQUIRE(rig.frame({{"light", small}}).recorded);
    rig.loop.waitIdle();
  };
  for (int i = 0; i < 4; ++i) {
    pump();
  }
  std::uint64_t const first = rig.pool->stats().calibrations;
  CHECK(first == 1); // the first frame read while the profiler was on
  for (int i = 0; i < 4; ++i) {
    pump();
  }
  CHECK(rig.pool->stats().calibrations == first); // less than a second later
  std::this_thread::sleep_for(std::chrono::milliseconds(1100));
  for (int i = 0; i < 3; ++i) {
    pump();
  }
  CHECK(rig.pool->stats().calibrations == first + 1);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("what_the_timestamps_cost_a_frame_is_measured_for_an_empty_one_and_a_busy_one") {
  // On a device of its own with no validation layer, which is how a player's build runs: the layer's cost for every call would hide the cost
  // of the timestamps (and the layer is what the other tests here have on).
  rhi::InstanceOptions instanceOptions;
  instanceOptions.application = "engine-gpu-tests";
  instanceOptions.validation = false;
  auto instance = rhi::Instance::create(instanceOptions);
  if (!instance) {
    MESSAGE("skipped: " << instance.error());
    return;
  }
  auto device = rhi::Device::create(**instance, rhi::DeviceOptions{});
  if (!device) {
    MESSAGE("skipped: " << device.error());
    return;
  }
  // ADR 012 decides the default of `render.gpu_timing` by this: the wall time of a frame with the timestamps off and on, interleaved in rounds, the
  // median of each. An "empty" frame is one tiny pass (what a frame costs when the GPU has nothing to do: the loop is the CPU's); a "busy" one is
  // twelve passes of 16 MiB each (about half a millisecond of the GPU's time, so the loop is paced by it). No assertion on the percentage: the
  // numbers are the result, and the gate is only that a frame with timestamps is not slower by more than 100 microseconds.
  struct Shape {
    char const *name;
    std::vector<std::pair<std::string, vk::DeviceSize>> passes;
    int frames;
  };
  std::vector<std::pair<std::string, vk::DeviceSize>> busy;
  for (int i = 0; i < 12; ++i) {
    busy.emplace_back("fill " + std::to_string(i), vk::DeviceSize{16} << 20);
  }
  std::vector<Shape> const shapes{{"empty frame", {{"tiny", small}}, 3000}, {"busy frame", busy, 600}};
  for (Shape const &shape : shapes) {
    TimedRig rig(**device);
    auto const roundMs = [&](bool timed) {
      rig.pool->setEnabled(timed);
      for (int i = 0; i < 100; ++i) {
        REQUIRE(rig.frame(shape.passes).recorded);
      }
      rig.loop.waitIdle();
      auto const start = std::chrono::steady_clock::now();
      for (int i = 0; i < shape.frames; ++i) {
        REQUIRE(rig.frame(shape.passes).recorded);
      }
      rig.loop.waitIdle();
      return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / shape.frames;
    };
    std::vector<double> off;
    std::vector<double> on;
    for (int round = 0; round < 7; ++round) {
      off.push_back(roundMs(false));
      on.push_back(roundMs(true));
    }
    std::ranges::sort(off);
    std::ranges::sort(on);
    double const offMs = off[off.size() / 2];
    double const onMs = on[on.size() / 2];
    MESSAGE(std::string(shape.name) << ": off " << offMs * 1000.0 << " us, on " << onMs * 1000.0 << " us, " << (onMs - offMs) * 1000.0 << " us more ("
                       << (onMs / offMs - 1.0) * 100.0 << "%)");
    CHECK(onMs - offMs < 0.1);
  }
}
