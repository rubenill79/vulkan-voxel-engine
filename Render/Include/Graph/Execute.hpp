#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

#include "Graph/Graph.hpp"
#include "RHI/Bindless.hpp"
#include "RHI/Device.hpp"
#include "RHI/Frames.hpp"
#include "RHI/Resources.hpp"
#include "RHI/Timestamps.hpp"

/**
 * @file
 * The render graph on a GPU (Docs/adr/011-render-graph.md, sections D and E): the transient images of a frame, pooled for each frame slot,
 * and the executor that records a compiled `Plan` into the frame's command buffer: one `vkCmdPipelineBarrier2` before each pass, the
 * begin and end of a raster pass's dynamic rendering with the operations the plan derived, and the imports' last transitions.
 */
namespace rhi::graph {

/** @brief One barrier of a plan as the structure `vkCmdPipelineBarrier2` takes, for an image of the aspects `aspect` (every level and layer). */
vk::ImageMemoryBarrier2 toImageBarrier(Barrier const &barrier, vk::Image image, vk::ImageAspectFlags aspect) noexcept;
/** @brief One barrier of a plan on a memory: the global memory barrier with the same stages and accesses. */
vk::MemoryBarrier2 toMemoryBarrier(Barrier const &barrier) noexcept;

struct TransientPoolStats {
  /** Images held now (all slots), their bytes as the report counts them (`bytesOf`), and the bindless slots they hold. */
  std::uint32_t images = 0;
  std::uint64_t bytes = 0;
  std::uint32_t textures = 0;
  /** Since the start: images made, handed out again, and given back. */
  std::uint64_t made = 0;
  std::uint64_t reused = 0;
  std::uint64_t dropped = 0;
};

/**
 * @brief The images that passes make and read within a frame, kept between frames (ADR 011, section D, question 2).
 *
 * **One pool for each frame slot**, so an image is used by one frame at a time and the frame that used it last has completed when the slot
 * comes round again (`FrameLoop::begin` waits for it): the first transition of a frame needs no source stage. An image is found by its
 * description (format, extent, samples) and the usage flags the live passes need; a graph that asks for the same things every frame
 * makes nothing after the first rounds. An image that a slot's round did not ask for is kept for `keepFrames` more rounds of that slot (a
 * pass that is switched off and on again does not remake its targets) and then given back through its own destructor, which retires it, so
 * the frame that may still read it has completed before the memory is freed. No aliasing: two images that are never alive together still
 * have a memory each (the plan reports what aliasing could give back).
 *
 * An image that is sampled through the bindless set holds a slot of it, made when the image is first asked for as a texture and given back
 * with the image. The bindless set must outlive the pool, and the device both. One thread (the frame's).
 */
class TransientPool {
public:
  struct Entry {
    ImageDesc desc;
    vk::ImageUsageFlags usage{};
    Image image;
    /** The bindless slot that shows the image, made at the first `texture`. */
    std::optional<Slot> slot;
    /** Rounds of the slot that did not ask for it, since the last that did. */
    std::uint32_t idleRounds = 0;
    bool used = false;
  };

  /** @param bindless Where sampled images get their slots; null for a pool whose images are never sampled through it. */
  TransientPool(Device &device, BindlessSet *bindless, std::uint32_t slots, std::uint32_t keepFrames);
  TransientPool(TransientPool const &) = delete;
  TransientPool &operator=(TransientPool const &) = delete;
  ~TransientPool();

  /** @brief Start a round for frame slot `slot`: nothing is asked for yet. */
  void beginRound(std::uint32_t slot);
  /** @brief An image for the round: a free one of the slot with this description and these flags, or a new one. Null (and a line on the log) when it cannot be made. */
  Entry *acquire(std::uint32_t slot, ImageDesc const &desc, vk::ImageUsageFlags usage);
  /** @brief End the round: what it did not ask for ages a round, and what has gone `keepFrames` rounds unused is given back. */
  void endRound(std::uint32_t slot);

  /** @brief The index of the bindless slot that shows `entry`'s image (written once). The missing texture's, and a warning, when no slot is free or there is no bindless set. */
  std::uint32_t texture(Entry &entry);

  /** @brief Give every image of every slot back (retired: freed when the frames that may read them have completed). */
  void clear();

  TransientPoolStats stats() const;
  std::uint32_t slotCount() const noexcept { return static_cast<std::uint32_t>(slots_.size()); }
  /** @brief The images of one slot, for the report and for tests. */
  std::size_t imageCount(std::uint32_t slot) const { return slot < slots_.size() ? slots_[slot].size() : 0; }

private:
  void drop(Entry &entry) noexcept;

  Device &device_;
  BindlessSet *bindless_;
  std::uint32_t keepFrames_;
  std::vector<std::vector<std::unique_ptr<Entry>>> slots_;
  TransientPoolStats counters_;
};

class Executor;

/**
 * @brief What a pass's record function is given: the command buffer (already inside the dynamic rendering of a raster pass) and the images
 * of the graph as handles, views and sizes. A function records and touches only what its setup declared.
 */
class PassContext {
public:
  vk::raii::CommandBuffer &commands() const noexcept { return *frame_.commands; }
  Frame const &frame() const noexcept { return frame_; }
  /** @brief The index of this pass in the plan (`Plan::passes`). */
  std::uint32_t passIndex() const noexcept { return pass_; }
  /** @brief The extent of a raster pass's attachments; the viewport and the scissor are set to it already. */
  vk::Extent2D renderArea() const noexcept { return plan_.renderArea; }

  vk::Image image(ImageId id) const;
  vk::ImageView view(ImageId id) const;
  vk::Extent2D extentOf(ImageId id) const;
  /** @brief The bindless index that shows a transient image (it must be sampled by a live pass, so it has the flag): made at the first ask. */
  std::uint32_t textureOf(ImageId id);

private:
  friend class Executor;
  PassContext(Executor &executor, Frame const &frame, PlannedPass const &plan, std::uint32_t pass) noexcept
      : executor_(executor), frame_(frame), plan_(plan), pass_(pass) {}

  Executor &executor_;
  Frame const &frame_;
  PlannedPass const &plan_;
  std::uint32_t pass_;
};

struct ExecutorOptions {
  /** The frame loop's: a pool of transient images for each slot. */
  std::uint32_t framesInFlight = 2;
  /** The cvar `render.transient_keep_frames`: rounds of a slot an image may go unused before it is given back. */
  std::uint32_t keepFrames = 3;
  /**
   * The GPU's timestamps (ADR 012): the executor starts each frame's timing, writes a boundary after each pass and after the final barriers, and the
   * pool reads the frame back when its slot comes round again. Null: no timing. It must outlive the executor and be made for the same number of slots.
   */
  TimestampPool *timestamps = nullptr;
};

/** @brief What `Executor::run` did, for the status and for the tests. */
struct ExecuteStats {
  /** False when nothing was recorded: the plan had problems, or a transient could not be made. The frame should be skipped. */
  bool recorded = false;
  std::uint32_t passes = 0;
  std::uint32_t culled = 0;
  /** Barriers recorded (images and memories, the final ones included) and the `vkCmdPipelineBarrier2` calls that carried them. */
  std::uint32_t barriers = 0;
  std::uint32_t barrierCalls = 0;
  /** Transient images the frame uses, and how many of them the pool had to make. */
  std::uint32_t transients = 0;
  std::uint32_t transientsMade = 0;
};

/**
 * @brief Records a graph's plan. Make one for a frame loop, and for each frame: build the graph, `run`, submit.
 *
 * `run` compiles the graph if it is not compiled yet, finds an image for each live transient in the frame's slot, and records, for each
 * live pass in the order they were added, its barriers, the begin of its rendering (a raster pass), its record function, and the end of
 * the rendering; then the barriers that leave the imports in their final states. The record functions are moved out of the graph.
 */
class Executor {
public:
  /** @param bindless For the textures of transient images; may be null. */
  Executor(Device &device, BindlessSet *bindless, ExecutorOptions const &options);

  ExecuteStats run(Graph &graph, Frame const &frame);

  TransientPool &pool() noexcept { return pool_; }
  TransientPool const &pool() const noexcept { return pool_; }
  ExecuteStats const &lastStats() const noexcept { return last_; }

private:
  friend class PassContext;

  struct Resolved {
    vk::Image image{};
    vk::ImageView view{};
    vk::Extent2D extent{};
    TransientPool::Entry *entry = nullptr;
  };

  void recordBarriers(vk::raii::CommandBuffer &commands, Plan const &plan, std::vector<PlannedBarrier> const &barriers, ExecuteStats &stats);
  void beginRendering(vk::raii::CommandBuffer &commands, PlannedPass const &pass);

  TransientPool pool_;
  TimestampPool *timestamps_;
  std::vector<Resolved> resolved_;
  std::vector<vk::ImageMemoryBarrier2> imageBarriers_;
  std::vector<vk::MemoryBarrier2> memoryBarriers_;
  std::vector<vk::RenderingAttachmentInfo> colorAttachments_;
  ExecuteStats last_;
};

} // namespace rhi::graph
