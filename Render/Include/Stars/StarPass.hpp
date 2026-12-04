#pragma once

#include <cstdint>
#include <expected>
#include <memory>
#include <span>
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
 *
 * **Points that move** (Docs/adr/024-bodies-as-points-of-light.md, section D: the bodies too small for a sphere) are drawn the same way by `addPoints`, from a buffer of their own
 * for each frame slot that holds the frame's constants and the points, written when the pass records.
 */
namespace stars {

namespace graph = rhi::graph;

/** @brief The most points `addPoints` draws in a frame; the rest are left out and said so once on the log. */
inline constexpr std::uint32_t maxPoints = 1024;

/** @brief The most radiance a fragment of a star or a point adds, so that the half float of the HDR image holds it (`stars.slang`, as the atmosphere clamps the sun's disk). */
inline constexpr float maxStarRadiance = 60000.0f;

struct StarStats {
  /** False when the pipeline was not built yet: no pass was added. */
  bool pipelineReady = false;
  /** The stars drawn this frame (the prefix that the limit allows, capped to what the buffer holds), or the points `addPoints` drew. */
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

  /**
   * @brief The same for points given anew each frame: at most `maxPoints` of them, added into `sceneHdr` where `sceneDepth` is still the cleared 0, drawn with `constants`
   * (`makeStarConstants`; a caller whose points hide behind a planet by its own reckoning gives no planet, so that the shader hides none). The constants and the points are copied
   * when the pass is added, so neither has to live longer than this call. Nothing is added when there are no points or the pipeline is not built yet (`stats` as for the stars).
   * **Once for each frame**: the frame slot's buffer holds one list, so a second call in a frame is refused by a check and draws nothing.
   */
  void addPoints(graph::Graph &graph, graph::ImageId sceneHdr, graph::ImageId sceneDepth, StarConstants const &constants, std::span<GpuStar const> points, StarStats *stats = nullptr);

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
  /** For each frame slot: the constants of `addPoints` and after them room for `maxPoints` points. */
  std::vector<rhi::Buffer> pointBuffers_;
  /** The frame each slot's points buffer was last written for (frames are numbered from 1). */
  std::vector<std::uint64_t> pointFrames_;
  bool saidTooManyPoints_ = false;
  rhi::Buffer starBuffer_;
  /** The magnitudes of the buffer's stars in its order, for the prefix. */
  std::vector<float> magnitudes_;
  std::uint32_t count_ = 0;
  std::uint32_t catalogues_ = 0;
};

} // namespace stars
