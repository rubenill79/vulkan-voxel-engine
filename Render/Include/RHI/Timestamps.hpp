#pragma once

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

#include "Profiler/Profiler.hpp"
#include "RHI/Device.hpp"
#include "RHI/Frames.hpp"

/**
 * @file
 * GPU time per pass (Docs/adr/012-input-ui-and-gpu-timing.md, section F): one timestamp at each boundary between the passes of a frame, read
 * back from the host when the slot's next frame begins (the timeline has passed the slot's last frame, so nothing waits), converted to the
 * profiler's clock and put on a GPU track of the profiler.
 */
namespace rhi {

/** @name The arithmetic of a device's ticks (pure; the tests run it with 36, 48 and 64 valid bits). @{ */

/** @brief The bits of a timestamp that mean something, as a mask: 64 or more valid bits is every bit. */
constexpr std::uint64_t timestampMask(std::uint32_t validBits) noexcept { return validBits >= 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << validBits) - 1; }

/** @brief The ticks from `begin` to `end`, both timestamps of a device with `validBits`: right across one wrap of the counter. */
constexpr std::uint64_t elapsedTicks(std::uint64_t begin, std::uint64_t end, std::uint32_t validBits) noexcept {
  return (end - begin) & timestampMask(validBits);
}

/**
 * @brief The signed ticks from `from` to `at`: positive when `at` is later. The counter is a circle, so the answer is the one of the two
 * ways round that is under half of it, which is right for two moments less than half a wrap apart (hours, for 48 bits at 1 ns a tick; 34 seconds
 * for 36 bits).
 */
constexpr std::int64_t signedElapsedTicks(std::uint64_t from, std::uint64_t at, std::uint32_t validBits) noexcept {
  std::uint64_t const mask = timestampMask(validBits);
  std::uint64_t const forward = (at - from) & mask;
  if (validBits >= 64) {
    return static_cast<std::int64_t>(forward); // two's complement is the circle already
  }
  std::uint64_t const half = mask >> 1; // the largest positive step
  if (forward <= half) {
    return static_cast<std::int64_t>(forward);
  }
  return -static_cast<std::int64_t>(mask - forward + 1);
}

/** @} */

/**
 * @brief The device's clock against `profiler::now()`: a device timestamp and the profiler's time at the same moment. Plain data, so a test can
 * make one by hand and `toHostNs` is a function of it.
 */
struct GpuClock {
  std::uint32_t validBits = 64;
  /** Nanoseconds a tick takes (`DeviceCaps::timestampPeriod`). */
  double periodNs = 1.0;
  /** False when the device could not say (no `VK_KHR_calibrated_timestamps`): `toHostNs` then only places ticks after `hostNs` as if `deviceTicks` were at it. */
  bool calibrated = false;
  std::uint64_t deviceTicks = 0;
  std::uint64_t hostNs = 0;
  /** How far the pair can be from simultaneous: the width of the profiler's clock around the call that read the device. */
  std::uint64_t uncertaintyNs = 0;

  /** @brief The profiler's time for a device timestamp, rounded to a nanosecond and held at zero. */
  std::uint64_t toHostNs(std::uint64_t ticks) const noexcept;
};

/** @brief One pass's share of a frame, from the boundary before it to the boundary after it. */
struct GpuPassTime {
  std::string name;
  std::uint64_t beginTicks = 0;
  std::uint64_t endTicks = 0;
  double milliseconds = 0.0;
};

/** @brief What the GPU spent on one frame, from the first boundary to the last. */
struct GpuFrameTimes {
  /** `rhi::Frame::number` of the frame these were written in. */
  std::uint64_t frame = 0;
  double milliseconds = 0.0;
  std::vector<GpuPassTime> passes;
  /** There were more boundaries than the pool holds: the last passes are not here. */
  bool truncated = false;
};

struct TimestampStats {
  /** Frames read back, frames thrown away (a query was not available), frames cut short for lack of queries. */
  std::uint64_t frames = 0;
  std::uint64_t discarded = 0;
  std::uint64_t truncated = 0;
  /** How many times the clock was calibrated, whether it is, and the last pair's uncertainty. */
  std::uint64_t calibrations = 0;
  bool calibrated = false;
  std::uint64_t uncertaintyNs = 0;
};

/**
 * @brief A query pool for each frame slot and the readback of the one that has just come free.
 *
 * Use, by the executor: `begin(frame)` once when it starts recording a frame (it reads the slot's previous frame, and if timing is on resets the
 * slot's queries and writes the first boundary), then `boundary(frame, name)` after each pass (and after the final barriers), and nothing at the
 * end. `FrameLoop::begin` has waited for the slot's previous frame by then, so the read never waits (`vkGetQueryPoolResults` without `WAIT`,
 * with availability: a frame whose queries are not all there is thrown away and counted). One thread (the one that records frames).
 *
 * The profiler's GPU track gets, for each frame read back **while the profiler is enabled**, a zone `gpu.frame` and a zone `gpu.pass.<name>` for each
 * pass inside it, in `profiler::now()`'s time. The clock is calibrated at the first such frame and every second after.
 */
class TimestampPool {
public:
  struct Options {
    std::uint32_t framesInFlight = 2;
    /** Boundaries a frame may write: passes plus one, plus one for the final barriers. A frame with more is cut and counted. */
    std::uint32_t boundariesPerFrame = 128;
  };

  /** @brief The reason is a sentence, for a queue that cannot write timestamps or a pool that cannot be made. */
  static std::expected<std::unique_ptr<TimestampPool>, std::string> create(Device &device, Options const &options);

  TimestampPool(TimestampPool const &) = delete;
  TimestampPool &operator=(TimestampPool const &) = delete;
  ~TimestampPool();

  /** @brief The cvar `render.gpu_timing`: off writes no timestamps (a frame already written is still read back). */
  void setEnabled(bool on) noexcept { enabled_ = on; }
  bool enabled() const noexcept { return enabled_; }

  /**
   * @brief Start a frame: read back the slot's last frame, and when enabled reset its queries and write the first boundary.
   * A frame that was timed must be submitted: the queries are reset by the commands recorded, so a frame that is recorded and never run leaves the
   * slot's last results in them, which the next read would take for this frame's. (A frame never submitted is a program that has ended, but for the
   * first use of a slot, whose queries were reset when the pool was made: that one is thrown away, which a test shows.)
   * @return Whether this frame is timed: if so call `boundary` after each pass.
   */
  bool begin(Frame const &frame);

  /** @brief Write the boundary at which the pass `endedPass` ended (a name for the last one, such as `final barriers`). */
  void boundary(Frame const &frame, std::string_view endedPass);

  /** @brief The newest frame read back, or null before the first. Its numbers are `framesInFlight` frames old. */
  GpuFrameTimes const *latest() const noexcept { return haveLatest_ ? &latest_ : nullptr; }
  /** @brief The pass's milliseconds in the newest frame, by name, or nothing. */
  std::optional<double> passMilliseconds(std::string_view name) const;

  TimestampStats const &stats() const noexcept { return stats_; }
  GpuClock const &clock() const noexcept { return clock_; }

private:
  struct Slot {
    explicit Slot(vk::raii::QueryPool queries) : pool(std::move(queries)) {}
    vk::raii::QueryPool pool;
    /** The frame these queries were written in, how many were, the names of the passes that ended at them (from the second on). */
    std::uint64_t frame = 0;
    std::uint32_t written = 0;
    bool pending = false;
    bool truncated = false;
    std::uint64_t recordedAtNs = 0;
    std::vector<std::string> names;
  };

  TimestampPool(Device &device, Options const &options, std::vector<Slot> slots);

  void collect(Slot &slot);
  void calibrate();
  void publish(Slot const &slot, std::vector<std::uint64_t> const &ticks);

  Device &device_;
  Options options_;
  std::vector<Slot> slots_;
  GpuClock clock_;
  std::uint64_t clockTakenAtNs_ = 0;
  GpuFrameTimes latest_;
  bool haveLatest_ = false;
  bool enabled_ = true;
  TimestampStats stats_;
};

} // namespace rhi
