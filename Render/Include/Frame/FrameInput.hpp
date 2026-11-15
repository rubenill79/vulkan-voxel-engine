#pragma once

#include <cstdint>
#include <functional>
#include <optional>

#include <vulkan/vulkan_raii.hpp>

#include "Graph/Execute.hpp"
#include "Graph/Graph.hpp"
#include "Graph/Usage.hpp"
#include "Input/InputState.hpp"
#include "RHI/Frames.hpp"

namespace rhi {
class Uploader;
}

/**
 * @file
 * What a program gives the frame loop and what it is given back (Docs/adr/012-input-ui-and-gpu-timing.md, section G): a function that fills
 * the frame's render graph. The window's loop (`frame::Viewer`) and an offscreen test run **the same function** through `recordFrame`, so
 * what the window draws is what the tests read back.
 */
namespace frame {

/** @brief The image a frame is drawn into: the swapchain's image, or an offscreen one's. */
struct Target {
  vk::Image image{};
  vk::ImageView view{};
  vk::Format format = vk::Format::eUndefined;
  vk::Extent2D extent{};
  /** The last use of the image's contents; none is an image with no contents (an acquired swapchain image). */
  std::optional<rhi::graph::Usage> startsIn;
  /** The state to leave it in: `Present` for the swapchain, `TransferSrc` for an image that is read back. */
  rhi::graph::Usage endsIn = rhi::graph::Usage::Present;
  /** What the owner made the image with, when a pass's usage must be checked against it; empty is not checked. */
  vk::ImageUsageFlags usage{};
};

/**
 * @brief What the function that fills a frame is given. Everything here lives until `Executor::run` has returned, which is when the record
 * functions that the passes added run, so a pass may keep a pointer to anything in it.
 */
struct FrameInput {
  /** Frames drawn before this one (0 for the first); not the `rhi::Frame`'s number, which also counts the frames skipped. */
  std::uint64_t index = 0;
  rhi::Frame const &frame;
  /** Seconds since the loop started and since the previous frame began (0 for the first). A wall clock: never an input to deterministic code. */
  double seconds = 0.0;
  double deltaSeconds = 0.0;
  /** The keyboard and the mouse as of this frame (`Application::tick` has opened the input frame and delivered the events). */
  input::InputState const &input;
  rhi::graph::Graph &graph;
  /** The image the frame ends up in, already imported into `graph`: the function's passes write it (`colorOutput`, `writeImage`...). */
  rhi::graph::ImageId backbuffer;
  /**
   * What the uploader copied into the GPU's own memory this frame (mesh data, in practice), as a resource that idles in `GeometryRead`: a pass
   * that draws from a mesh pool declares `readMemory(uploads, Usage::GeometryRead)`, which is what puts it after the upload pass. Imported in
   * every frame, whether there is an uploader or not.
   */
  rhi::graph::MemoryId uploads;
  vk::Extent2D extent{};
  vk::Format format = vk::Format::eUndefined;
};

/** @brief The function a program gives the loop: add the frame's passes to `input.graph`, ending in `input.backbuffer`. */
using FrameFunction = std::function<void(FrameInput const &)>;

/** @brief What `recordFrame` did. */
struct Recorded {
  rhi::graph::ExecuteStats stats;
  /** The stage that first uses the backbuffer in the plan: what the submit's wait on the acquire must name. Valid when `stats.recorded`. */
  vk::PipelineStageFlags2 backbufferFirstStage = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
};

/**
 * @brief The shared step of a frame: clear `graph`, import `target` as the backbuffer and the uploads, add the **upload pass** first when the
 * `uploader` (may be null) has copies queued (a pass with nothing to copy is a barrier for nothing), let `fill` add the passes, and record the
 * plan into `frame`'s command buffer through `executor`. The caller submits (a window's loop waits on the acquire and signals the
 * presentation; a test has no swapchain), and has already called `Uploader::collect` for this frame.
 */
Recorded recordFrame(rhi::graph::Executor &executor, rhi::graph::Graph &graph, rhi::Frame const &frame, Target const &target, std::uint64_t index,
                     double seconds, double deltaSeconds, input::InputState const &input, FrameFunction const &fill,
                     rhi::Uploader *uploader = nullptr);

} // namespace frame
