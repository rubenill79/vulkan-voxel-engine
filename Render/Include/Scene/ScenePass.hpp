#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

#include "RHI/Bindless.hpp"
#include "RHI/Device.hpp"
#include "RHI/Frames.hpp"
#include "RHI/Pipelines.hpp"
#include "RHI/Resources.hpp"
#include "Scene/SceneTypes.hpp"

/**
 * @file
 * The first two passes, by hand (Docs/adr/010-drawing-a-scene.md, section F): the scene into an HDR colour image with a reverse-Z depth
 * image, and a full-screen triangle that tone-maps the HDR image into whatever target the caller has begun rendering to. Plain functions
 * that record into a command buffer with the barriers in front of them: the render graph of a later record replaces the order they are
 * called in, not what they do.
 */
namespace scene {

inline constexpr vk::Format hdrFormat = vk::Format::eR16G16B16A16Sfloat;
inline constexpr vk::Format depthFormat = vk::Format::eD32Sfloat;

/** @brief The images the scene is drawn into. The HDR image is also shown to the present pass through a slot of the bindless set. */
class SceneTargets {
public:
  /** @brief The reason for a failure is a sentence (out of memory, or no slot left). */
  static std::expected<SceneTargets, std::string> create(rhi::Device &device, rhi::BindlessSet &bindless, vk::Extent2D extent);

  SceneTargets(SceneTargets &&other) noexcept;
  SceneTargets &operator=(SceneTargets &&other) noexcept;
  SceneTargets(SceneTargets const &) = delete;
  SceneTargets &operator=(SceneTargets const &) = delete;
  /** @brief Gives the slot back (the index is reused once the frame in progress has completed) and retires the images. */
  ~SceneTargets();

  vk::Extent2D extent() const noexcept { return color_.extent(); }
  rhi::Image const &color() const noexcept { return color_; }
  rhi::Image const &depth() const noexcept { return depth_; }
  rhi::Slot colorSlot() const noexcept { return *slot_; }

private:
  friend class ScenePass;
  SceneTargets(rhi::BindlessSet &bindless, rhi::Image color, rhi::Image depth, rhi::Slot slot)
      : bindless_(&bindless), color_(std::move(color)), depth_(std::move(depth)), slot_(slot) {}

  void release() noexcept;

  rhi::BindlessSet *bindless_ = nullptr;
  rhi::Image color_;
  rhi::Image depth_;
  std::optional<rhi::Slot> slot_;
  vk::ImageLayout colorLayout_ = vk::ImageLayout::eUndefined;
};

struct SceneStats {
  /** Draws recorded. */
  std::uint32_t drawn = 0;
  /** Draws left out because the frame's buffer holds `maxDraws` of them. */
  std::uint32_t overflow = 0;
  /** False when the pipeline was not built yet: nothing was drawn and the image holds the clear colour. */
  bool pipelineReady = false;
};

class ScenePass {
public:
  struct Options {
    /** The most draws a frame can hold (a buffer of `maxDraws * 96` bytes for each frame in flight). */
    std::uint32_t maxDraws = 16384;
    /** The virtual path of `scene.slang`. */
    std::string shader = "shaders/scene.slang";
    std::array<float, 4> clearColor{0.0f, 0.0f, 0.0f, 1.0f};
  };

  /** @param framesInFlight The `FrameLoop`'s: a buffer of constants and draws for each slot. The reason for a failure is a sentence. */
  static std::expected<std::unique_ptr<ScenePass>, std::string> create(rhi::Device &device, rhi::BindlessSet &bindless, rhi::PipelineLibrary &pipelines,
                                                                       std::uint32_t framesInFlight, Options const &options);

  /**
   * @brief Record the scene into `frame`'s commands: write the constants and the draws to the slot's buffer, move the targets to the
   * attachment layouts, draw in the order of the list, and leave the HDR image readable by the present pass.
   */
  SceneStats record(rhi::Frame const &frame, SceneTargets &targets, FrameConstants const &constants, SceneList const &list);

  /**
   * @brief Tone-map the HDR image into the rendering that `commands` has begun on a colour attachment of `destination`'s format and
   * `extent`. Call after `record` in the same frame. `encodeSrgb` is for a target that is not an sRGB format (the hardware encodes those).
   * @return False when the pipeline was not built yet: nothing was drawn.
   */
  bool recordPresent(vk::raii::CommandBuffer &commands, SceneTargets &targets, vk::Format destination, vk::Extent2D extent, float exposure = 1.0f,
                     bool encodeSrgb = true);

  /** @brief The description of the scene pipeline and of the present pipeline for a target of this format. */
  rhi::GraphicsPipelineDesc sceneDesc() const;
  rhi::GraphicsPipelineDesc presentDesc(vk::Format destination) const;

private:
  ScenePass(rhi::BindlessSet &bindless, rhi::PipelineLibrary &pipelines, Options options) : bindless_(bindless), pipelines_(pipelines), options_(std::move(options)) {}

  rhi::BindlessSet &bindless_;
  rhi::PipelineLibrary &pipelines_;
  Options options_;
  std::vector<rhi::Buffer> frameBuffers_;
  vk::DeviceSize drawsOffset_ = 0;
};

} // namespace scene
