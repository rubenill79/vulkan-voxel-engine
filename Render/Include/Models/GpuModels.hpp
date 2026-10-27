#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "Assets/AssetResources.hpp"
#include "Models/ModelBinary.hpp"
#include "RHI/Bindless.hpp"
#include "RHI/Device.hpp"
#include "RHI/MeshPool.hpp"
#include "RHI/Resources.hpp"
#include "RHI/Upload.hpp"

/**
 * @file
 * Cooked models on the GPU (Docs/adr/010-drawing-a-scene.md, section D): the meshes of a model's primitives in the mesh pool and the
 * images inside it in bindless slots, built as one `GpuModel` on the upload path and swapped in whole when it is ready, so that a
 * frame sees the old model or the new one and never half of either.
 */
namespace models {

/** @brief A texture that a material does not have. */
inline constexpr std::uint32_t noTexture = 0xFFFFFFFFu;

/** @brief A material as a draw needs it: the factors, and the bindless index of each texture (`noTexture` for none, the missing image's index for one that could not be shown). */
struct GpuMaterial {
  glm::vec4 baseColor = glm::vec4(1.0f);
  float metallic = 1.0f;
  float roughness = 1.0f;
  glm::vec3 emissive = glm::vec3(0.0f);
  AlphaMode alphaMode = AlphaMode::Opaque;
  float alphaCutoff = 0.5f;
  bool doubleSided = false;
  std::uint32_t baseColorTexture = noTexture;
  std::uint32_t metallicRoughnessTexture = noTexture;
  std::uint32_t normalTexture = noTexture;
  std::uint32_t occlusionTexture = noTexture;
  std::uint32_t emissiveTexture = noTexture;
  /** The sampler the base colour texture asks for (`rhi::SamplerKind` as a number). */
  std::uint32_t baseColorSampler = 0;
};

/** @brief The triangles that one material draws, in the pool. */
struct GpuPrimitive {
  rhi::Mesh mesh;
  /** An index into `GpuModel::materials`, or -1 for the default material. */
  std::int32_t material = -1;
  glm::vec3 boundsMin = glm::vec3(0.0f);
  glm::vec3 boundsMax = glm::vec3(0.0f);
};

/**
 * @brief One model as the GPU has it. Immutable once it is handed out by `GpuModels::find`; a frame that holds the pointer keeps it whole
 * however many re-imports come meanwhile, and what it owns goes back (through the retirers) when the last holder lets go.
 */
class GpuModel {
public:
  explicit GpuModel(rhi::BindlessSet &bindless) : bindless_(bindless) {}
  ~GpuModel();
  GpuModel(GpuModel const &) = delete;
  GpuModel &operator=(GpuModel const &) = delete;

  /** @brief The primitives of mesh `i` of the cooked model are `primitives[meshRanges[i].first ...][+count)`. */
  struct MeshRange {
    std::uint32_t first = 0;
    std::uint32_t count = 0;
  };

  std::vector<GpuPrimitive> primitives;
  std::vector<MeshRange> meshRanges;
  std::vector<ModelNode> nodes;
  std::vector<GpuMaterial> materials;
  /** The version of the cooked resource this was built from. */
  std::uint32_t version = 0;

  /** @brief Every mesh has arrived and every image has been written to its slot. */
  bool ready() const;

private:
  friend class GpuModels;
  rhi::BindlessSet &bindless_;
  /** Slots this model owns (an image that could not be shown has none: its material points at the missing image). */
  std::vector<std::optional<rhi::Slot>> slots_;
  std::vector<rhi::Image> images_;
  std::uint32_t imagesPending_ = 0;
};

struct GpuModelStats {
  /** Models that something holds. */
  std::uint32_t entries = 0;
  /** Of those, the ones being built (queued on the upload path, not yet whole). */
  std::uint32_t building = 0;
  /** Models swapped in (the first of each and every reload). */
  std::uint64_t swaps = 0;
  /** Of those, the ones that replaced another. */
  std::uint64_t reloads = 0;
  /** Resources that could not be put on the GPU; the model they replace, if any, stays. */
  std::uint64_t failed = 0;
  /** Builds begun again because the staging ring was full or the resource changed under them. */
  std::uint64_t restarted = 0;
  /** Images of models that could not be shown (not 2D, or no slot). */
  std::uint64_t imagesMissing = 0;
};

/**
 * @brief The GPU side of `AssetResources<ModelBinary>`: owner thread only, like the frame.
 *
 * `acquire(path)` holds the model; `find(path)` is the model to draw, or null while the first version is still being built. `update`
 * (once a frame, before `Uploader::record`) builds what has a new version, within a byte budget, and swaps a model in once its last
 * copy has completed. A broken edit leaves the last good model. Destroy it before the `BindlessSet`, the `MeshPool`, the `Uploader` and
 * the resources it was given.
 */
class GpuModels {
public:
  GpuModels(rhi::Device &device, rhi::BindlessSet &bindless, rhi::Uploader &uploader, rhi::MeshPool &pool, assets::AssetResources<ModelBinary> &resources);
  ~GpuModels();
  GpuModels(GpuModels const &) = delete;
  GpuModels &operator=(GpuModels const &) = delete;

  /** @brief Hold the model at `path`. Each call is one hold. */
  void acquire(std::string const &path);
  /** @brief Let go of one hold; the last drops the model (what a frame still holds stays until it lets go). */
  void release(std::string const &path);

  /** @brief The model to draw: whole and ready, or null (not built yet, or never will be). */
  std::shared_ptr<GpuModel const> find(std::string const &path) const;

  /** @brief Build what needs building: no more than `stageBudgetBytes` of cooked payload are begun in a call (the first always is). */
  void update(std::uint64_t stageBudgetBytes);

  GpuModelStats stats() const;

private:
  struct Entry {
    resources::Ref<ModelBinary> ref;
    std::uint32_t holds = 0;
    std::uint32_t shownVersion = 0;
    std::uint32_t failedVersion = 0;
    std::shared_ptr<GpuModel> current;
    std::shared_ptr<GpuModel> building;
  };

  enum class Build { Started, StagingFull, Failed };
  Build build(Entry &entry, std::string const &path, ModelBinary const &data, std::uint32_t version);
  void imageArrived(std::weak_ptr<GpuModel> model, std::uint32_t index, rhi::Image image);

  rhi::Device &device_;
  rhi::BindlessSet &bindless_;
  rhi::Uploader &uploader_;
  rhi::MeshPool &pool_;
  assets::AssetResources<ModelBinary> &resources_;
  std::map<std::string, std::unique_ptr<Entry>> entries_;
  GpuModelStats stats_;
};

} // namespace models
