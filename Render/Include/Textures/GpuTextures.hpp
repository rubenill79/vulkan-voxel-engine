#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>

#include "Assets/AssetResources.hpp"
#include "RHI/Bindless.hpp"
#include "RHI/Device.hpp"
#include "RHI/Resources.hpp"
#include "RHI/Upload.hpp"
#include "Textures/TextureBinary.hpp"

/**
 * @file
 * Cooked textures on the GPU (Docs/adr/010-drawing-a-scene.md, section C): for each texture a slot of the bindless set that a
 * shader indexes, an image made and filled by the upload path, and a new image when the resource is reloaded, written into the *same*
 * slot, so that nothing that names the slot is told.
 */
namespace textures {

struct GpuTextureStats {
  /** Textures that something holds. */
  std::uint32_t entries = 0;
  /** Uploads started and not yet completed. */
  std::uint32_t uploading = 0;
  /** Images that arrived (the first of a texture and every reload). */
  std::uint64_t uploaded = 0;
  /** Of those, the ones that replaced an image. */
  std::uint64_t reloads = 0;
  /** Resources that failed to load, or that could not be put on the GPU; their slot shows the missing image. */
  std::uint64_t failed = 0;
  /** Array textures, which the bindless set does not take yet. */
  std::uint64_t refusedArrays = 0;
};

/**
 * @brief The GPU side of `AssetResources<TextureBinary>`: owner thread only, like the frame.
 *
 * `acquire(path)` returns the slot's index at once; the slot shows the loading image (grey) until the texture has arrived, the
 * missing image (a magenta checker) if it never will. Each frame, before `Uploader::record`, `update` looks at the textures
 * that are ready and starts the upload of the ones whose resource has a version the GPU does not show yet. An upload whose copy has
 * finished writes the descriptor and gives the old image to the retirer, and a texture released meanwhile just drops it.
 *
 * Destroy it before the `BindlessSet`, the `Uploader` and the resources it was given. A completion of the uploader that outlives it is
 * harmless (it finds the object gone and does nothing).
 */
class GpuTextures {
public:
  GpuTextures(rhi::Device &device, rhi::BindlessSet &bindless, rhi::Uploader &uploader, assets::AssetResources<TextureBinary> &resources);
  ~GpuTextures();
  GpuTextures(GpuTextures const &) = delete;
  GpuTextures &operator=(GpuTextures const &) = delete;

  /**
   * @brief Hold the texture at `path` (a virtual path of an image asset) and return the index of its slot. Each call is one hold; the
   * same path gives the same slot while any hold remains. A table with no free slot gives the missing image's index and holds nothing.
   */
  std::uint32_t acquire(std::string const &path);

  /** @brief Let go of one hold. The last one gives the slot back (through the retirer) and the image to the retirer. */
  void release(std::string const &path);

  /** @brief The slot index of a held texture, or `rhi::Slot::none`. */
  std::uint32_t slotOf(std::string const &path) const;

  /**
   * @brief Start the uploads of the textures that need one. The cooked bytes are copied into the staging ring here, so no more than
   * `stageBudgetBytes` are started in a call (the first always is): the rest wait for the next call.
   */
  void update(std::uint64_t stageBudgetBytes);

  GpuTextureStats stats() const;

private:
  struct Entry {
    resources::Ref<TextureBinary> ref;
    rhi::Slot slot;
    std::uint32_t holds = 0;
    /** Distinguishes this entry from an earlier one at the same path, for a completion that arrives late. */
    std::uint64_t serial = 0;
    /** The version of the resource that the GPU shows, or has been told it cannot show. 0 before the first. */
    std::uint32_t shownVersion = 0;
    bool uploading = false;
    bool markedMissing = false;
    std::optional<rhi::Image> image;
  };

  void complete(std::string const &path, std::uint64_t serial, std::uint32_t version, rhi::Image image);
  void fail(Entry &entry, std::string const &path, std::string const &why);

  rhi::Device &device_;
  rhi::BindlessSet &bindless_;
  rhi::Uploader &uploader_;
  assets::AssetResources<TextureBinary> &resources_;
  /** Completions the uploader still holds when this is destroyed look at it through a weak pointer. */
  std::shared_ptr<int> alive_ = std::make_shared<int>(0);
  std::map<std::string, std::unique_ptr<Entry>> entries_;
  std::uint64_t nextSerial_ = 1;
  GpuTextureStats stats_;
  bool warnedFull_ = false;
};

} // namespace textures
