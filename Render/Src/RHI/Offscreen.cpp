#include "RHI/Offscreen.hpp"

#include "Assert/Assert.hpp"
#include "RHI/Barriers.hpp"

namespace rhi {

std::expected<OffscreenTarget, std::string> OffscreenTarget::create(Device &device, vk::Extent2D extent, vk::Format format) {
  std::expected<Image, std::string> color = Image::create(
      device, ImageInfo{.extent = extent, .format = format,
                        .usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc});
  if (!color) {
    return std::unexpected(std::move(color.error()));
  }
  std::expected<Buffer, std::string> readback = Buffer::create(
      device, BufferInfo{.size = vk::DeviceSize{extent.width} * extent.height * 4, .usage = vk::BufferUsageFlagBits::eTransferDst,
                         .use = MemoryUse::Readback});
  if (!readback) {
    return std::unexpected(std::move(readback.error()));
  }
  return OffscreenTarget(std::move(*color), std::move(*readback));
}

void OffscreenTarget::beginRendering(vk::raii::CommandBuffer &commands, std::array<float, 4> clear) {
  transitionImage(commands, color_.handle(), layout_, vk::ImageLayout::eColorAttachmentOptimal);
  layout_ = vk::ImageLayout::eColorAttachmentOptimal;

  vk::RenderingAttachmentInfo const attachment{
      .imageView = color_.view(),
      .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
      .loadOp = vk::AttachmentLoadOp::eClear,
      .storeOp = vk::AttachmentStoreOp::eStore,
      .clearValue = vk::ClearValue{vk::ClearColorValue{clear}},
  };
  commands.beginRendering(vk::RenderingInfo{
      .renderArea = {{0, 0}, color_.extent()},
      .layerCount = 1,
      .colorAttachmentCount = 1,
      .pColorAttachments = &attachment,
  });
}

void OffscreenTarget::endRendering(vk::raii::CommandBuffer &commands) { commands.endRendering(); }

void OffscreenTarget::recordReadback(vk::raii::CommandBuffer &commands) {
  transitionImage(commands, color_.handle(), layout_, vk::ImageLayout::eTransferSrcOptimal);
  layout_ = vk::ImageLayout::eTransferSrcOptimal;
  recordCopyOut(commands);
}

void OffscreenTarget::recordCopyOut(vk::raii::CommandBuffer &commands) {
  vk::BufferImageCopy const region{
      .bufferOffset = 0,
      .bufferRowLength = 0,
      .bufferImageHeight = 0,
      .imageSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor, .mipLevel = 0, .baseArrayLayer = 0, .layerCount = 1},
      .imageOffset = {0, 0, 0},
      .imageExtent = {color_.extent().width, color_.extent().height, 1},
  };
  commands.copyImageToBuffer(color_.handle(), vk::ImageLayout::eTransferSrcOptimal, readback_.handle(), region);

  // Make the copy's writes visible to the host once the frame's timeline value is reached.
  vk::BufferMemoryBarrier2 const barrier{
      .srcStageMask = vk::PipelineStageFlagBits2::eAllTransfer,
      .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
      .dstStageMask = vk::PipelineStageFlagBits2::eHost,
      .dstAccessMask = vk::AccessFlagBits2::eHostRead,
      .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
      .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
      .buffer = readback_.handle(),
      .offset = 0,
      .size = vk::WholeSize,
  };
  commands.pipelineBarrier2(vk::DependencyInfo{.bufferMemoryBarrierCount = 1, .pBufferMemoryBarriers = &barrier});
}

std::span<std::uint8_t const> OffscreenTarget::pixels() const {
  readback_.invalidate();
  return {static_cast<std::uint8_t const *>(readback_.mapped()), static_cast<std::size_t>(readback_.size())};
}

} // namespace rhi
