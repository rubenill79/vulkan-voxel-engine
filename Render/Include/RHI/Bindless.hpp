#pragma once

#include <cstdint>
#include <expected>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

#include "RHI/Device.hpp"
#include "RHI/Resources.hpp"
#include "RHI/SlotTable.hpp"

/**
 * @file
 * The one descriptor set of the engine's graphics pipelines (Docs/adr/010-drawing-a-scene.md, section A): a runtime array of
 * sampled images that a texture takes a slot of, a small table of samplers, and 128 bytes of push constants for everything else
 * (buffers are reached by address). Every pipeline is made with `BindlessSet::pipelineLayout()`, so any pipeline can draw any
 * material and a draw never rebinds a descriptor.
 */
namespace rhi {

/** @brief The entries of the sampler table that shaders name by number. */
enum class SamplerKind : std::uint32_t {
  LinearRepeat = 0,
  LinearClamp = 1,
  NearestRepeat = 2,
  NearestClamp = 3,
};

/** @brief How many kinds there are; the table has `BindlessSet::samplerCapacity` entries and the rest repeat `LinearRepeat`. */
inline constexpr std::uint32_t samplerKindCount = 4;

/** @brief The fewest slots a table is made with, whatever was asked (the two reserved ones and some room). */
inline constexpr std::uint32_t minimumBindlessTextures = 16;

/**
 * @brief How many slots the images array gets: `requested` (the cvar `render.max_textures`) but at least `minimumBindlessTextures`
 * and at most what the GPU allows in one update-after-bind set. A GPU that reported no limit (zero) gets at most 1,024.
 */
std::uint32_t bindlessTextureCount(std::uint32_t requested, std::uint32_t deviceLimit) noexcept;

/**
 * @brief The bindless descriptor set, its layout and the pipeline layout that every graphics pipeline shares.
 *
 * **Slots.** A texture owns a `Slot` of the images array: `acquire()` gives one that shows the *loading* image (a mid-grey, so a
 * texture still on its way is not an error), `write` puts the texture's view in it (the same slot again for a reloaded texture:
 * nothing that names the slot is told), and `release` makes the slot show the *missing* image (a magenta and black checker, so a
 * stale index in a draw list is seen) at once and gives the index back only when the frame in progress has completed, through the
 * device's `Retirer`. The slots 0 and 1 are the missing and the loading image themselves and are never given out.
 *
 * **Update after bind.** Writing a descriptor that a frame in flight may read is what the layout's flags allow: that frame sees the old
 * view or the new one, so **the owner of the old image must keep it alive until the frame has completed** (an `Image` retires itself).
 *
 * **Threads.** Descriptor writes are serialized by a lock, so `release` may come from any thread (a texture dropped by a job);
 * `bind` belongs to the thread that records.
 */
class BindlessSet {
public:
  /** The images array's slots 0 and 1. */
  static constexpr std::uint32_t missingTexture = 0;
  static constexpr std::uint32_t loadingTexture = 1;
  static constexpr std::uint32_t reservedSlots = 2;
  /** The size of the sampler table (the GPU's limit may make it smaller, never below `samplerKindCount`). */
  static constexpr std::uint32_t samplerCapacity = 64;
  /** The push constant block every pipeline layout has (the least the specification guarantees). */
  static constexpr std::uint32_t pushConstantBytes = 128;
  /** The stages that see the set and the push constants. */
  static constexpr vk::ShaderStageFlags stages = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment | vk::ShaderStageFlagBits::eCompute;

  struct Options {
    /** The cvar `render.max_textures`; see `bindlessTextureCount`. */
    std::uint32_t maxTextures = 65536;
    /** Anisotropy of the linear samplers, 1 for none; clamped to what the GPU has. */
    float anisotropy = 1.0f;
  };

  /**
   * @brief Make the set, the layouts, the sampler table and the two default images (one submission, waited for). The reason is a
   * sentence for the log. The device must outlive the set; nothing may still be using a frame's commands that bind it when it goes.
   */
  static std::expected<std::unique_ptr<BindlessSet>, std::string> create(Device &device, Options const &options);

  ~BindlessSet();
  BindlessSet(BindlessSet const &) = delete;
  BindlessSet &operator=(BindlessSet const &) = delete;

  /** @brief Slots in the images array, the reserved two included. */
  std::uint32_t textureCapacity() const noexcept { return slots_->capacity(); }
  /** @brief Entries of the sampler table that the layout has. */
  std::uint32_t samplerCount() const noexcept { return samplerCount_; }

  vk::DescriptorSetLayout setLayout() const noexcept { return *setLayout_; }
  /** @brief The layout of every graphics pipeline: set 0 is this set, and 128 bytes of push constants for `stages`. */
  vk::PipelineLayout pipelineLayout() const noexcept { return *pipelineLayout_; }
  vk::DescriptorSet set() const noexcept { return *set_; }

  /** @brief Bind the set to set 0. Once per command buffer is enough: every pipeline has the same layout. */
  void bind(vk::raii::CommandBuffer &commands, vk::PipelineBindPoint bindPoint = vk::PipelineBindPoint::eGraphics) const;

  /** @return A live slot showing the loading image, or nothing when every slot is taken or waiting for a frame to complete. */
  std::optional<Slot> acquire();
  /** @brief Put `view` (a sampled image, in `ShaderReadOnlyOptimal` when it is read) in the slot. @return False for a stale slot. */
  bool write(Slot slot, vk::ImageView view);
  /** @brief Show the missing checker in a live slot without giving it up: a texture that failed to load. @return False for a stale or reserved slot. */
  bool showMissing(Slot slot);
  /** @brief Show the missing image in the slot and give the index back once the frame in progress has completed. @return False for a stale slot. */
  bool release(Slot slot);
  bool isLive(Slot slot) const { return slots_->isLive(slot); }
  SlotTable::Counts counts() const { return slots_->counts(); }

  /** @brief Remake the linear samplers with this anisotropy (clamped to the GPU's); no texture and no material is touched. */
  void setAnisotropy(float anisotropy);
  float anisotropy() const;

private:
  explicit BindlessSet(Device &device) : device_(device) {}

  void writeImage(std::uint32_t index, vk::ImageView view);
  /** Remake every sampler and write the whole table; the caller holds the lock. */
  void writeSamplers();

  Device &device_;
  std::uint32_t samplerCount_ = 0;
  // Shared with the deleters in the retirer, which can run after the set is gone (the device frees them when it is destroyed).
  std::shared_ptr<SlotTable> slots_;

  mutable std::mutex mutex_;
  float anisotropy_ = 1.0f;
  std::vector<vk::raii::Sampler> samplers_;

  Image missing_;
  Image loading_;
  vk::raii::DescriptorSetLayout setLayout_{nullptr};
  vk::raii::PipelineLayout pipelineLayout_{nullptr};
  vk::raii::DescriptorPool pool_{nullptr};
  vk::raii::DescriptorSet set_{nullptr};
};

} // namespace rhi
