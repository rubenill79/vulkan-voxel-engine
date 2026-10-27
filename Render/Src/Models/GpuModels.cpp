#include "Models/GpuModels.hpp"

#include <utility>

#include "Assert/Assert.hpp"
#include "Logging/Log.hpp"
#include "Textures/ImageUpload.hpp"

namespace models {

namespace {

logging::Channel const modelChannel{"render.models.gpu"};

/** @brief The sampler of the table that a material's texture asks for: clamping only when both directions clamp, since the table has no mixed or mirrored one. */
std::uint32_t samplerOf(ModelTexture const &texture) {
  bool const clamp = texture.wrapU == Wrap::Clamp && texture.wrapV == Wrap::Clamp;
  rhi::SamplerKind const kind = texture.nearest ? (clamp ? rhi::SamplerKind::NearestClamp : rhi::SamplerKind::NearestRepeat)
                                                : (clamp ? rhi::SamplerKind::LinearClamp : rhi::SamplerKind::LinearRepeat);
  return static_cast<std::uint32_t>(kind);
}

} // namespace

GpuModel::~GpuModel() {
  for (std::optional<rhi::Slot> const &slot : slots_) {
    if (slot) {
      bindless_.release(*slot);
    }
  }
}

bool GpuModel::ready() const {
  if (imagesPending_ != 0) {
    return false;
  }
  for (GpuPrimitive const &primitive : primitives) {
    if (!primitive.mesh.ready()) {
      return false;
    }
  }
  return true;
}

GpuModels::GpuModels(rhi::Device &device, rhi::BindlessSet &bindless, rhi::Uploader &uploader, rhi::MeshPool &pool,
                     assets::AssetResources<ModelBinary> &resources)
    : device_(device), bindless_(bindless), uploader_(uploader), pool_(pool), resources_(resources) {}

GpuModels::~GpuModels() = default;

void GpuModels::acquire(std::string const &path) {
  if (auto const found = entries_.find(path); found != entries_.end()) {
    ++found->second->holds;
    return;
  }
  auto entry = std::make_unique<Entry>();
  entry->ref = resources_.acquire(path);
  entry->holds = 1;
  entries_.emplace(path, std::move(entry));
}

void GpuModels::release(std::string const &path) {
  auto const found = entries_.find(path);
  ENGINE_CHECK(found != entries_.end(), "a model released that was not held");
  if (found == entries_.end()) {
    return;
  }
  if (--found->second->holds == 0) {
    entries_.erase(found);
  }
}

std::shared_ptr<GpuModel const> GpuModels::find(std::string const &path) const {
  auto const found = entries_.find(path);
  return found == entries_.end() ? nullptr : found->second->current;
}

void GpuModels::imageArrived(std::weak_ptr<GpuModel> weak, std::uint32_t index, rhi::Image image) {
  std::shared_ptr<GpuModel> const model = weak.lock();
  if (!model) {
    // The model was dropped while its copy was in flight; the image goes to the retirer with `image`.
    return;
  }
  if (model->slots_[index]) {
    bindless_.write(*model->slots_[index], image.view());
  }
  model->images_[index] = std::move(image);
  --model->imagesPending_;
}

GpuModels::Build GpuModels::build(Entry &, std::string const &path, ModelBinary const &data, std::uint32_t version) {
  auto model = std::make_shared<GpuModel>(bindless_);
  model->version = version;
  model->nodes = data.nodes;

  // The images first: a slot and an image for each, and the copies queued. An image that cannot be shown leaves its slot on the missing image.
  std::uint32_t const imageCount = static_cast<std::uint32_t>(data.images.size());
  model->slots_.resize(imageCount);
  model->images_.resize(imageCount);
  std::vector<std::uint32_t> imageIndex(imageCount, rhi::BindlessSet::missingTexture);
  for (std::uint32_t i = 0; i < imageCount; ++i) {
    textures::TextureBinary const &texture = data.images[i].texture;
    if (texture.kind != textures::TextureKind::Image2D) {
      ++stats_.imagesMissing;
      logging::warning(modelChannel, "'{}' image {} is not a single 2D picture; its material shows the missing image", path, i);
      continue;
    }
    std::optional<rhi::Slot> const slot = bindless_.acquire();
    if (!slot) {
      ++stats_.imagesMissing;
      logging::warning(modelChannel, "no free slot for image {} of '{}'; its material shows the missing image", i, path);
      continue;
    }
    model->slots_[i] = slot;
    imageIndex[i] = slot->index;
    auto image = textures::makeImage(device_, texture);
    if (!image) {
      logging::warning(modelChannel, "'{}' image {} cannot be shown: {}", path, i, image.error());
      bindless_.showMissing(*slot);
      imageIndex[i] = rhi::BindlessSet::missingTexture;
      ++stats_.imagesMissing;
      continue;
    }
    rhi::ImageTarget target;
    target.image = image->handle();
    target.regions = textures::copyRegions(texture);
    ++model->imagesPending_;
    auto queued = uploader_.upload(std::move(target), texture.bytes,
                                   [this, weak = std::weak_ptr<GpuModel>(model), i, held = std::move(*image)]() mutable { imageArrived(weak, i, std::move(held)); });
    if (!queued) {
      // The model is dropped with what it made so far: its slots go back, and a copy that was queued finds no model.
      if (queued.error() == rhi::UploadError::StagingFull) {
        return Build::StagingFull;
      }
      logging::warning(modelChannel, "no memory to stage image {} of '{}'", i, path);
      return Build::Failed;
    }
  }

  // The meshes: one in the pool for each primitive.
  model->meshRanges.reserve(data.meshes.size());
  for (ModelMesh const &mesh : data.meshes) {
    GpuModel::MeshRange range{static_cast<std::uint32_t>(model->primitives.size()), 0};
    for (ModelPrimitive const &primitive : mesh.primitives) {
      auto made = pool_.create(uploader_, primitive.vertices, primitive.vertexCount, static_cast<std::uint32_t>(vertexBytes), primitive.indices);
      if (!made) {
        if (made.error() == rhi::MeshError::StagingFull) {
          return Build::StagingFull;
        }
        logging::warning(modelChannel, "a mesh of '{}' cannot be put in the pool ({})", path,
                         made.error() == rhi::MeshError::OutOfMemory ? "out of memory" : "not a mesh");
        return Build::Failed;
      }
      GpuPrimitive gpu;
      gpu.mesh = std::move(*made);
      gpu.material = primitive.material;
      gpu.boundsMin = primitive.boundsMin;
      gpu.boundsMax = primitive.boundsMax;
      model->primitives.push_back(std::move(gpu));
      ++range.count;
    }
    model->meshRanges.push_back(range);
  }

  // The materials, with each texture as the index of its slot.
  auto const textureIndex = [&](ModelTexture const &texture) {
    if (texture.image < 0 || static_cast<std::size_t>(texture.image) >= imageIndex.size()) {
      return noTexture;
    }
    return imageIndex[static_cast<std::size_t>(texture.image)];
  };
  model->materials.reserve(data.materials.size());
  for (ModelMaterial const &material : data.materials) {
    GpuMaterial gpu;
    gpu.baseColor = material.baseColor;
    gpu.metallic = material.metallic;
    gpu.roughness = material.roughness;
    gpu.emissive = material.emissive;
    gpu.alphaMode = material.alphaMode;
    gpu.alphaCutoff = material.alphaCutoff;
    gpu.doubleSided = material.doubleSided;
    gpu.baseColorTexture = textureIndex(material.baseColorTexture);
    gpu.metallicRoughnessTexture = textureIndex(material.metallicRoughnessTexture);
    gpu.normalTexture = textureIndex(material.normalTexture);
    gpu.occlusionTexture = textureIndex(material.occlusionTexture);
    gpu.emissiveTexture = textureIndex(material.emissiveTexture);
    gpu.baseColorSampler = samplerOf(material.baseColorTexture);
    model->materials.push_back(gpu);
  }
  entries_.find(path)->second->building = std::move(model);
  return Build::Started;
}

void GpuModels::update(std::uint64_t stageBudgetBytes) {
  std::uint64_t staged = 0;
  bool any = false;
  for (auto &[path, holder] : entries_) {
    Entry &entry = *holder;
    ModelBinary const *const data = entry.ref.get();
    std::uint32_t const version = entry.ref.version();

    if (entry.building) {
      if (data == nullptr || entry.building->version != version) {
        // The resource moved on while this was in flight: what is built is dropped (its copies still run, into ranges that wait for them).
        entry.building.reset();
        ++stats_.restarted;
      } else if (entry.building->ready()) {
        ++stats_.swaps;
        if (entry.current) {
          ++stats_.reloads;
        }
        entry.shownVersion = entry.building->version;
        entry.current = std::move(entry.building);
        continue;
      } else {
        continue;
      }
    }
    if (data == nullptr || version == entry.shownVersion || version == entry.failedVersion) {
      continue;
    }
    std::uint64_t const payload = payloadBytes(*data);
    if (any && staged + payload > stageBudgetBytes) {
      continue;
    }
    switch (build(entry, path, *data, version)) {
    case Build::Started:
      staged += payload;
      any = true;
      break;
    case Build::StagingFull:
      // No room in the ring now: what was begun is dropped and the next call tries again.
      ++stats_.restarted;
      return;
    case Build::Failed:
      entry.failedVersion = version;
      ++stats_.failed;
      break;
    }
  }
}

GpuModelStats GpuModels::stats() const {
  GpuModelStats result = stats_;
  result.entries = static_cast<std::uint32_t>(entries_.size());
  for (auto const &[path, entry] : entries_) {
    if (entry->building) {
      ++result.building;
    }
  }
  return result;
}

} // namespace models
