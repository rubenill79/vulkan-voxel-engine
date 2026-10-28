#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

#include "RHI/Device.hpp"
#include "RHI/Frames.hpp"
#include "RHI/Resources.hpp"
#include "RHI/Ring.hpp"

/**
 * @file
 * Bytes from the CPU to the GPU's own memory (Docs/adr/010-drawing-a-scene.md, section G): jobs copy a cooked texture or a mesh into
 * a staging ring and queue the copy; the thread that runs the frames records as many queued copies as a byte budget allows at the
 * start of a frame, and runs each upload's completion once the frame that carried it has finished.
 */
namespace rhi {

struct UploadOptions {
  /** The staging ring, in bytes (the cvar `render.staging_mb`). A single upload larger than this gets a staging buffer of its own. */
  vk::DeviceSize stagingBytes = vk::DeviceSize{128} << 20;
  /** The most bytes one frame records (the cvar `render.upload_budget_mb`); the first queued upload always goes, so one larger than this still arrives. */
  vk::DeviceSize budgetBytes = vk::DeviceSize{16} << 20;
};

/** @brief Set to true by the owner of an upload's destination when it lets the destination go (see `BufferTarget::cancelled`). */
using CancelToken = std::shared_ptr<std::atomic<bool> const>;

/**
 * @brief A place in a buffer.
 *
 * `cancelled` is for a destination whose owner can give it back before the copy is recorded (a mesh's range in a pool, which another
 * mesh takes once the frame in progress has completed): **the owner sets the token before it hands the destination to the `Retirer`**, and
 * a copy whose token is set when `Uploader::record` comes to it is dropped, its completion destroyed without being called. Without that
 * the stale copy and the next owner's copy could land in one command buffer with nothing between them, whose order is undefined (what
 * the synchronization validation layer found in `MeshPool`, Docs/adr/011-render-graph.md).
 */
struct BufferTarget {
  vk::Buffer buffer{};
  vk::DeviceSize offset = 0;
  CancelToken cancelled = nullptr; // a default initializer, so that `BufferTarget{buffer, offset}` stays free of the missing-field warning
};

/**
 * @brief Where in an image the bytes go: one `vk::BufferImageCopy` per level and layer, whose `bufferOffset` is relative to the start
 * of the bytes of the upload. The image is **new** (its old contents are not kept) and ends in `ShaderReadOnlyOptimal`.
 */
struct ImageTarget {
  vk::Image image{};
  vk::ImageAspectFlags aspect = vk::ImageAspectFlagBits::eColor;
  std::vector<vk::BufferImageCopy> regions;
};

enum class UploadError {
  /** The ring has no room now: try again after a frame has completed. */
  StagingFull,
  /** A staging buffer of its own could not be made. */
  OutOfMemory,
};

/** @brief The counters the status of the renderer shows. */
struct UploadStats {
  /** Uploads queued and not yet recorded. */
  std::uint64_t queued = 0;
  /** Uploads recorded in a frame that has not completed. */
  std::uint64_t inFlight = 0;
  /** Since the start. */
  std::uint64_t uploads = 0;
  std::uint64_t bytes = 0;
  /** Times a frame had more queued than its budget and left some for the next. */
  std::uint64_t frameLimited = 0;
  /** Uploads that needed a staging buffer of their own. */
  std::uint64_t dedicated = 0;
  /** The ring's bytes in use. */
  std::uint64_t stagingUsed = 0;
  /** Queued copies dropped because their destination was let go before they were recorded (`BufferTarget::cancelled`). */
  std::uint64_t cancelled = 0;
};

/**
 * @brief The upload path. `upload` is for any thread; `record` and `collect` belong to the thread that runs the frame loop.
 *
 * Call `record` only for a frame that is going to be submitted (not skipped): the copies are in its command buffer. The device must be
 * idle (or the frame loop waited for) before the uploader is destroyed; what is still queued is dropped, and its completion is
 * destroyed without being called.
 */
class Uploader {
public:
  /** @brief Runs on the frame thread, once the copy has finished on the GPU. */
  using Completion = std::move_only_function<void()>;

  static std::expected<std::unique_ptr<Uploader>, std::string> create(Device &device, UploadOptions const &options);
  ~Uploader();
  Uploader(Uploader const &) = delete;
  Uploader &operator=(Uploader const &) = delete;

  /**
   * @brief Copy `bytes` into the staging ring now (on the calling thread) and queue the copy to `target`.
   * @param done Called by `collect` after the frame that carries the copy has completed.
   */
  std::expected<void, UploadError> upload(BufferTarget target, std::span<std::uint8_t const> bytes, Completion done = {});
  std::expected<void, UploadError> upload(ImageTarget target, std::span<std::uint8_t const> bytes, Completion done = {});

  /**
   * @brief Append the copies of as many queued uploads as the budget allows to `frame`'s commands. A copy whose `BufferTarget::cancelled`
   * is set is dropped here instead (its staging bytes are freed at once and it spends none of the budget). @return The bytes recorded.
   */
  std::uint64_t record(Frame const &frame);

  /** @brief Free the staging of every frame up to `completed` (the frame loop's `completed()`) and run their completions, in order. @return How many ran. */
  std::size_t collect(std::uint64_t completed);

  UploadStats stats() const;
  vk::DeviceSize budgetBytes() const noexcept { return budgetBytes_; }

private:
  struct Request {
    bool isImage = false;
    vk::Buffer staging{};
    vk::DeviceSize stagingOffset = 0;
    vk::DeviceSize size = 0;
    /** The ring's ticket, 0 for a staging buffer of its own. */
    std::uint64_t ticket = 0;
    std::optional<Buffer> own;
    BufferTarget buffer;
    ImageTarget image;
    Completion done;
  };

  struct InFlight {
    std::uint64_t frame = 0;
    std::size_t uploads = 0;
    std::vector<std::uint64_t> tickets;
    std::vector<Buffer> own;
    std::vector<Completion> done;
  };

  Uploader(Device &device, Buffer ring, UploadOptions const &options);

  std::expected<void, UploadError> enqueue(Request request, std::span<std::uint8_t const> bytes);

  Device &device_;
  Buffer ringBuffer_;
  RingAllocator ring_;
  vk::DeviceSize const budgetBytes_;

  mutable std::mutex queueMutex_;
  std::deque<Request> queue_;

  // Only the frame thread touches these.
  std::deque<InFlight> inFlight_;

  std::atomic<std::uint64_t> uploads_{0};
  std::atomic<std::uint64_t> bytes_{0};
  std::atomic<std::uint64_t> frameLimited_{0};
  std::atomic<std::uint64_t> dedicated_{0};
  std::atomic<std::uint64_t> cancelled_{0};
  std::atomic<std::uint64_t> inFlightCount_{0};
};

} // namespace rhi
