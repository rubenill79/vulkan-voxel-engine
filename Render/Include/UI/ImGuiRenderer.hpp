#pragma once

#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <imgui.h>
#include <vulkan/vulkan_raii.hpp>

#include "Graph/Execute.hpp"
#include "Graph/Graph.hpp"
#include "RHI/Bindless.hpp"
#include "RHI/Device.hpp"
#include "RHI/Pipelines.hpp"
#include "RHI/Resources.hpp"
#include "RHI/Upload.hpp"

/**
 * @file
 * Dear ImGui drawn by the engine's own renderer (Docs/adr/012-input-ui-and-gpu-timing.md, section D): the draw data of a frame becomes one
 * raster pass of the render graph that blends onto the backbuffer last of all, display-space and never tone-mapped. The stock Vulkan backend
 * is not used: it waits for the queue to go idle every time a glyph is added to the atlas.
 *
 * **Vertices and indices** are copied each frame into the frame slot's own persistently mapped buffer and **pulled by address**; one draw
 * call for each `ImDrawCmd`, with the scissor of its clip rectangle. **Textures** are the engine's bindless slots: `ImTextureID` is a slot's
 * index, the atlas and every other texture ImGui asks for are made through the `Uploader` (so they come under its per-frame budget, VMA, the
 * `gpu.heapN` categories and the retirement list), and **any engine texture can be drawn in a window by passing its slot**.
 */
namespace ui {

/** @brief The push constants of a draw command; `Render/Resources/shaders/ui.slang` has the twin. */
struct UiPush {
  std::uint64_t vertices = 0;
  float scale[2]{};
  float translate[2]{};
  std::uint32_t texture = 0;
  std::uint32_t sampler = 0;
  /** Bit 0: the target is an sRGB format, so the shader decodes its colours (the hardware encodes them again). */
  std::uint32_t flags = 0;
};
static_assert(sizeof(UiPush) == 40, "the push constants of ui.slang are 40 bytes");

inline constexpr std::uint32_t pushFlagDecodeSrgb = 1;

/** @brief A scissor rectangle in framebuffer pixels; `empty` when nothing of the command is inside the framebuffer. */
struct Scissor {
  std::int32_t x = 0;
  std::int32_t y = 0;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  bool empty = true;
};

/**
 * @brief The scissor of a draw command: its clip rectangle (in ImGui's coordinates) moved to the display's origin, scaled to the framebuffer
 * and clamped to it. Pure.
 */
Scissor scissorOf(ImVec4 clip, ImVec2 displayPos, ImVec2 framebufferScale, std::uint32_t framebufferWidth, std::uint32_t framebufferHeight) noexcept;

/** @brief The scale and translation that take ImGui's pixel coordinates (origin at the display's top left, y down) to Vulkan's clip space. Pure. */
void clipTransform(ImVec2 displayPos, ImVec2 displaySize, float scale[2], float translate[2]) noexcept;

/** @brief Whether the hardware encodes what a shader writes to this format (an 8-bit sRGB format). Pure. */
bool isSrgbFormat(vk::Format format) noexcept;

/** @brief What the last pass drew, for the debug windows and the tests. */
struct UiStats {
  /** False when the pipeline was not built yet: nothing was drawn. */
  bool pipelineReady = false;
  std::uint32_t commands = 0;
  /** Commands left out because their texture was still being uploaded, and because their clip rectangle was empty. */
  std::uint32_t notReady = 0;
  std::uint32_t clipped = 0;
  std::uint32_t vertices = 0;
  std::uint32_t indices = 0;
  std::uint64_t bufferBytes = 0;
};

struct RendererStats {
  /** Textures ImGui asked for that this renderer holds, and how many are on the GPU yet. */
  std::uint32_t textures = 0;
  std::uint32_t texturesReady = 0;
  /** Uploads started (the atlas's first and each update). */
  std::uint64_t uploads = 0;
  /** Requests that could not be honoured now (no slot, a full staging ring) and will be asked again by ImGui. */
  std::uint64_t deferred = 0;
};

class ImGuiRenderer {
public:
  struct Options {
    /** The virtual path of `ui.slang`. */
    std::string shader = "shaders/ui.slang";
  };

  /**
   * @brief Make the renderer for the current ImGui context, which must exist (it gets `ImGuiBackendFlags_RendererHasTextures` and
   * `RendererHasVtxOffset`) and must outlive the renderer. Destroy it before the bindless set, the uploader and the pipeline library.
   */
  static std::expected<std::unique_ptr<ImGuiRenderer>, std::string> create(rhi::Device &device, rhi::BindlessSet &bindless, rhi::PipelineLibrary &pipelines,
                                                                           rhi::Uploader &uploader, std::uint32_t framesInFlight, Options const &options);

  /** @brief Gives every texture back (their slots and images go through the retirement list) and tells ImGui they are gone. */
  ~ImGuiRenderer();
  ImGuiRenderer(ImGuiRenderer const &) = delete;
  ImGuiRenderer &operator=(ImGuiRenderer const &) = delete;

  /**
   * @brief Honour the texture requests of this frame's draw data: create, update and destroy. Call it once a frame after `ImGui::Render()`
   * and before the frame's graph is run. A request that cannot be honoured now stays a request and is asked again next frame.
   */
  void updateTextures(ImDrawData &drawData);

  /**
   * @brief Add the UI pass to `graph`: a raster pass that blends the draw data onto `target` (an image of `format`, which it keeps). A frame
   * with no UI adds no pass. `drawData` (and `stats`, when not null) must outlive `Executor::run`.
   */
  void addUi(rhi::graph::Graph &graph, rhi::graph::ImageId target, vk::Format format, ImDrawData *drawData, UiStats *stats = nullptr);

  /** @brief The description of the UI pipeline for a target of this format. */
  rhi::GraphicsPipelineDesc pipelineDesc(vk::Format target) const;

  RendererStats stats() const;

private:
  struct Texture;
  struct FrameBuffer {
    rhi::Buffer buffer;
  };

  ImGuiRenderer(rhi::Device &device, rhi::BindlessSet &bindless, rhi::PipelineLibrary &pipelines, rhi::Uploader &uploader, Options options)
      : device_(device), bindless_(bindless), pipelines_(pipelines), uploader_(uploader), options_(std::move(options)) {}

  void createTexture(ImTextureData &data);
  void updateTexture(ImTextureData &data);
  void destroyTexture(ImTextureData &data);
  /** Queue the upload of the whole texture into a new image; false when it could not be queued now. */
  bool startUpload(ImTextureData &data, std::shared_ptr<Texture> const &texture);
  void draw(rhi::graph::PassContext &context, ImDrawData const &drawData, vk::Format format, UiStats *stats);

  rhi::Device &device_;
  rhi::BindlessSet &bindless_;
  rhi::PipelineLibrary &pipelines_;
  rhi::Uploader &uploader_;
  Options options_;
  std::vector<FrameBuffer> frames_;
  /** The textures ImGui asked for, by their bindless slot (the `ImTextureID`). Completions of the uploader hold them weakly. */
  std::unordered_map<std::uint32_t, std::shared_ptr<Texture>> textures_;
  std::uint64_t uploads_ = 0;
  std::uint64_t deferred_ = 0;
};

} // namespace ui
