#include "Scene/ScenePass.hpp"

#include <cstring>

#include "Assert/Assert.hpp"
#include "Logging/Log.hpp"
#include "RHI/Barriers.hpp"

namespace scene {

namespace {

logging::Channel const sceneChannel{"render.scene"};

constexpr vk::DeviceSize alignUp(vk::DeviceSize value, vk::DeviceSize alignment) noexcept { return (value + alignment - 1) / alignment * alignment; }

} // namespace

// ---- SceneTargets ----

std::expected<SceneTargets, std::string> SceneTargets::create(rhi::Device &device, rhi::BindlessSet &bindless, vk::Extent2D extent) {
  if (extent.width == 0 || extent.height == 0) {
    return std::unexpected("the scene targets need a size of at least one pixel");
  }
  auto color = rhi::Image::create(device, rhi::ImageInfo{.extent = extent,
                                                         .format = hdrFormat,
                                                         .usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled});
  if (!color) {
    return std::unexpected("cannot make the HDR image: " + color.error());
  }
  auto depth = rhi::Image::create(device, rhi::ImageInfo{.extent = extent,
                                                         .format = depthFormat,
                                                         .usage = vk::ImageUsageFlagBits::eDepthStencilAttachment,
                                                         .aspect = vk::ImageAspectFlagBits::eDepth});
  if (!depth) {
    return std::unexpected("cannot make the depth image: " + depth.error());
  }
  std::optional<rhi::Slot> const slot = bindless.acquire();
  if (!slot) {
    return std::unexpected("no bindless slot is free for the HDR image");
  }
  // The image is written to the slot in the layout it is read in; it is not read before the scene pass has put it there.
  bindless.write(*slot, color->view());
  return SceneTargets(bindless, std::move(*color), std::move(*depth), *slot);
}

SceneTargets::SceneTargets(SceneTargets &&other) noexcept
    : bindless_(other.bindless_),
      color_(std::move(other.color_)),
      depth_(std::move(other.depth_)),
      slot_(other.slot_),
      colorLayout_(other.colorLayout_) {
  other.slot_.reset();
}

SceneTargets &SceneTargets::operator=(SceneTargets &&other) noexcept {
  if (this != &other) {
    release();
    bindless_ = other.bindless_;
    color_ = std::move(other.color_);
    depth_ = std::move(other.depth_);
    slot_ = other.slot_;
    colorLayout_ = other.colorLayout_;
    other.slot_.reset();
  }
  return *this;
}

SceneTargets::~SceneTargets() { release(); }

void SceneTargets::release() noexcept {
  if (slot_ && bindless_ != nullptr) {
    bindless_->release(*slot_);
  }
  slot_.reset();
}

// ---- ScenePass ----

std::expected<std::unique_ptr<ScenePass>, std::string> ScenePass::create(rhi::Device &device, rhi::BindlessSet &bindless, rhi::PipelineLibrary &pipelines,
                                                                         std::uint32_t framesInFlight, Options const &options) {
  if (framesInFlight == 0 || options.maxDraws == 0) {
    return std::unexpected("the scene pass needs at least one frame in flight and one draw");
  }
  std::unique_ptr<ScenePass> pass(new ScenePass(bindless, pipelines, options));
  pass->drawsOffset_ = alignUp(sizeof(FrameConstants), 256);
  vk::DeviceSize const bytes = pass->drawsOffset_ + vk::DeviceSize{options.maxDraws} * sizeof(DrawData);
  for (std::uint32_t slot = 0; slot < framesInFlight; ++slot) {
    auto buffer = rhi::Buffer::create(device, rhi::BufferInfo{.size = bytes,
                                                              .usage = vk::BufferUsageFlagBits::eShaderDeviceAddress | vk::BufferUsageFlagBits::eStorageBuffer,
                                                              .use = rhi::MemoryUse::Upload});
    if (!buffer) {
      return std::unexpected("cannot make the frame's constants and draw buffer: " + buffer.error());
    }
    pass->frameBuffers_.push_back(std::move(*buffer));
  }
  return pass;
}

rhi::GraphicsPipelineDesc ScenePass::sceneDesc() const {
  rhi::GraphicsPipelineDesc desc;
  desc.shader = options_.shader;
  desc.vertexEntry = "sceneVertex";
  desc.fragmentEntry = "sceneFragment";
  desc.colorFormat = hdrFormat;
  desc.depthFormat = depthFormat;
  desc.depthCompare = vk::CompareOp::eGreater;
  desc.depthWrite = true;
  desc.cull = vk::CullModeFlagBits::eBack;
  // glTF's front faces run counter-clockwise as the viewer sees them. The projection's y flip is what puts the picture upright in
  // Vulkan's y-down framebuffer, and Vulkan measures the winding as it looks on the screen, so they still run counter-clockwise.
  desc.frontFace = vk::FrontFace::eCounterClockwise;
  return desc;
}

rhi::GraphicsPipelineDesc ScenePass::presentDesc(vk::Format destination) const {
  rhi::GraphicsPipelineDesc desc;
  desc.shader = options_.shader;
  desc.vertexEntry = "presentVertex";
  desc.fragmentEntry = "presentFragment";
  desc.colorFormat = destination;
  desc.cull = vk::CullModeFlagBits::eNone;
  return desc;
}

SceneStats ScenePass::record(rhi::Frame const &frame, SceneTargets &targets, FrameConstants const &constants, SceneList const &list) {
  ENGINE_CHECK(frame.slot < frameBuffers_.size(), "a frame slot past the scene pass's buffers");
  SceneStats stats;
  if (frame.slot >= frameBuffers_.size()) {
    return stats;
  }
  rhi::Buffer &buffer = frameBuffers_[frame.slot];
  std::span<DrawData const> const data = list.data();
  std::size_t const count = std::min<std::size_t>(data.size(), options_.maxDraws);
  stats.overflow = static_cast<std::uint32_t>(data.size() - count);
  if (stats.overflow > 0) {
    logging::warning(sceneChannel, "{} draws do not fit the frame's buffer of {}: they are left out", stats.overflow, options_.maxDraws);
  }
  auto *const bytes = static_cast<std::uint8_t *>(buffer.mapped());
  std::memcpy(bytes, &constants, sizeof(constants));
  std::memcpy(bytes + drawsOffset_, data.data(), count * sizeof(DrawData));
  buffer.flush();

  vk::raii::CommandBuffer &commands = *frame.commands;
  // The depth image is cleared every frame, so what it held does not matter; the colour image is cleared too.
  rhi::transitionImage(commands, targets.color_.handle(), vk::ImageLayout::eUndefined, vk::ImageLayout::eColorAttachmentOptimal);
  rhi::transitionImage(commands, targets.depth_.handle(), vk::ImageLayout::eUndefined, vk::ImageLayout::eDepthStencilAttachmentOptimal,
                       vk::ImageAspectFlagBits::eDepth);

  vk::RenderingAttachmentInfo const color{
      .imageView = targets.color_.view(),
      .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
      .loadOp = vk::AttachmentLoadOp::eClear,
      .storeOp = vk::AttachmentStoreOp::eStore,
      .clearValue = vk::ClearValue{vk::ClearColorValue{options_.clearColor}},
  };
  // Reverse-Z: the far plane is 0, so the depth is cleared to 0 and a nearer fragment is greater.
  vk::RenderingAttachmentInfo const depth{
      .imageView = targets.depth_.view(),
      .imageLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
      .loadOp = vk::AttachmentLoadOp::eClear,
      .storeOp = vk::AttachmentStoreOp::eDontCare,
      .clearValue = vk::ClearValue{vk::ClearDepthStencilValue{0.0f, 0}},
  };
  vk::Extent2D const extent = targets.extent();
  commands.beginRendering(vk::RenderingInfo{
      .renderArea = {{0, 0}, extent},
      .layerCount = 1,
      .colorAttachmentCount = 1,
      .pColorAttachments = &color,
      .pDepthAttachment = &depth,
  });
  commands.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f});
  commands.setScissor(0, vk::Rect2D{{0, 0}, extent});

  vk::Pipeline const pipeline = pipelines_.get(sceneDesc());
  stats.pipelineReady = pipeline != vk::Pipeline{};
  if (stats.pipelineReady && count > 0) {
    bindless_.bind(commands);
    commands.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
    ScenePush const push{.frame = buffer.address(), .draws = buffer.address() + drawsOffset_};
    commands.pushConstants<ScenePush>(bindless_.pipelineLayout(), rhi::BindlessSet::stages, 0, push);
    vk::Buffer bound{};
    for (DrawCall const &call : list.calls()) {
      if (call.drawIndex >= count) {
        continue;
      }
      if (call.indexBuffer != bound) {
        commands.bindIndexBuffer(call.indexBuffer, 0, vk::IndexType::eUint32);
        bound = call.indexBuffer;
      }
      commands.drawIndexed(call.indexCount, 1, call.firstIndex, 0, call.drawIndex);
      ++stats.drawn;
    }
  }
  commands.endRendering();
  rhi::transitionImage(commands, targets.color_.handle(), vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eShaderReadOnlyOptimal);
  targets.colorLayout_ = vk::ImageLayout::eShaderReadOnlyOptimal;
  return stats;
}

bool ScenePass::recordPresent(vk::raii::CommandBuffer &commands, SceneTargets &targets, vk::Format destination, vk::Extent2D extent, float exposure,
                              bool encodeSrgb) {
  ENGINE_ASSERT(targets.colorLayout_ == vk::ImageLayout::eShaderReadOnlyOptimal, "the present pass needs the scene pass to have run first");
  vk::Pipeline const pipeline = pipelines_.get(presentDesc(destination));
  if (pipeline == vk::Pipeline{}) {
    return false;
  }
  commands.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f});
  commands.setScissor(0, vk::Rect2D{{0, 0}, extent});
  bindless_.bind(commands);
  commands.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
  ScenePush const push{.texture = targets.colorSlot().index,
                       .sampler = static_cast<std::uint32_t>(rhi::SamplerKind::LinearClamp),
                       .exposure = exposure,
                       .flags = encodeSrgb ? 1u : 0u};
  commands.pushConstants<ScenePush>(bindless_.pipelineLayout(), rhi::BindlessSet::stages, 0, push);
  commands.draw(3, 1, 0, 0);
  return true;
}

} // namespace scene
