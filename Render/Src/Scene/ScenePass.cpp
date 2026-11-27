#include "Scene/ScenePass.hpp"

#include <cstring>

#include "Assert/Assert.hpp"
#include "Graph/Execute.hpp"
#include "Logging/Log.hpp"

namespace scene {

namespace {

logging::Channel const sceneChannel{"render.scene"};

constexpr vk::DeviceSize alignUp(vk::DeviceSize value, vk::DeviceSize alignment) noexcept { return (value + alignment - 1) / alignment * alignment; }

} // namespace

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

graph::ImageId ScenePass::addScene(graph::Graph &graph, graph::MemoryId meshes, vk::Extent2D extent, FrameConstants const &constants,
                                   SceneList const &list, SceneStats *stats, graph::ImageId *depthOut) {
  graph::ImageId const hdr = graph.createImage("scene.hdr", graph::ImageDesc{hdrFormat, extent});
  graph::ImageId const depth = graph.createImage("scene.depth", graph::ImageDesc{depthFormat, extent});
  if (depthOut != nullptr) {
    *depthOut = depth;
  }
  graph.addPass("scene", graph::PassKind::Raster, [&](graph::PassBuilder &builder) {
    builder.colorOutput(hdr, graph::AttachmentOp::clearColor(options_.clearColor[0], options_.clearColor[1], options_.clearColor[2], options_.clearColor[3]));
    // Reverse-Z: the far plane is 0, so the depth is cleared to 0 and a nearer fragment is greater.
    builder.depthOutput(depth, graph::AttachmentOp::clearDepth(0.0f));
    builder.readMemory(meshes, graph::Usage::GeometryRead);
    return graph::RecordFunction([this, &constants, &list, stats](graph::PassContext &context) {
      SceneStats const made = drawScene(context, constants, list);
      if (stats != nullptr) {
        *stats = made;
      }
    });
  });
  return hdr;
}

void ScenePass::addPresent(graph::Graph &graph, graph::ImageId hdr, graph::ImageId destination, vk::Format destinationFormat,
                           PresentOptions const &options, bool *drawn) {
  graph.addPass("present", graph::PassKind::Raster, [&](graph::PassBuilder &builder) {
    builder.sampled(hdr);
    builder.colorOutput(destination, graph::AttachmentOp::clearColor(options.clear[0], options.clear[1], options.clear[2], options.clear[3]));
    return graph::RecordFunction([this, hdr, destinationFormat, options, drawn](graph::PassContext &context) {
      bool const done = drawPresent(context, hdr, destinationFormat, options);
      if (drawn != nullptr) {
        *drawn = done;
      }
    });
  });
}

SceneStats ScenePass::drawScene(graph::PassContext &context, FrameConstants const &constants, SceneList const &list) {
  rhi::Frame const &frame = context.frame();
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

  vk::raii::CommandBuffer &commands = context.commands();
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
  return stats;
}

bool ScenePass::drawPresent(graph::PassContext &context, graph::ImageId hdr, vk::Format destination, PresentOptions const &options) {
  vk::Pipeline const pipeline = pipelines_.get(presentDesc(destination));
  if (pipeline == vk::Pipeline{}) {
    return false;
  }
  vk::raii::CommandBuffer &commands = context.commands();
  bindless_.bind(commands);
  commands.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
  ScenePush const push{.texture = context.textureOf(hdr),
                       .sampler = static_cast<std::uint32_t>(rhi::SamplerKind::LinearClamp),
                       .exposure = options.exposure,
                       .flags = options.encodeSrgb ? 1u : 0u};
  commands.pushConstants<ScenePush>(bindless_.pipelineLayout(), rhi::BindlessSet::stages, 0, push);
  commands.draw(3, 1, 0, 0);
  return true;
}

} // namespace scene
