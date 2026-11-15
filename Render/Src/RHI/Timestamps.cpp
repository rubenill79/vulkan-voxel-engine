#include "RHI/Timestamps.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <mutex>
#include <unordered_set>

#include "Assert/Assert.hpp"
#include "Logging/Log.hpp"
#include "RHI/Policy.hpp"

namespace rhi {

namespace {

logging::Channel const channel{"render"};

/** The clock is read again this often, so that a drift between the two clocks shows as a step and is not hidden. */
constexpr std::uint64_t recalibrateAfterNs = 1'000'000'000;
/** A calibration keeps the narrowest of this many readings: the call is a driver call, and one reading can be slow. */
constexpr int calibrationReadings = 4;

/**
 * The name a pass's GPU zone is recorded under. The profiler keeps the pointer as long as the program runs, so the text lives in a table that
 * does: a node of an unordered set never moves. (ADR 011's executor has the same helper for the CPU zone, with its own prefix: two call sites.)
 */
char const *gpuZoneNameOf(std::string const &pass) {
  static std::mutex mutex;
  static std::unordered_set<std::string> names;
  std::lock_guard lock(mutex);
  return names.insert("gpu.pass." + pass).first->c_str();
}

} // namespace

std::uint64_t GpuClock::toHostNs(std::uint64_t ticks) const noexcept {
  std::int64_t const delta = signedElapsedTicks(deviceTicks, ticks, validBits); // it masks the difference, so bits above the valid ones do not matter
  auto const offset = static_cast<std::int64_t>(std::llround(static_cast<double>(delta) * periodNs));
  std::int64_t const host = static_cast<std::int64_t>(hostNs) + offset;
  return host < 0 ? 0 : static_cast<std::uint64_t>(host);
}

std::expected<std::unique_ptr<TimestampPool>, std::string> TimestampPool::create(Device &device, Options const &options) {
  DeviceCaps const &caps = device.caps();
  if (caps.timestampValidBits == 0) {
    return std::unexpected("the queue family cannot write timestamps");
  }
  if (!(caps.timestampPeriod > 0.0f)) {
    return std::unexpected("the device reports a timestamp period of zero");
  }
  if (options.framesInFlight == 0 || options.framesInFlight > maxFramesInFlight || options.boundariesPerFrame < 3) {
    return std::unexpected("a timestamp pool needs 1 to the most frames in flight and at least three boundaries a frame");
  }
  try {
    std::vector<Slot> slots;
    slots.reserve(options.framesInFlight);
    for (std::uint32_t i = 0; i < options.framesInFlight; ++i) {
      vk::QueryPoolCreateInfo const info{.queryType = vk::QueryType::eTimestamp, .queryCount = options.boundariesPerFrame};
      slots.emplace_back(vk::raii::QueryPool(device.vulkan(), info));
    }
    // A query is in no defined state until it has been reset, and a slot's queries are only reset by the frame that uses them: reset them all once
    // now, on a command buffer of their own (the only wait for the GPU in this class, at start-up), so that the first read of a slot that was never
    // written finds queries that are not available, and not queries in no state at all.
    vk::raii::CommandPool commandPool(device.vulkan(), vk::CommandPoolCreateInfo{.flags = vk::CommandPoolCreateFlagBits::eTransient,
                                                                                .queueFamilyIndex = device.queueFamily()});
    vk::raii::CommandBuffers buffers(device.vulkan(), vk::CommandBufferAllocateInfo{.commandPool = *commandPool,
                                                                                    .level = vk::CommandBufferLevel::ePrimary,
                                                                                    .commandBufferCount = 1});
    vk::raii::CommandBuffer &commands = buffers.front();
    commands.begin(vk::CommandBufferBeginInfo{.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit});
    for (Slot const &slot : slots) {
      commands.resetQueryPool(*slot.pool, 0, options.boundariesPerFrame);
    }
    commands.end();
    vk::CommandBuffer const handle = *commands;
    device.queue().submit(vk::SubmitInfo{.commandBufferCount = 1, .pCommandBuffers = &handle});
    device.queue().waitIdle();
    return std::unique_ptr<TimestampPool>(new TimestampPool(device, options, std::move(slots)));
  } catch (vk::SystemError const &error) {
    return std::unexpected(std::format("cannot make the timestamp query pools: {}", error.what()));
  }
}

TimestampPool::TimestampPool(Device &device, Options const &options, std::vector<Slot> slots)
    : device_(device), options_(options), slots_(std::move(slots)) {
  clock_.validBits = device.caps().timestampValidBits;
  clock_.periodNs = static_cast<double>(device.caps().timestampPeriod);
}

TimestampPool::~TimestampPool() {
  // A command buffer still in flight may write into these pools: they are not retired like buffers, so the queue is waited for.
  device_.waitIdle();
}

bool TimestampPool::begin(Frame const &frame) {
  bool const ok = frame.commands != nullptr && frame.slot < slots_.size();
  ENGINE_CHECK(ok, "a frame with no commands or a slot past the timestamp pool's");
  if (!ok) {
    return false;
  }
  Slot &slot = slots_[frame.slot];
  if (slot.pending) {
    collect(slot);
    slot.pending = false;
  }
  if (!enabled_) {
    return false;
  }
  frame.commands->resetQueryPool(*slot.pool, 0, options_.boundariesPerFrame);
  slot.frame = frame.number;
  slot.written = 0;
  slot.truncated = false;
  slot.recordedAtNs = profiler::now();
  frame.commands->writeTimestamp2(vk::PipelineStageFlagBits2::eAllCommands, *slot.pool, 0);
  slot.written = 1;
  slot.pending = true;
  return true;
}

void TimestampPool::boundary(Frame const &frame, std::string_view endedPass) {
  bool const ok = frame.commands != nullptr && frame.slot < slots_.size();
  ENGINE_ASSERT(ok, "a boundary for a frame with no commands or a slot past the timestamp pool's");
  if (!ok) {
    return;
  }
  Slot &slot = slots_[frame.slot];
  ENGINE_ASSERT(slot.pending && slot.frame == frame.number, "a boundary for a frame that `begin` did not start");
  if (!slot.pending || slot.frame != frame.number) {
    return;
  }
  if (slot.written >= options_.boundariesPerFrame) {
    slot.truncated = true;
    return;
  }
  frame.commands->writeTimestamp2(vk::PipelineStageFlagBits2::eAllCommands, *slot.pool, slot.written);
  // The pass that ends at boundary `written` is number `written - 1`: the first boundary has no pass before it.
  std::size_t const index = slot.written - 1;
  if (slot.names.size() <= index) {
    slot.names.resize(index + 1);
  }
  slot.names[index].assign(endedPass);
  ++slot.written;
}

void TimestampPool::collect(Slot &slot) {
  std::uint32_t const count = slot.written;
  if (count < 2) {
    return; // a frame with no pass between its boundaries has nothing to say
  }
  std::vector<std::uint64_t> raw;
  try {
    // Every query is two 64-bit words: its value, then whether it was there. No `WAIT`: the timeline has passed this frame.
    // A structured binding, not `.result` and `.value`: the SDK's Vulkan-Hpp returns a struct with those members and Ubuntu 24.04's (1.3.275) a
    // `std::pair`, and the binding reads both (the syntax check against Ubuntu's headers found it).
    auto [status, values] = slot.pool.getResults<std::uint64_t>(0, count, std::size_t{count} * 2 * sizeof(std::uint64_t), 2 * sizeof(std::uint64_t),
                                                                vk::QueryResultFlagBits::e64 | vk::QueryResultFlagBits::eWithAvailability);
    if (status != vk::Result::eSuccess) {
      ++stats_.discarded;
      return;
    }
    raw = std::move(values);
  } catch (vk::SystemError const &error) {
    logging::error(channel, "reading the GPU timestamps failed: {}", error.what());
    ++stats_.discarded;
    return;
  }
  std::vector<std::uint64_t> ticks(count);
  std::uint64_t const mask = timestampMask(clock_.validBits);
  for (std::uint32_t i = 0; i < count; ++i) {
    if (raw[std::size_t{i} * 2 + 1] == 0) {
      ++stats_.discarded; // a query that was reset and never written: the command buffer was not submitted
      return;
    }
    ticks[i] = raw[std::size_t{i} * 2] & mask;
  }
  publish(slot, ticks);
}

void TimestampPool::calibrate() {
  if (!device_.caps().calibratedTimestamps) {
    clock_.calibrated = false;
    return;
  }
  vk::CalibratedTimestampInfoKHR const info{.timeDomain = vk::TimeDomainKHR::eDevice};
  bool have = false;
  GpuClock best = clock_;
  for (int reading = 0; reading < calibrationReadings; ++reading) {
    try {
      // The device's value is read somewhere inside the call, and the profiler's clock is read on both sides of it: the middle is the best guess
      // of the moment, and the width of the bracket bounds how wrong it can be. (The host time domain is not asked for: this is the profiler's own
      // clock, so there is no conversion between two clocks to get wrong.)
      std::uint64_t const before = profiler::now();
      auto const [timestamp, deviation] = device_.vulkan().getCalibratedTimestampKHR(info);
      std::uint64_t const after = profiler::now();
      static_cast<void>(deviation);
      std::uint64_t const width = after >= before ? after - before : 0;
      if (!have || width < best.uncertaintyNs) {
        best.deviceTicks = timestamp & timestampMask(clock_.validBits);
        best.hostNs = before + width / 2;
        best.uncertaintyNs = width;
        have = true;
      }
    } catch (vk::SystemError const &error) {
      logging::warning(channel, "calibrating the GPU clock failed, so GPU zones are placed by the time their frame was recorded: {}", error.what());
      clock_.calibrated = false;
      return;
    }
  }
  if (have) {
    best.calibrated = true;
    clock_ = best;
    clockTakenAtNs_ = profiler::now();
    ++stats_.calibrations;
    stats_.uncertaintyNs = best.uncertaintyNs;
  }
}

void TimestampPool::publish(Slot const &slot, std::vector<std::uint64_t> const &ticks) {
  std::size_t const count = ticks.size();
  std::size_t const passes = count - 1;
  double const toMs = clock_.periodNs * 1e-6;

  latest_.frame = slot.frame;
  latest_.truncated = slot.truncated;
  latest_.milliseconds = static_cast<double>(elapsedTicks(ticks[0], ticks[count - 1], clock_.validBits)) * toMs;
  latest_.passes.resize(passes);
  for (std::size_t i = 0; i < passes; ++i) {
    GpuPassTime &pass = latest_.passes[i];
    pass.name = slot.names[i];
    pass.beginTicks = ticks[i];
    pass.endTicks = ticks[i + 1];
    pass.milliseconds = static_cast<double>(elapsedTicks(ticks[i], ticks[i + 1], clock_.validBits)) * toMs;
  }
  haveLatest_ = true;
  ++stats_.frames;
  if (slot.truncated) {
    ++stats_.truncated;
  }

  if (!profiler::enabled()) {
    return;
  }
  // The profiler's GPU track, in the profiler's time. A device that cannot calibrate places each frame by the moment it was recorded: the lengths
  // are right and the position is only about right, which the status says ("uncalibrated").
  GpuClock placing = clock_;
  if (device_.caps().calibratedTimestamps) {
    if (!clock_.calibrated || profiler::now() - clockTakenAtNs_ >= recalibrateAfterNs) {
      calibrate();
    }
    placing = clock_;
  }
  if (!placing.calibrated) {
    placing.deviceTicks = ticks[0];
    placing.hostNs = slot.recordedAtNs;
  }
  stats_.calibrated = clock_.calibrated;
  profiler::GpuTrack const track = profiler::gpuTrack("GPU");
  if (track == profiler::noGpuTrack) {
    return;
  }
  profiler::recordGpu(track, "gpu.frame", placing.toHostNs(ticks[0]), placing.toHostNs(ticks[count - 1]));
  for (std::size_t i = 0; i < passes; ++i) {
    profiler::recordGpu(track, gpuZoneNameOf(latest_.passes[i].name), placing.toHostNs(ticks[i]), placing.toHostNs(ticks[i + 1]));
  }
}

std::optional<double> TimestampPool::passMilliseconds(std::string_view name) const {
  if (!haveLatest_) {
    return std::nullopt;
  }
  for (GpuPassTime const &pass : latest_.passes) {
    if (pass.name == name) {
      return pass.milliseconds;
    }
  }
  return std::nullopt;
}

} // namespace rhi
