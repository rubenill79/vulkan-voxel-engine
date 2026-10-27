#include "Textures/GpuTextures.hpp"

#include <utility>
#include <vector>

#include "Assert/Assert.hpp"
#include "Logging/Log.hpp"
#include "Textures/ImageUpload.hpp"

namespace textures {

namespace {

logging::Channel const textureChannel{"render.textures"};

} // namespace

GpuTextures::GpuTextures(rhi::Device &device, rhi::BindlessSet &bindless, rhi::Uploader &uploader, assets::AssetResources<TextureBinary> &resources)
    : device_(device), bindless_(bindless), uploader_(uploader), resources_(resources) {}

GpuTextures::~GpuTextures() {
  for (auto &[path, entry] : entries_) {
    bindless_.release(entry->slot);
  }
}

std::uint32_t GpuTextures::acquire(std::string const &path) {
  if (auto const found = entries_.find(path); found != entries_.end()) {
    ++found->second->holds;
    return found->second->slot.index;
  }
  std::optional<rhi::Slot> const slot = bindless_.acquire();
  if (!slot) {
    if (!warnedFull_) {
      warnedFull_ = true;
      logging::warning(textureChannel, "no free slot for '{}': the bindless table holds {} textures", path, bindless_.textureCapacity());
    }
    return rhi::BindlessSet::missingTexture;
  }
  auto entry = std::make_unique<Entry>();
  entry->ref = resources_.acquire(path);
  entry->slot = *slot;
  entry->holds = 1;
  entry->serial = nextSerial_++;
  std::uint32_t const index = slot->index;
  entries_.emplace(path, std::move(entry));
  return index;
}

void GpuTextures::release(std::string const &path) {
  auto const found = entries_.find(path);
  ENGINE_CHECK(found != entries_.end(), "a texture released that was not held");
  if (found == entries_.end()) {
    return;
  }
  if (--found->second->holds > 0) {
    return;
  }
  // The slot goes back through the retirer and the image is retired by its destructor; a completion still to come finds no entry.
  bindless_.release(found->second->slot);
  entries_.erase(found);
}

std::uint32_t GpuTextures::slotOf(std::string const &path) const {
  auto const found = entries_.find(path);
  return found == entries_.end() ? rhi::Slot::none : found->second->slot.index;
}

void GpuTextures::fail(Entry &entry, std::string const &path, std::string const &why) {
  logging::warning(textureChannel, "'{}' cannot be shown: {}", path, why);
  bindless_.showMissing(entry.slot);
  entry.markedMissing = true;
  entry.shownVersion = entry.ref.version();
  ++stats_.failed;
}

void GpuTextures::update(std::uint64_t stageBudgetBytes) {
  std::uint64_t staged = 0;
  bool any = false;
  for (auto &[path, holder] : entries_) {
    Entry &entry = *holder;
    if (entry.uploading) {
      continue;
    }
    TextureBinary const *const data = entry.ref.get();
    if (data == nullptr) {
      // Not loaded, and if the load failed it will not be: show that instead of the grey of a texture on its way.
      if (entry.ref.state() == resources::ResourceState::Failed && !entry.markedMissing) {
        bindless_.showMissing(entry.slot);
        entry.markedMissing = true;
        ++stats_.failed;
      }
      continue;
    }
    std::uint32_t const version = entry.ref.version();
    if (version == entry.shownVersion) {
      continue;
    }
    if (any && staged + data->bytes.size() > stageBudgetBytes) {
      continue;
    }
    if (data->kind != TextureKind::Image2D) {
      ++stats_.refusedArrays;
      fail(entry, path, "array textures are not supported by the bindless set yet");
      continue;
    }

    auto image = makeImage(device_, *data);
    if (!image) {
      fail(entry, path, image.error());
      continue;
    }
    rhi::ImageTarget target;
    target.image = image->handle();
    target.regions = copyRegions(*data);
    auto const queued = uploader_.upload(
        std::move(target), data->bytes,
        [this, alive = std::weak_ptr<int>(alive_), path, serial = entry.serial, version, held = std::move(*image)]() mutable {
          // The image is `held` until the end: if this object is gone, or the texture was released, it is dropped here and retired.
          if (alive.expired()) {
            return;
          }
          complete(path, serial, version, std::move(held));
        });
    if (!queued) {
      if (queued.error() == rhi::UploadError::StagingFull) {
        // No room in the ring now (the image made for it is dropped and retired); the next call tries again.
        return;
      }
      fail(entry, path, "no memory for its staging buffer");
      continue;
    }
    entry.uploading = true;
    staged += data->bytes.size();
    any = true;
  }
}

void GpuTextures::complete(std::string const &path, std::uint64_t serial, std::uint32_t version, rhi::Image image) {
  auto const found = entries_.find(path);
  if (found == entries_.end() || found->second->serial != serial) {
    return;
  }
  Entry &entry = *found->second;
  bindless_.write(entry.slot, image.view());
  if (entry.image) {
    ++stats_.reloads;
  }
  // The assignment retires the image it replaces: frames in flight may still read it.
  entry.image = std::move(image);
  entry.shownVersion = version;
  entry.uploading = false;
  entry.markedMissing = false;
  ++stats_.uploaded;
}

GpuTextureStats GpuTextures::stats() const {
  GpuTextureStats result = stats_;
  result.entries = static_cast<std::uint32_t>(entries_.size());
  for (auto const &[path, entry] : entries_) {
    if (entry->uploading) {
      ++result.uploading;
    }
  }
  return result;
}

} // namespace textures
