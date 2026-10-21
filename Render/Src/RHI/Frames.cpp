#include "RHI/Frames.hpp"

#include <array>
#include <limits>

#include "Assert/Assert.hpp"
#include "Profiler/Profiler.hpp"
#include "RHI/Policy.hpp"

namespace rhi {

namespace {

vk::raii::Semaphore makeTimeline(vk::raii::Device &device) {
  vk::SemaphoreTypeCreateInfo const type{.semaphoreType = vk::SemaphoreType::eTimeline, .initialValue = 0};
  return vk::raii::Semaphore(device, vk::SemaphoreCreateInfo{.pNext = &type});
}

} // namespace

FrameLoop::FrameLoop(Device &device, std::uint32_t framesInFlight)
    : device_(device), framesInFlight_(framesInFlight), timeline_(makeTimeline(device.vulkan())) {
  ENGINE_CHECK(framesInFlight >= 1 && framesInFlight <= maxFramesInFlight, "frames in flight must be 1 to 3");
  slots_.reserve(framesInFlight);
  for (std::uint32_t i = 0; i < framesInFlight; ++i) {
    vk::raii::CommandPool pool(device.vulkan(), vk::CommandPoolCreateInfo{.queueFamilyIndex = device.queueFamily()});
    vk::raii::CommandBuffers buffers(device.vulkan(), vk::CommandBufferAllocateInfo{.commandPool = *pool,
                                                                                    .level = vk::CommandBufferLevel::ePrimary,
                                                                                    .commandBufferCount = 1});
    slots_.push_back(Slot{std::move(pool), std::move(buffers.front()), vk::raii::Semaphore(device.vulkan(), vk::SemaphoreCreateInfo{})});
  }
}

FrameLoop::~FrameLoop() {
  try {
    waitIdle();
  } catch (vk::SystemError const &) {
    // The device is lost: nothing more to wait for, and the destructors that follow do not need the GPU.
  }
}

void FrameLoop::waitFor(std::uint64_t frame) {
  if (frame == 0) {
    return;
  }
  vk::Semaphore const handle = *timeline_;
  vk::SemaphoreWaitInfo const wait{.semaphoreCount = 1, .pSemaphores = &handle, .pValues = &frame};
  vk::Result const result = device_.vulkan().waitSemaphores(wait, std::numeric_limits<std::uint64_t>::max());
  ENGINE_CHECK(result == vk::Result::eSuccess, "waiting for the frame's timeline value failed");
}

std::uint64_t FrameLoop::completed() const { return timeline_.getCounterValue(); }

Frame FrameLoop::begin() {
  ENGINE_ASSERT(!open_, "begin() with the previous frame neither submitted nor skipped");
  ENGINE_ZONE("frame.begin");
  std::uint64_t const number = ++current_;
  waitFor(framesToWaitFor(number, framesInFlight_));

  Retirer &retirer = device_.retirer();
  retirer.beginFrame(number);
  retirer.collect(completed());

  Slot &slot = slots_[slotOf(number, framesInFlight_)];
  slot.pool.reset();
  slot.commands.begin(vk::CommandBufferBeginInfo{.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit});
  open_ = true;
  return Frame{number, slotOf(number, framesInFlight_), &slot.commands, *slot.imageAvailable};
}

void FrameLoop::submit(Frame const &frame, SubmitSync const &sync) {
  ENGINE_ASSERT(open_ && frame.number == current_, "submit() of a frame that is not the one begun");
  ENGINE_ZONE("frame.submit");
  frame.commands->end();

  vk::CommandBufferSubmitInfo const commands{.commandBuffer = **frame.commands};
  std::array<vk::SemaphoreSubmitInfo, 2> signals;
  std::uint32_t signalCount = 0;
  signals[signalCount++] = {.semaphore = *timeline_, .value = frame.number, .stageMask = vk::PipelineStageFlagBits2::eAllCommands};
  if (sync.signal != vk::Semaphore{}) {
    signals[signalCount++] = {.semaphore = sync.signal, .value = 0, .stageMask = vk::PipelineStageFlagBits2::eAllCommands};
  }
  vk::SemaphoreSubmitInfo wait{};
  std::uint32_t waitCount = 0;
  if (sync.wait != vk::Semaphore{}) {
    wait = {.semaphore = sync.wait, .value = 0, .stageMask = sync.waitStage};
    waitCount = 1;
  }
  vk::SubmitInfo2 const info{
      .waitSemaphoreInfoCount = waitCount,
      .pWaitSemaphoreInfos = &wait,
      .commandBufferInfoCount = 1,
      .pCommandBufferInfos = &commands,
      .signalSemaphoreInfoCount = signalCount,
      .pSignalSemaphoreInfos = signals.data(),
  };
  device_.queue().submit2(info);
  open_ = false;
}

void FrameLoop::skip(Frame const &frame) {
  ENGINE_ASSERT(open_ && frame.number == current_, "skip() of a frame that is not the one begun");
  frame.commands->end();
  // An empty submission that only signals the timeline, so that the frames after this one find the value they wait for.
  vk::SemaphoreSubmitInfo const signal{.semaphore = *timeline_, .value = frame.number, .stageMask = vk::PipelineStageFlagBits2::eAllCommands};
  device_.queue().submit2(vk::SubmitInfo2{.signalSemaphoreInfoCount = 1, .pSignalSemaphoreInfos = &signal});
  open_ = false;
}

void FrameLoop::waitIdle() {
  ENGINE_ASSERT(!open_, "waitIdle() in the middle of a frame");
  waitFor(current_);
  device_.retirer().collect(completed());
}

} // namespace rhi
