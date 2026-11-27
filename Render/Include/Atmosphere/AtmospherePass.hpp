#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

#include "Atmosphere/AtmosphereTypes.hpp"
#include "Graph/Graph.hpp"
#include "RHI/Bindless.hpp"
#include "RHI/Device.hpp"
#include "RHI/Pipelines.hpp"
#include "RHI/Resources.hpp"

/**
 * @file
 * The atmosphere's passes (Docs/adr/020-the-atmosphere.md, section D), added to the render graph between the scene pass and the present pass: **three full-screen raster passes**
 * (the library has no compute pipeline: ADR 009), the transmittance table, the multiple-scattering table that reads it, and the composite that reads both with the scene's colour
 * and depth and writes a new HDR image: `scene * transmittance + light scattered into the ray`. **The tables are kept between frames**: they are functions of the description alone
 * (the camera and the sun are the axes they are looked up by), so the pass owns two images and a bindless slot for each, writes them in the first frame and again only when the
 * description's numbers change, and a frame in between adds the composite alone (ADR 020: 0.5 ms of the pass's cost, at any resolution, is the tables').
 */
namespace atmosphere {

namespace graph = rhi::graph;

inline constexpr vk::Extent2D transmittanceExtent{transmittanceWidth, transmittanceHeight};
inline constexpr vk::Extent2D multiScatterExtent{multiScatterSize, multiScatterSize};

struct AtmosphereStats {
  /** False when one of the three pipelines was not built yet: no pass was added and the scene's image went on to the present pass unchanged. */
  bool pipelinesReady = false;
  /** How many times the two tables have been made (the first frame, and each change of the description's numbers). */
  std::uint32_t tablesMade = 0;
  /** Whether this frame's graph has the passes that write the tables. */
  bool tablesInFrame = false;
};

class AtmospherePass {
public:
  struct Options {
    /** The virtual path of `atmosphere.slang`. */
    std::string shader = "shaders/atmosphere.slang";
  };

  /** @param framesInFlight The `FrameLoop`'s: a buffer of constants for each slot. The reason for a failure is a sentence. */
  static std::expected<std::unique_ptr<AtmospherePass>, std::string> create(rhi::Device &device, rhi::BindlessSet &bindless, rhi::PipelineLibrary &pipelines,
                                                                            std::uint32_t framesInFlight, Options const &options);
  /** Lets the tables' slots go (the images retire themselves). */
  ~AtmospherePass();
  AtmospherePass(AtmospherePass const &) = delete;
  AtmospherePass &operator=(AtmospherePass const &) = delete;

  /**
   * @brief Add the passes to `graph` and return the image the present pass should read: a new HDR image holding `sceneHdr` seen through the air. When a pipeline is not
   * built yet (they are made on jobs; asking is what starts them) nothing is added and `sceneHdr` is returned, so a frame is never black for want of a shader.
   * `constants` and `stats` must outlive `Executor::run`, which is when the passes record.
   */
  graph::ImageId addAtmosphere(graph::Graph &graph, graph::ImageId sceneHdr, graph::ImageId sceneDepth, vk::Extent2D extent, AtmosphereConstants const &constants,
                               AtmosphereStats *stats = nullptr);

  /** @brief The descriptions of the three pipelines (all draw a full-screen triangle into an image of `colourFormat`). */
  rhi::GraphicsPipelineDesc transmittanceDesc() const;
  rhi::GraphicsPipelineDesc multiScatterDesc() const;
  rhi::GraphicsPipelineDesc compositeDesc() const;

private:
  /** What the tables are functions of: the coefficients, the shape of the shell and the ground's albedo; not the camera's height, the sun or the view. Compared bit for bit. */
  using TableInputs = std::array<glm::vec4, 7>;
  /** The two tables and where a shader finds them. */
  struct Tables {
    rhi::Image transmittance;
    rhi::Image multiScatter;
    rhi::Slot transmittanceSlot;
    rhi::Slot multiScatterSlot;
    TableInputs inputs{};
    /** Set by the record function of the last pass that writes them: a frame whose graph did not run leaves it false, and the next one adds the passes again. */
    bool written = false;
  };

  AtmospherePass(rhi::Device &device, rhi::BindlessSet &bindless, rhi::PipelineLibrary &pipelines, Options options)
      : device_(device), bindless_(bindless), pipelines_(pipelines), options_(std::move(options)) {}

  /** Make the tables again when there are none or `inputs` is not what they were made for. False when they cannot be made (a sentence is on the log). */
  bool ensureTables(TableInputs const &inputs);

  rhi::GraphicsPipelineDesc descriptionOf(char const *fragmentEntry) const;
  /** Writes the frame's constants to the slot's buffer and draws the full-screen triangle with `pipeline`; the pass reads what `push` names. */
  void drawFullscreen(graph::PassContext &context, vk::Pipeline pipeline, AtmosphereConstants const &constants, AtmospherePush push);

  rhi::Device &device_;
  rhi::BindlessSet &bindless_;
  rhi::PipelineLibrary &pipelines_;
  Options options_;
  std::vector<rhi::Buffer> frameBuffers_;
  std::unique_ptr<Tables> tables_;
  std::uint32_t tablesMade_ = 0;
};

} // namespace atmosphere
