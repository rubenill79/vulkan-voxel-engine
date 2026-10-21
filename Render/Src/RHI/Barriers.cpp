#include "RHI/Barriers.hpp"

namespace rhi {

SyncScope scopeOf(vk::ImageLayout layout, bool source) noexcept {
  using Access = vk::AccessFlagBits2;
  using Stage = vk::PipelineStageFlagBits2;
  switch (layout) {
  case vk::ImageLayout::eUndefined:
    return {Stage::eAllCommands, Access::eNone};
  case vk::ImageLayout::eColorAttachmentOptimal:
    return {Stage::eColorAttachmentOutput, Access::eColorAttachmentRead | Access::eColorAttachmentWrite};
  case vk::ImageLayout::eDepthStencilAttachmentOptimal:
    return {Stage::eEarlyFragmentTests | Stage::eLateFragmentTests, Access::eDepthStencilAttachmentRead | Access::eDepthStencilAttachmentWrite};
  case vk::ImageLayout::eShaderReadOnlyOptimal:
    return {Stage::eFragmentShader | Stage::eComputeShader, Access::eShaderSampledRead};
  case vk::ImageLayout::eTransferSrcOptimal:
    return {Stage::eAllTransfer, Access::eTransferRead};
  case vk::ImageLayout::eTransferDstOptimal:
    return {Stage::eAllTransfer, Access::eTransferWrite};
  case vk::ImageLayout::ePresentSrcKHR:
    // Out of presentation: wait for all; into it: nothing, the semaphore the present waits on carries the dependency.
    return source ? SyncScope{Stage::eAllCommands, Access::eNone} : SyncScope{Stage::eNone, Access::eNone};
  default: // General and anything not listed: all of it
    return {Stage::eAllCommands, Access::eMemoryRead | Access::eMemoryWrite};
  }
}

vk::ImageMemoryBarrier2 imageBarrier(vk::Image image, vk::ImageLayout from, vk::ImageLayout to, vk::ImageAspectFlags aspect) noexcept {
  SyncScope const before = scopeOf(from, true);
  SyncScope const after = scopeOf(to, false);
  return vk::ImageMemoryBarrier2{
      .srcStageMask = before.stage,
      .srcAccessMask = before.access,
      .dstStageMask = after.stage,
      .dstAccessMask = after.access,
      .oldLayout = from,
      .newLayout = to,
      .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
      .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
      .image = image,
      .subresourceRange = {.aspectMask = aspect, .baseMipLevel = 0, .levelCount = vk::RemainingMipLevels, .baseArrayLayer = 0,
                           .layerCount = vk::RemainingArrayLayers},
  };
}

void transitionImage(vk::raii::CommandBuffer &commands, vk::Image image, vk::ImageLayout from, vk::ImageLayout to,
                     vk::ImageAspectFlags aspect) {
  vk::ImageMemoryBarrier2 const barrier = imageBarrier(image, from, to, aspect);
  commands.pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &barrier});
}

} // namespace rhi
