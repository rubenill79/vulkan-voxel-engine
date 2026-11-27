#include "Atmosphere/AtmospherePass.hpp"

#include <cstring>

#include "Assert/Assert.hpp"
#include "Graph/Execute.hpp"
#include "Logging/Log.hpp"

namespace atmosphere {

namespace {

logging::Channel const airChannel{"render.atmosphere"};

constexpr vk::ImageUsageFlags tableUsage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled;

/** What the tables are made from, out of a frame's constants: the camera's height (`shape.z`) is not among them, the sun and the view never were. */
std::array<glm::vec4, 7> tableInputsOf(AtmosphereConstants const &constants) {
  glm::vec4 shape = constants.shape;
  shape.z = 0.0f;
  return {constants.rayleigh, constants.mieScattering, constants.mieAbsorption, constants.ozone, shape, constants.albedo, glm::vec4(0.0f)};
}

} // namespace

// ---- AtmospherePass ----

std::expected<std::unique_ptr<AtmospherePass>, std::string> AtmospherePass::create(rhi::Device &device, rhi::BindlessSet &bindless, rhi::PipelineLibrary &pipelines,
                                                                                   std::uint32_t framesInFlight, Options const &options) {
  if (framesInFlight == 0) {
    return std::unexpected("the atmosphere pass needs at least one frame in flight");
  }
  std::unique_ptr<AtmospherePass> pass(new AtmospherePass(device, bindless, pipelines, options));
  for (std::uint32_t slot = 0; slot < framesInFlight; ++slot) {
    auto buffer = rhi::Buffer::create(device, rhi::BufferInfo{.size = sizeof(AtmosphereConstants),
                                                              .usage = vk::BufferUsageFlagBits::eShaderDeviceAddress | vk::BufferUsageFlagBits::eStorageBuffer,
                                                              .use = rhi::MemoryUse::Upload});
    if (!buffer) {
      return std::unexpected("cannot make the frame's atmosphere constants buffer: " + buffer.error());
    }
    pass->frameBuffers_.push_back(std::move(*buffer));
  }
  return pass;
}

AtmospherePass::~AtmospherePass() {
  if (tables_ != nullptr) {
    bindless_.release(tables_->transmittanceSlot);
    bindless_.release(tables_->multiScatterSlot);
  }
}

bool AtmospherePass::ensureTables(TableInputs const &inputs) {
  if (tables_ != nullptr && tables_->inputs == inputs) {
    return true;
  }
  // New images and new slots: the frames still in flight go on reading the old ones, which retire themselves when they complete, and the old slots come back after them.
  auto transmittance = rhi::Image::create(device_, rhi::ImageInfo{.extent = transmittanceExtent, .format = colourFormat, .usage = tableUsage});
  auto multiScatter = rhi::Image::create(device_, rhi::ImageInfo{.extent = multiScatterExtent, .format = colourFormat, .usage = tableUsage});
  if (!transmittance || !multiScatter) {
    logging::error(airChannel, "cannot make the atmosphere's tables: {}", !transmittance ? transmittance.error() : multiScatter.error());
    return false;
  }
  std::optional<rhi::Slot> const transmittanceSlot = bindless_.acquire();
  std::optional<rhi::Slot> const multiScatterSlot = bindless_.acquire();
  if (!transmittanceSlot || !multiScatterSlot) {
    logging::error(airChannel, "cannot make the atmosphere's tables: the bindless set has no free slot");
    if (transmittanceSlot) {
      bindless_.release(*transmittanceSlot);
    }
    if (multiScatterSlot) {
      bindless_.release(*multiScatterSlot);
    }
    return false;
  }
  bindless_.write(*transmittanceSlot, transmittance->view());
  bindless_.write(*multiScatterSlot, multiScatter->view());
  if (tables_ != nullptr) {
    bindless_.release(tables_->transmittanceSlot);
    bindless_.release(tables_->multiScatterSlot);
  }
  auto made = std::make_unique<Tables>();
  made->transmittance = std::move(*transmittance);
  made->multiScatter = std::move(*multiScatter);
  made->transmittanceSlot = *transmittanceSlot;
  made->multiScatterSlot = *multiScatterSlot;
  made->inputs = inputs;
  tables_ = std::move(made);
  ++tablesMade_;
  return true;
}

rhi::GraphicsPipelineDesc AtmospherePass::descriptionOf(char const *fragmentEntry) const {
  rhi::GraphicsPipelineDesc desc;
  desc.shader = options_.shader;
  desc.vertexEntry = "atmosphereVertex";
  desc.fragmentEntry = fragmentEntry;
  desc.colorFormat = colourFormat;
  desc.cull = vk::CullModeFlagBits::eNone;
  return desc;
}

rhi::GraphicsPipelineDesc AtmospherePass::transmittanceDesc() const { return descriptionOf("transmittanceFragment"); }
rhi::GraphicsPipelineDesc AtmospherePass::multiScatterDesc() const { return descriptionOf("multiScatterFragment"); }
rhi::GraphicsPipelineDesc AtmospherePass::compositeDesc() const { return descriptionOf("compositeFragment"); }

graph::ImageId AtmospherePass::addAtmosphere(graph::Graph &graph, graph::ImageId sceneHdr, graph::ImageId sceneDepth, vk::Extent2D extent,
                                             AtmosphereConstants const &constants, AtmosphereStats *stats) {
  // Asking for a pipeline is what starts its build, so all three are asked for before any answer is used.
  vk::Pipeline const transmittancePipeline = pipelines_.get(transmittanceDesc());
  vk::Pipeline const multiScatterPipeline = pipelines_.get(multiScatterDesc());
  vk::Pipeline const compositePipeline = pipelines_.get(compositeDesc());
  bool const ready = transmittancePipeline != vk::Pipeline{} && multiScatterPipeline != vk::Pipeline{} && compositePipeline != vk::Pipeline{};
  if (stats != nullptr) {
    stats->pipelinesReady = ready;
  }
  if (!ready || !ensureTables(tableInputsOf(constants))) {
    return sceneHdr;
  }

  // The tables are the pass's own images, imported: a frame that finds them written adds the composite alone, and the frame that makes them (the first, or one after the
  // description changed) adds the two passes that write them, from no contents.
  Tables *const tables = tables_.get();
  bool const write = !tables->written;
  if (stats != nullptr) {
    stats->tablesMade = tablesMade_;
    stats->tablesInFrame = write;
  }
  auto const importTable = [&](char const *name, rhi::Image &image, vk::Extent2D size) {
    graph::ImageImport import;
    import.desc = graph::ImageDesc{colourFormat, size};
    import.image = image.handle();
    import.view = image.view();
    import.startsIn = write ? std::nullopt : std::optional<graph::Usage>(graph::Usage::SampledFragment);
    import.endsIn = graph::Usage::SampledFragment;
    import.usage = tableUsage;
    return graph.importImage(name, import);
  };
  graph::ImageId const transmittance = importTable("atmosphere.transmittance", tables->transmittance, transmittanceExtent);
  graph::ImageId const multiScatter = importTable("atmosphere.multiscatter", tables->multiScatter, multiScatterExtent);
  graph::ImageId const output = graph.createImage("atmosphere.hdr", graph::ImageDesc{colourFormat, extent});
  std::uint32_t const transmittanceTexture = tables->transmittanceSlot.index;
  std::uint32_t const multiScatterTexture = tables->multiScatterSlot.index;

  if (write) {
    graph.addPass("atmosphere.transmittance", graph::PassKind::Raster, [&](graph::PassBuilder &builder) {
      builder.colorOutput(transmittance, graph::AttachmentOp::dontCare());
      return graph::RecordFunction([this, &constants, transmittancePipeline](graph::PassContext &context) {
        drawFullscreen(context, transmittancePipeline, constants, AtmospherePush{});
      });
    });
    graph.addPass("atmosphere.multiscatter", graph::PassKind::Raster, [&](graph::PassBuilder &builder) {
      builder.sampled(transmittance);
      builder.colorOutput(multiScatter, graph::AttachmentOp::dontCare());
      return graph::RecordFunction([this, &constants, multiScatterPipeline, transmittanceTexture, tables](graph::PassContext &context) {
        AtmospherePush push;
        push.transmittance = transmittanceTexture;
        push.sampler = static_cast<std::uint32_t>(rhi::SamplerKind::LinearClamp);
        drawFullscreen(context, multiScatterPipeline, constants, push);
        tables->written = true;
      });
    });
  }
  graph.addPass("atmosphere.composite", graph::PassKind::Raster, [&](graph::PassBuilder &builder) {
    builder.sampled(sceneHdr);
    builder.sampled(sceneDepth);
    builder.sampled(transmittance);
    builder.sampled(multiScatter);
    builder.colorOutput(output, graph::AttachmentOp::dontCare());
    return graph::RecordFunction(
        [this, &constants, compositePipeline, sceneHdr, sceneDepth, transmittanceTexture, multiScatterTexture](graph::PassContext &context) {
          AtmospherePush push;
          push.transmittance = transmittanceTexture;
          push.multiScatter = multiScatterTexture;
          push.scene = context.textureOf(sceneHdr);
          push.depth = context.textureOf(sceneDepth);
          push.sampler = static_cast<std::uint32_t>(rhi::SamplerKind::LinearClamp);
          drawFullscreen(context, compositePipeline, constants, push);
        });
  });
  return output;
}

void AtmospherePass::drawFullscreen(graph::PassContext &context, vk::Pipeline pipeline, AtmosphereConstants const &constants, AtmospherePush push) {
  rhi::Frame const &frame = context.frame();
  ENGINE_CHECK(frame.slot < frameBuffers_.size(), "a frame slot past the atmosphere pass's buffers");
  if (frame.slot >= frameBuffers_.size()) {
    return;
  }
  // Every pass writes the same constants: the first to record makes them visible, and a pass that is culled costs nothing. The copy is 192 bytes.
  rhi::Buffer &buffer = frameBuffers_[frame.slot];
  std::memcpy(buffer.mapped(), &constants, sizeof(constants));
  buffer.flush();
  push.constants = buffer.address();

  vk::raii::CommandBuffer &commands = context.commands();
  bindless_.bind(commands);
  commands.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
  commands.pushConstants<AtmospherePush>(bindless_.pipelineLayout(), rhi::BindlessSet::stages, 0, push);
  commands.draw(3, 1, 0, 0);
}

} // namespace atmosphere
