#include "Rings/RingPass.hpp"

#include <algorithm>
#include <cstring>

#include "Assert/Assert.hpp"
#include "Graph/Execute.hpp"

namespace rings {

std::expected<std::unique_ptr<RingPass>, std::string> RingPass::create(rhi::Device &device, rhi::BindlessSet &bindless, rhi::PipelineLibrary &pipelines, std::uint32_t framesInFlight,
                                                                       Options const &options) {
  if (framesInFlight == 0) {
    return std::unexpected("the ring pass needs at least one frame in flight");
  }
  std::unique_ptr<RingPass> pass(new RingPass(bindless, pipelines, options));
  for (std::uint32_t slot = 0; slot < framesInFlight; ++slot) {
    auto buffer = rhi::Buffer::create(device, rhi::BufferInfo{.size = maxSystems * sizeof(RingConstants),
                                                              .usage = vk::BufferUsageFlagBits::eShaderDeviceAddress | vk::BufferUsageFlagBits::eStorageBuffer,
                                                              .use = rhi::MemoryUse::Upload});
    if (!buffer) {
      return std::unexpected("cannot make the frame's ring constants buffer: " + buffer.error());
    }
    pass->frameBuffers_.push_back(std::move(*buffer));
  }
  return pass;
}

rhi::GraphicsPipelineDesc RingPass::ringDesc() const {
  rhi::GraphicsPipelineDesc desc;
  desc.shader = options_.shader;
  desc.vertexEntry = "ringVertex";
  desc.fragmentEntry = "ringFragment";
  desc.colorFormat = colourFormat;
  desc.cull = vk::CullModeFlagBits::eNone;
  return desc;
}

graph::ImageId RingPass::addRings(graph::Graph &graph, graph::ImageId hdr, graph::ImageId depth, vk::Extent2D extent, std::span<RingConstants const> systems, RingStats *stats) {
  // Asked for with nothing to draw too, so that it is built by the time the first ringed body is close enough to have one.
  vk::Pipeline const pipeline = pipelines_.get(ringDesc());
  bool const ready = pipeline != vk::Pipeline{};
  std::size_t const count = std::min(systems.size(), maxSystems);
  if (stats != nullptr) {
    stats->pipelineReady = ready;
    stats->drawn = ready ? static_cast<std::uint32_t>(count) : 0u;
  }
  if (!ready) {
    return hdr;
  }
  graph::ImageId shown = hdr;
  for (std::size_t i = 0; i < count; ++i) {
    graph::ImageId const input = shown;
    graph::ImageId const output = graph.createImage("rings.hdr", graph::ImageDesc{colourFormat, extent});
    std::uint32_t const place = static_cast<std::uint32_t>(i);
    graph.addPass("rings.draw", graph::PassKind::Raster, [&](graph::PassBuilder &builder) {
      builder.sampled(input);
      builder.sampled(depth);
      builder.colorOutput(output, graph::AttachmentOp::dontCare());
      return graph::RecordFunction([this, constants = systems[i], pipeline, place, input, depth](graph::PassContext &context) {
        RingPush push;
        push.scene = context.textureOf(input);
        push.depth = context.textureOf(depth);
        drawRings(context, pipeline, constants, place, push);
      });
    });
    shown = output;
  }
  return shown;
}

void RingPass::drawRings(graph::PassContext &context, vk::Pipeline pipeline, RingConstants const &constants, std::uint32_t place, RingPush push) {
  rhi::Frame const &frame = context.frame();
  ENGINE_CHECK(frame.slot < frameBuffers_.size(), "a frame slot past the ring pass's buffers");
  if (frame.slot >= frameBuffers_.size()) {
    return;
  }
  rhi::Buffer &buffer = frameBuffers_[frame.slot];
  std::memcpy(static_cast<std::byte *>(buffer.mapped()) + place * sizeof(constants), &constants, sizeof(constants));
  buffer.flush();
  push.constants = buffer.address() + place * sizeof(constants);

  vk::raii::CommandBuffer &commands = context.commands();
  bindless_.bind(commands);
  commands.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
  commands.pushConstants<RingPush>(bindless_.pipelineLayout(), rhi::BindlessSet::stages, 0, push);
  commands.draw(3, 1, 0, 0);
}

} // namespace rings
