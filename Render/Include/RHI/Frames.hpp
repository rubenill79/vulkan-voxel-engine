#pragma once

#include <cstdint>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

#include "RHI/Device.hpp"

/**
 * @file
 * The frame loop (Docs/adr/009-graphics-foundation.md, section D): at most N frames in flight, paced by one timeline
 * semaphore whose value is the number of the last frame the GPU has finished.
 *
 * A frame is `begin()`, record into `Frame::commands`, `submit()`. `begin()` first waits for the frame N before this one (the
 * previous user of its slot), then frees what was retired up to the frame the GPU has completed, then hands out the slot's
 * command buffer. Frames are numbered from 1. Everything here belongs to the thread that runs the frames.
 */
namespace rhi {

/** @brief One frame being recorded. */
struct Frame {
  /** The frame's number, 1 for the first. The timeline semaphore reaches it when the GPU has finished the frame. */
  std::uint64_t number = 0;
  /** Which of the `framesInFlight` sets of per-frame resources this frame uses. */
  std::uint32_t slot = 0;
  /** The slot's command buffer, already begun (one-time submit). */
  vk::raii::CommandBuffer *commands = nullptr;
  /** A binary semaphore for `vkAcquireNextImageKHR` to signal: the slot's, free because its last user has completed. */
  vk::Semaphore imageAvailable{};
};

/** @brief The binary semaphores of a swapchain frame: what the submit waits for and what it signals for the presentation. */
struct SubmitSync {
  vk::Semaphore wait{};
  /** The stage that needs `wait` (the image is first written at `eColorAttachmentOutput`). */
  vk::PipelineStageFlags2 waitStage = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
  vk::Semaphore signal{};
};

class FrameLoop {
public:
  /** @param framesInFlight 1 to `maxFramesInFlight`. */
  FrameLoop(Device &device, std::uint32_t framesInFlight);
  FrameLoop(FrameLoop const &) = delete;
  FrameLoop &operator=(FrameLoop const &) = delete;
  /** @brief Waits for the frames in flight and frees what is retired, so that the device can be destroyed after it. */
  ~FrameLoop();

  /**
   * @brief Wait for the frame's slot to be free, free what the completed frames retired, and begin the slot's command buffer.
   * The previous frame must have been submitted or skipped.
   */
  Frame begin();

  /** @brief End the command buffer and submit it; the timeline semaphore gets the frame's number when the GPU is done with it. */
  void submit(Frame const &frame, SubmitSync const &sync = {});

  /** @brief Give the frame up (nothing to draw, e.g. the swapchain was out of date): the number is spent, and the timeline still gets it. */
  void skip(Frame const &frame);

  /** @brief The last frame the GPU has finished. */
  std::uint64_t completed() const;
  /** @brief The last frame started. */
  std::uint64_t current() const noexcept { return current_; }
  std::uint32_t framesInFlight() const noexcept { return framesInFlight_; }

  /** @brief Wait until every submitted frame has finished and free what they retired. */
  void waitIdle();

private:
  struct Slot {
    vk::raii::CommandPool pool;
    vk::raii::CommandBuffer commands;
    vk::raii::Semaphore imageAvailable;
  };

  void waitFor(std::uint64_t frame);

  Device &device_;
  std::uint32_t framesInFlight_;
  vk::raii::Semaphore timeline_;
  std::vector<Slot> slots_;
  std::uint64_t current_ = 0;
  bool open_ = false;
};

} // namespace rhi
