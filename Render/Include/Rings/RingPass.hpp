#pragma once

#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

#include "Graph/Graph.hpp"
#include "RHI/Bindless.hpp"
#include "RHI/Device.hpp"
#include "RHI/Pipelines.hpp"
#include "RHI/Resources.hpp"
#include "Rings/RingTypes.hpp"

/**
 * @file
 * The rings' passes (Docs/adr/027-rings.md, section C), added to the render graph after the scene's and the stars' and before the air's: for each ringed body **one full-screen raster pass**
 * that reads the HDR image and the depth and writes a new HDR image, `ring light + what comes through of what was there`, with the body's shadow on the rings and the rings' shadow on the
 * surface the pixel shows. No blend state, like the atmosphere's composite (ADR 020).
 */
namespace rings {

namespace graph = rhi::graph;

struct RingStats {
  /** False when the pipeline was not built yet: no pass was added and the image went on unchanged. */
  bool pipelineReady = false;
  /** The passes added: one for each ringed body, at most `maxSystems`. */
  std::uint32_t drawn = 0;
};

class RingPass {
public:
  struct Options {
    /** The virtual path of `rings.slang`. */
    std::string shader = "shaders/rings.slang";
  };

  /** @param framesInFlight The `FrameLoop`'s: a buffer of constants for each slot. The reason for a failure is a sentence. */
  static std::expected<std::unique_ptr<RingPass>, std::string> create(rhi::Device &device, rhi::BindlessSet &bindless, rhi::PipelineLibrary &pipelines, std::uint32_t framesInFlight,
                                                                      Options const &options);
  RingPass(RingPass const &) = delete;
  RingPass &operator=(RingPass const &) = delete;

  /**
   * @brief Add a pass for each of `systems`, in order (**the farthest first**, so that a nearer body's rings are over a farther one's), and return the image the next pass should read:
   * `hdr` with the rings. The systems past `maxSystems` are left out. With none, or while the pipeline is not built (it is made on a job; asking is what starts it), nothing is added and
   * `hdr` is returned. The constants are copied; `stats` must outlive this call only. **Once for each frame**: the passes of two calls would share the slot's buffer.
   */
  graph::ImageId addRings(graph::Graph &graph, graph::ImageId hdr, graph::ImageId depth, vk::Extent2D extent, std::span<RingConstants const> systems, RingStats *stats = nullptr);

  /** @brief The description of the pipeline (a full-screen triangle into an image of `colourFormat`). */
  rhi::GraphicsPipelineDesc ringDesc() const;

private:
  RingPass(rhi::BindlessSet &bindless, rhi::PipelineLibrary &pipelines, Options options) : bindless_(bindless), pipelines_(pipelines), options_(std::move(options)) {}

  /** Writes `constants` to their place in the slot's buffer and draws the full-screen triangle. */
  void drawRings(graph::PassContext &context, vk::Pipeline pipeline, RingConstants const &constants, std::uint32_t place, RingPush push);

  rhi::BindlessSet &bindless_;
  rhi::PipelineLibrary &pipelines_;
  Options options_;
  std::vector<rhi::Buffer> frameBuffers_;
};

} // namespace rings
