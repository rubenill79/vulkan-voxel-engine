#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

#include "Graph/Graph.hpp"
#include "RHI/Bindless.hpp"
#include "RHI/Device.hpp"
#include "RHI/Frames.hpp"
#include "RHI/Pipelines.hpp"
#include "RHI/Resources.hpp"
#include "Scene/SceneTypes.hpp"

/**
 * @file
 * The first two passes (Docs/adr/010-drawing-a-scene.md, section F): the scene into an HDR colour image with a reverse-Z depth image, and
 * a full-screen triangle that tone-maps the HDR image into a destination. They are passes of a render graph (Docs/adr/011-render-graph.md):
 * `addScene` and `addPresent` declare what each reads and writes, and the graph makes the images, the barriers and the begin and end of
 * the rendering; what a pass records is the draws.
 */
namespace scene {

namespace graph = rhi::graph;

inline constexpr vk::Format hdrFormat = vk::Format::eR16G16B16A16Sfloat;
inline constexpr vk::Format depthFormat = vk::Format::eD32Sfloat;

struct SceneStats {
  /** Draws recorded. */
  std::uint32_t drawn = 0;
  /** Draws left out because the frame's buffer holds `maxDraws` of them. */
  std::uint32_t overflow = 0;
  /** False when the pipeline was not built yet: nothing was drawn and the image holds the clear colour. */
  bool pipelineReady = false;
};

/** @brief What the present pass does with the HDR image on its way to the destination. */
struct PresentOptions {
  float exposure = 1.0f;
  /** For a destination that is not an sRGB format (the hardware encodes those). */
  bool encodeSrgb = true;
  /** What the destination is cleared to before the full-screen triangle, so that a pixel the pass did not write (a pipeline not built yet) is a known colour. */
  std::array<float, 4> clear{0.0f, 0.0f, 0.0f, 1.0f};
};

class ScenePass {
public:
  struct Options {
    /** The most draws a frame can hold (a buffer of `maxDraws * 128` bytes for each frame in flight). */
    std::uint32_t maxDraws = 16384;
    /** The virtual path of `scene.slang`. */
    std::string shader = "shaders/scene.slang";
    std::array<float, 4> clearColor{0.0f, 0.0f, 0.0f, 1.0f};
  };

  /** @param framesInFlight The `FrameLoop`'s: a buffer of constants and draws for each slot. The reason for a failure is a sentence. */
  static std::expected<std::unique_ptr<ScenePass>, std::string> create(rhi::Device &device, rhi::BindlessSet &bindless, rhi::PipelineLibrary &pipelines,
                                                                       std::uint32_t framesInFlight, Options const &options);

  /**
   * @brief Add the scene pass to `graph` (ADR 011): a raster pass that clears a new HDR image and a new reverse-Z depth image, draws `list`
   * in the order of its calls, and reads the mesh pool `meshes` (the vertices by address, the indices as an index buffer). Returns the HDR
   * image, for the passes that read it.
   *
   * The pass writes the constants and the draws to the frame slot's buffer when it records. **`constants`, `list` and `stats` must outlive
   * `Executor::run`**, which is when the function the pass returns runs; `stats`, when not null, is written then. `depth`, when not null, is set to the depth image (reverse-Z,
   * cleared to 0, so a pixel that holds 0 was never drawn: ADR 020 reads it for the air in front of a surface and for the sky).
   */
  graph::ImageId addScene(graph::Graph &graph, graph::MemoryId meshes, vk::Extent2D extent, FrameConstants const &constants, SceneList const &list,
                          SceneStats *stats = nullptr, graph::ImageId *depth = nullptr);

  /**
   * @brief Add the present pass: a full-screen triangle that tone-maps `hdr` into `destination` (an image of `destinationFormat`),
   * which it clears first. `drawn`, when not null, is set to whether the pipeline was ready (when it was not, the destination holds the clear
   * colour); it must outlive `Executor::run`.
   */
  void addPresent(graph::Graph &graph, graph::ImageId hdr, graph::ImageId destination, vk::Format destinationFormat, PresentOptions const &options = {},
                  bool *drawn = nullptr);

  /** @brief The description of the scene pipeline and of the present pipeline for a target of this format. */
  rhi::GraphicsPipelineDesc sceneDesc() const;
  rhi::GraphicsPipelineDesc presentDesc(vk::Format destination) const;

private:
  SceneStats drawScene(graph::PassContext &context, FrameConstants const &constants, SceneList const &list);
  bool drawPresent(graph::PassContext &context, graph::ImageId hdr, vk::Format destination, PresentOptions const &options);

  ScenePass(rhi::BindlessSet &bindless, rhi::PipelineLibrary &pipelines, Options options) : bindless_(bindless), pipelines_(pipelines), options_(std::move(options)) {}

  rhi::BindlessSet &bindless_;
  rhi::PipelineLibrary &pipelines_;
  Options options_;
  std::vector<rhi::Buffer> frameBuffers_;
  vk::DeviceSize drawsOffset_ = 0;
};

} // namespace scene
