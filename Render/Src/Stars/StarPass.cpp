#include "Stars/StarPass.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "Assert/Assert.hpp"
#include "Graph/Execute.hpp"
#include "Logging/Log.hpp"

namespace stars {

namespace {

logging::Channel const starChannel{"render.stars"};

/** Where the points of a slot's buffer begin: after the constants, on a boundary of 16 bytes (`GpuStar`'s). */
constexpr vk::DeviceSize pointsOffset = sizeof(StarConstants);
static_assert(pointsOffset % 16 == 0);

} // namespace

std::expected<std::unique_ptr<StarPass>, std::string> StarPass::create(rhi::Device &device, rhi::BindlessSet &bindless, rhi::PipelineLibrary &pipelines, std::uint32_t framesInFlight,
                                                                       Options const &options) {
  if (framesInFlight == 0) {
    return std::unexpected("the star pass needs at least one frame in flight");
  }
  std::unique_ptr<StarPass> pass(new StarPass(device, bindless, pipelines, options));
  for (std::uint32_t slot = 0; slot < framesInFlight; ++slot) {
    auto buffer = rhi::Buffer::create(device, rhi::BufferInfo{.size = sizeof(StarConstants),
                                                              .usage = vk::BufferUsageFlagBits::eShaderDeviceAddress | vk::BufferUsageFlagBits::eStorageBuffer,
                                                              .use = rhi::MemoryUse::Upload});
    if (!buffer) {
      return std::unexpected("cannot make the frame's star constants buffer: " + buffer.error());
    }
    pass->frameBuffers_.push_back(std::move(*buffer));
    auto points = rhi::Buffer::create(device, rhi::BufferInfo{.size = pointsOffset + maxPoints * sizeof(GpuStar),
                                                              .usage = vk::BufferUsageFlagBits::eShaderDeviceAddress | vk::BufferUsageFlagBits::eStorageBuffer,
                                                              .use = rhi::MemoryUse::Upload});
    if (!points) {
      return std::unexpected("cannot make the frame's points buffer: " + points.error());
    }
    pass->pointBuffers_.push_back(std::move(*points));
    pass->pointFrames_.push_back(0);
  }
  return pass;
}

bool StarPass::setCatalogue(Catalogue const &catalogue) {
  std::vector<GpuStar> const gpu = makeGpuStars(catalogue);
  rhi::Buffer next;
  if (!gpu.empty()) {
    // The CPU writes this memory once, here, before any frame can read it, and never again: a new catalogue is a new buffer.
    auto made = rhi::Buffer::create(device_, rhi::BufferInfo{.size = gpu.size() * sizeof(GpuStar),
                                                             .usage = vk::BufferUsageFlagBits::eShaderDeviceAddress | vk::BufferUsageFlagBits::eStorageBuffer,
                                                             .use = rhi::MemoryUse::Upload});
    if (!made) {
      logging::error(starChannel, "cannot make the buffer of {} stars: {}", gpu.size(), made.error());
      return false;
    }
    next = std::move(*made);
    std::memcpy(next.mapped(), gpu.data(), gpu.size() * sizeof(GpuStar));
    next.flush();
  }
  starBuffer_ = std::move(next);
  magnitudes_.clear();
  magnitudes_.reserve(catalogue.stars.size());
  for (Star const &star : catalogue.stars) {
    magnitudes_.push_back(star.magnitude);
  }
  count_ = static_cast<std::uint32_t>(gpu.size());
  ++catalogues_;
  return true;
}

std::uint32_t StarPass::countBrighterThan(float limit) const noexcept {
  if (std::isnan(limit)) {
    return 0;
  }
  auto const end = std::upper_bound(magnitudes_.begin(), magnitudes_.end(), limit);
  return static_cast<std::uint32_t>(end - magnitudes_.begin());
}

rhi::GraphicsPipelineDesc StarPass::pipelineDesc() const {
  rhi::GraphicsPipelineDesc desc;
  desc.shader = options_.shader;
  desc.vertexEntry = "starVertex";
  desc.fragmentEntry = "starFragment";
  desc.colorFormat = colourFormat;
  desc.depthFormat = scene::depthFormat;
  // Reverse-Z: the sky is the cleared depth, 0, and a star is at 0 (infinity), so it passes where nothing was drawn and fails where a surface is.
  desc.depthCompare = vk::CompareOp::eGreaterOrEqual;
  desc.depthWrite = false;
  desc.cull = vk::CullModeFlagBits::eNone;
  desc.additive = true;
  return desc;
}

void StarPass::addStars(graph::Graph &graph, graph::ImageId sceneHdr, graph::ImageId sceneDepth, StarConstants const &constants, std::uint32_t count, StarStats *stats) {
  // Asking for the pipeline is what starts its build.
  vk::Pipeline const pipeline = pipelines_.get(pipelineDesc());
  std::uint32_t const drawn = std::min(count, count_);
  if (stats != nullptr) {
    stats->pipelineReady = pipeline != vk::Pipeline{};
    stats->drawn = 0;
    stats->catalogues = catalogues_;
  }
  if (pipeline == vk::Pipeline{} || drawn == 0) {
    return;
  }
  if (stats != nullptr) {
    stats->drawn = drawn;
  }
  graph.addPass("stars.draw", graph::PassKind::Raster, [&](graph::PassBuilder &builder) {
    builder.colorOutput(sceneHdr, graph::AttachmentOp::keep());
    builder.depthTest(sceneDepth);
    return graph::RecordFunction([this, &constants, pipeline, drawn](graph::PassContext &context) {
      rhi::Frame const &frame = context.frame();
      ENGINE_CHECK(frame.slot < frameBuffers_.size(), "a frame slot past the star pass's buffers");
      if (frame.slot >= frameBuffers_.size()) {
        return;
      }
      rhi::Buffer &buffer = frameBuffers_[frame.slot];
      std::memcpy(buffer.mapped(), &constants, sizeof(constants));
      buffer.flush();
      StarPush push;
      push.constants = buffer.address();
      push.stars = starBuffer_.address();

      vk::raii::CommandBuffer &commands = context.commands();
      bindless_.bind(commands);
      commands.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
      commands.pushConstants<StarPush>(bindless_.pipelineLayout(), rhi::BindlessSet::stages, 0, push);
      // Two triangles for each star.
      commands.draw(6, drawn, 0, 0);
    });
  });
}

void StarPass::addPoints(graph::Graph &graph, graph::ImageId sceneHdr, graph::ImageId sceneDepth, StarConstants const &constants, std::span<GpuStar const> points, StarStats *stats) {
  vk::Pipeline const pipeline = pipelines_.get(pipelineDesc());
  std::size_t const given = points.size();
  std::uint32_t const drawn = static_cast<std::uint32_t>(std::min<std::size_t>(given, maxPoints));
  if (stats != nullptr) {
    stats->pipelineReady = pipeline != vk::Pipeline{};
    stats->drawn = 0;
    stats->catalogues = catalogues_;
  }
  if (given > maxPoints && !saidTooManyPoints_) {
    saidTooManyPoints_ = true;
    logging::warning(starChannel, "{} points were asked for and {} are drawn", given, maxPoints);
  }
  if (pipeline == vk::Pipeline{} || drawn == 0) {
    return;
  }
  if (stats != nullptr) {
    stats->drawn = drawn;
  }
  graph.addPass("stars.points", graph::PassKind::Raster, [&](graph::PassBuilder &builder) {
    builder.colorOutput(sceneHdr, graph::AttachmentOp::keep());
    builder.depthTest(sceneDepth);
    return graph::RecordFunction([this, constants, kept = std::vector<GpuStar>(points.begin(), points.begin() + drawn), pipeline](graph::PassContext &context) {
      rhi::Frame const &frame = context.frame();
      ENGINE_CHECK(frame.slot < pointBuffers_.size(), "a frame slot past the star pass's buffers");
      if (frame.slot >= pointBuffers_.size()) {
        return;
      }
      bool const first = pointFrames_[frame.slot] != frame.number;
      ENGINE_CHECK(first, "the star pass draws one list of points a frame: the slot's buffer holds one");
      if (!first) {
        return;
      }
      pointFrames_[frame.slot] = frame.number;
      rhi::Buffer &buffer = pointBuffers_[frame.slot];
      auto *const mapped = static_cast<std::byte *>(buffer.mapped());
      std::memcpy(mapped, &constants, sizeof(constants));
      std::memcpy(mapped + pointsOffset, kept.data(), kept.size() * sizeof(GpuStar));
      buffer.flush();
      StarPush push;
      push.constants = buffer.address();
      push.stars = buffer.address() + pointsOffset;

      vk::raii::CommandBuffer &commands = context.commands();
      bindless_.bind(commands);
      commands.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
      commands.pushConstants<StarPush>(bindless_.pipelineLayout(), rhi::BindlessSet::stages, 0, push);
      commands.draw(6, static_cast<std::uint32_t>(kept.size()), 0, 0);
    });
  });
}

} // namespace stars
