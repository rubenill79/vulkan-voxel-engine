#include <doctest/doctest.h>

#include <cstdint>

#include "RHI/Barriers.hpp"

using namespace rhi;
using Access = vk::AccessFlagBits2;
using Stage = vk::PipelineStageFlagBits2;
using Layout = vk::ImageLayout;

TEST_CASE("discarding_the_contents_waits_for_everything_before_and_makes_nothing_visible") {
  SyncScope const source = scopeOf(Layout::eUndefined, true);
  CHECK(source.stage == Stage::eAllCommands);
  CHECK(source.access == Access::eNone);
}

TEST_CASE("the_scope_of_each_layout_is_the_stages_and_accesses_of_the_work_done_in_it") {
  CHECK(scopeOf(Layout::eColorAttachmentOptimal, true) == SyncScope{Stage::eColorAttachmentOutput, Access::eColorAttachmentRead | Access::eColorAttachmentWrite});
  CHECK(scopeOf(Layout::eColorAttachmentOptimal, false) == scopeOf(Layout::eColorAttachmentOptimal, true));
  CHECK(scopeOf(Layout::eDepthStencilAttachmentOptimal, false) ==
        SyncScope{Stage::eEarlyFragmentTests | Stage::eLateFragmentTests, Access::eDepthStencilAttachmentRead | Access::eDepthStencilAttachmentWrite});
  CHECK(scopeOf(Layout::eShaderReadOnlyOptimal, false) == SyncScope{Stage::eFragmentShader | Stage::eComputeShader, Access::eShaderSampledRead});
  CHECK(scopeOf(Layout::eTransferSrcOptimal, true) == SyncScope{Stage::eAllTransfer, Access::eTransferRead});
  CHECK(scopeOf(Layout::eTransferDstOptimal, false) == SyncScope{Stage::eAllTransfer, Access::eTransferWrite});
  CHECK(scopeOf(Layout::eGeneral, true) == SyncScope{Stage::eAllCommands, Access::eMemoryRead | Access::eMemoryWrite});
  // A layout the table does not list is treated as General: waiting too much is slow and never wrong.
  CHECK(scopeOf(Layout::eReadOnlyOptimal, false) == scopeOf(Layout::eGeneral, false));
}

TEST_CASE("presenting_hands_the_image_over_through_the_semaphore_and_not_through_the_barrier") {
  CHECK(scopeOf(Layout::ePresentSrcKHR, false) == SyncScope{Stage::eNone, Access::eNone});
  // Coming back out of presentation waits for everything, with nothing to make visible.
  CHECK(scopeOf(Layout::ePresentSrcKHR, true) == SyncScope{Stage::eAllCommands, Access::eNone});
}

TEST_CASE("a_transition_waits_for_the_work_of_the_old_layout_and_makes_the_new_one_visible_for_every_mip_and_layer") {
  // A handle that is no image: the barrier is data, never recorded here. 0x2a is as good a number as any.
  vk::Image const image{reinterpret_cast<VkImage>(std::uintptr_t{0x2a})};

  vk::ImageMemoryBarrier2 const draw = imageBarrier(image, Layout::eUndefined, Layout::eColorAttachmentOptimal);
  CHECK(draw.image == image);
  CHECK(draw.oldLayout == Layout::eUndefined);
  CHECK(draw.newLayout == Layout::eColorAttachmentOptimal);
  CHECK(draw.srcStageMask == Stage::eAllCommands);
  CHECK(draw.srcAccessMask == Access::eNone);
  CHECK(draw.dstStageMask == Stage::eColorAttachmentOutput);
  CHECK(draw.dstAccessMask == (Access::eColorAttachmentRead | Access::eColorAttachmentWrite));
  CHECK(draw.srcQueueFamilyIndex == vk::QueueFamilyIgnored);
  CHECK(draw.dstQueueFamilyIndex == vk::QueueFamilyIgnored);
  CHECK(draw.subresourceRange.aspectMask == vk::ImageAspectFlagBits::eColor);
  CHECK(draw.subresourceRange.baseMipLevel == 0);
  CHECK(draw.subresourceRange.levelCount == vk::RemainingMipLevels);
  CHECK(draw.subresourceRange.baseArrayLayer == 0);
  CHECK(draw.subresourceRange.layerCount == vk::RemainingArrayLayers);

  // Into presentation the destination is nothing; the source is what the drawing did.
  vk::ImageMemoryBarrier2 const present = imageBarrier(image, Layout::eColorAttachmentOptimal, Layout::ePresentSrcKHR);
  CHECK(present.srcStageMask == Stage::eColorAttachmentOutput);
  CHECK(present.srcAccessMask == (Access::eColorAttachmentRead | Access::eColorAttachmentWrite));
  CHECK(present.dstStageMask == Stage::eNone);
  CHECK(present.dstAccessMask == Access::eNone);

  // Out of presentation the source waits for everything and the destination is the new layout's.
  vk::ImageMemoryBarrier2 const back = imageBarrier(image, Layout::ePresentSrcKHR, Layout::eTransferDstOptimal);
  CHECK(back.srcStageMask == Stage::eAllCommands);
  CHECK(back.srcAccessMask == Access::eNone);
  CHECK(back.dstStageMask == Stage::eAllTransfer);
  CHECK(back.dstAccessMask == Access::eTransferWrite);

  // Another aspect is carried through.
  vk::ImageMemoryBarrier2 const depth =
      imageBarrier(image, Layout::eUndefined, Layout::eDepthStencilAttachmentOptimal, vk::ImageAspectFlagBits::eDepth);
  CHECK(depth.subresourceRange.aspectMask == vk::ImageAspectFlagBits::eDepth);
}
