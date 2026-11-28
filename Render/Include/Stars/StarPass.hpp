#pragma once

#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

#include "Graph/Graph.hpp"
#include "RHI/Bindless.hpp"
#include "RHI/Device.hpp"
#include "RHI/Pipelines.hpp"
#include "RHI/Resources.hpp"
#include "Stars/Catalogue.hpp"
#include "Stars/StarTypes.hpp"

/**
 * @file
 * The star pass (Docs/adr/021-stars-and-the-night-sky.md, section C): one raster pass added to the render graph **between the scene pass and the atmosphere composite**, which draws
 * every star of the catalogue's prefix as a quad of a few pixels with a Gaussian point-spread function and **adds** it to the scene's HDR image where nothing was drawn (a read-only
 * depth test: a star is at depth 0, the cleared depth, and a surface is above it). The atmosphere composite then attenuates what it reads, so a star has its extinction for free.
 *
 * The pass owns the stars' buffer (the catalogue in the GPU's form, in memory the CPU wrote once before any frame read it; a new catalogue is a new buffer, and the old one retires
 * itself when the frames that may read it have completed) and a buffer of constants for each frame slot.
 */
namespace stars {

namespace graph = rhi::graph;

struct StarStats {
  /** False when the pipeline was not built yet: no pass was added. */
  bool pipelineReady = false;
  /** The stars drawn this frame (the prefix that the limit allows, capped to what the buffer holds). */
  std::uint32_t drawn = 0;
  /** How many catalogues the pass has made buffers for. */
  std::uint32_t catalogues = 0;
};

class StarPass {
public:
  struct Options {
    /** The virtual path of `stars.slang`. */
    std::string shader = "shaders/stars.slang";
  };

  /** @param framesInFlight The `FrameLoop`'s: a buffer of constants for each slot. The reason for a failure is a sentence. */
  static std::expected<std::unique_ptr<StarPass>, std::string> create(rhi::Device &device, rhi::BindlessSet &bindless, rhi::PipelineLibrary &pipelines, std::uint32_t framesInFlight,
                                                                      Options const &options);
  StarPass(StarPass const &) = delete;
  StarPass &operator=(StarPass const &) = delete;

  /**
   * @brief Take a new catalogue: the stars go into a buffer of their own, and the one before it is let go (it retires itself). False, with the reason on the log, when the buffer
   * cannot be made; the old stars stay. An empty catalogue leaves no stars to draw.
   */
  bool setCatalogue(Catalogue const &catalogue);

  /** @brief How many stars the buffer holds, and how many of them are as bright as `limit` or brighter (the catalogue is in order, so it is a prefix). */
  std::uint32_t starCount() const noexcept { return count_; }
  std::uint32_t countBrighterThan(float limit) const noexcept;

  /**
   * @brief Add the pass to `graph`: the first `count` stars (at most what the buffer holds) added into `sceneHdr` where `sceneDepth` is still the cleared 0. Nothing is added when
   * there are no stars to draw or the pipeline is not built yet (asking for it is what starts the build). `constants` must outlive `Executor::run`, which is when the pass records.
   */
  void addStars(graph::Graph &graph, graph::ImageId sceneHdr, graph::ImageId sceneDepth, StarConstants const &constants, std::uint32_t count, StarStats *stats = nullptr);

  /** @brief The description of the pipeline: additive blending into an image of `colourFormat`, tested against the scene's depth with `GreaterOrEqual` and not written. */
  rhi::GraphicsPipelineDesc pipelineDesc() const;

private:
  StarPass(rhi::Device &device, rhi::BindlessSet &bindless, rhi::PipelineLibrary &pipelines, Options options)
      : device_(device), bindless_(bindless), pipelines_(pipelines), options_(std::move(options)) {}

  rhi::Device &device_;
  rhi::BindlessSet &bindless_;
  rhi::PipelineLibrary &pipelines_;
  Options options_;
  std::vector<rhi::Buffer> frameBuffers_;
  rhi::Buffer starBuffer_;
  /** The magnitudes of the buffer's stars in its order, for the prefix. */
  std::vector<float> magnitudes_;
  std::uint32_t count_ = 0;
  std::uint32_t catalogues_ = 0;
};

} // namespace stars
