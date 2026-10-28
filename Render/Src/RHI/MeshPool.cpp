#include "RHI/MeshPool.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstring>
#include <limits>
#include <utility>

#include "Assert/Assert.hpp"
#include "Logging/Log.hpp"

namespace rhi {

namespace {

logging::Channel const poolChannel{"render.meshpool"};

// TransferSrc so that a test (and, later, a compaction) can copy a range out.
constexpr vk::BufferUsageFlags vertexUsage = vk::BufferUsageFlagBits::eShaderDeviceAddress | vk::BufferUsageFlagBits::eStorageBuffer |
                                             vk::BufferUsageFlagBits::eTransferDst | vk::BufferUsageFlagBits::eTransferSrc;
constexpr vk::BufferUsageFlags indexUsage =
    vk::BufferUsageFlagBits::eIndexBuffer | vk::BufferUsageFlagBits::eTransferDst | vk::BufferUsageFlagBits::eTransferSrc;

} // namespace

// ---- State and pages ----

struct Mesh::Page {
  Page(Buffer vertexBuffer, Buffer indexBuffer)
      : vertexBuffer(std::move(vertexBuffer)), indexBuffer(std::move(indexBuffer)), vertices(this->vertexBuffer.size()), indices(this->indexBuffer.size()),
        vertexAddress(this->vertexBuffer.address()) {}

  Buffer vertexBuffer;
  Buffer indexBuffer;
  RangeAllocator vertices;
  RangeAllocator indices;
  vk::DeviceAddress vertexAddress;
};

struct Mesh::State {
  Device *device = nullptr;
  MeshPoolOptions options;
  /** Pages are added and never removed while the state lives, so a `Page *` stays valid. */
  mutable std::mutex mutex;
  std::vector<std::unique_ptr<Page>> pages;
  std::atomic<std::uint32_t> meshes{0};
};

// ---- Mesh ----

Mesh::Mesh(Mesh &&other) noexcept
    : state_(std::move(other.state_)), page_(std::exchange(other.page_, nullptr)), pageIndex_(other.pageIndex_), vertexRange_(other.vertexRange_),
      indexRange_(other.indexRange_), vertexCount_(other.vertexCount_), indexCount_(other.indexCount_), pending_(std::move(other.pending_)) {}

Mesh &Mesh::operator=(Mesh &&other) noexcept {
  if (this != &other) {
    retire();
    state_ = std::move(other.state_);
    page_ = std::exchange(other.page_, nullptr);
    pageIndex_ = other.pageIndex_;
    vertexRange_ = other.vertexRange_;
    indexRange_ = other.indexRange_;
    vertexCount_ = other.vertexCount_;
    indexCount_ = other.indexCount_;
    pending_ = std::move(other.pending_);
  }
  return *this;
}

Mesh::~Mesh() { retire(); }

void Mesh::retire() noexcept {
  if (page_ == nullptr) {
    return;
  }
  // A copy of this mesh that is still queued must never be recorded after the ranges go back: the next mesh to take them would have its
  // own copy beside it with nothing between the two. The flag is set first and the retirer reads the frame in progress after it; the
  // uploader's `record` fences and then reads the flag (the Dekker pairing that makes the stamp of this retirement the frame that is
  // recording, or later, whenever the copy was not seen as dropped).
  pending_->cancelled.store(true, std::memory_order_release);
  std::atomic_thread_fence(std::memory_order_seq_cst);
  // The ranges go back once the frame in progress has completed: that frame, and any earlier one, may still draw this mesh. The deleter
  // holds the state, so the page it frees into is still there; a page whose pool and last mesh are both gone is destroyed after it.
  state_->meshes.fetch_sub(1, std::memory_order_relaxed);
  Device *const device = state_->device;
  device->retirer().retire([state = std::move(state_), page = page_, vertexRange = vertexRange_, indexRange = indexRange_]() noexcept {
    page->vertices.release(vertexRange);
    page->indices.release(indexRange);
  });
  page_ = nullptr;
  pending_.reset();
}

vk::Buffer Mesh::indexBuffer() const noexcept { return page_->indexBuffer.handle(); }
vk::Buffer Mesh::vertexBuffer() const noexcept { return page_->vertexBuffer.handle(); }
vk::DeviceAddress Mesh::vertexAddress() const noexcept { return page_->vertexAddress + vertexRange_.offset; }

// ---- MeshPool ----

MeshPool::MeshPool(Device &device, MeshPoolOptions options) : state_(std::make_shared<Mesh::State>()) {
  ENGINE_CHECK(options.vertexBytesPerPage > 0 && options.indexBytesPerPage >= sizeof(std::uint32_t), "a mesh pool with pages of no bytes");
  state_->device = &device;
  state_->options = options;
}

MeshPool::~MeshPool() = default;

std::expected<Mesh, MeshError> MeshPool::create(Uploader &uploader, std::span<std::uint8_t const> vertices, std::uint32_t vertexCount,
                                                std::uint32_t vertexAlignment, std::span<std::uint32_t const> indices) {
  return create(uploader, vertices, vertexCount, vertexAlignment, std::span(reinterpret_cast<std::uint8_t const *>(indices.data()), indices.size_bytes()));
}

std::expected<Mesh, MeshError> MeshPool::create(Uploader &uploader, std::span<std::uint8_t const> vertices, std::uint32_t vertexCount,
                                                std::uint32_t vertexAlignment, std::span<std::uint8_t const> indices) {
  bool const valid = !vertices.empty() && vertexCount > 0 && !indices.empty() && indices.size() % (3 * sizeof(std::uint32_t)) == 0 &&
                     std::has_single_bit(vertexAlignment) && indices.size() <= std::numeric_limits<std::uint32_t>::max();
  ENGINE_CHECK(valid, "a mesh with no vertices, or with no triangles, or an alignment that is not a power of two");
  if (!valid) {
    return std::unexpected(MeshError::Invalid);
  }
  std::uint64_t const vertexBytes = vertices.size();
  std::uint64_t const indexBytes = indices.size();

  Mesh mesh;
  {
    std::lock_guard lock(state_->mutex);
    auto &pages = state_->pages;
    for (std::size_t i = 0; i < pages.size() && !mesh.page_; ++i) {
      Mesh::Page &page = *pages[i];
      auto vertexRange = page.vertices.allocate(vertexBytes, vertexAlignment);
      if (!vertexRange) {
        continue;
      }
      auto indexRange = page.indices.allocate(indexBytes, sizeof(std::uint32_t));
      if (!indexRange) {
        page.vertices.release(*vertexRange);
        continue;
      }
      mesh.page_ = &page;
      mesh.pageIndex_ = static_cast<std::uint32_t>(i);
      mesh.vertexRange_ = *vertexRange;
      mesh.indexRange_ = *indexRange;
    }
    if (!mesh.page_) {
      // No page has room: a new one, as large as the default or, for a mesh larger than that, as large as the mesh needs (and its alignment).
      MeshPoolOptions const &options = state_->options;
      vk::DeviceSize const vertexSize = std::max<vk::DeviceSize>(options.vertexBytesPerPage, vertexBytes + vertexAlignment);
      vk::DeviceSize const indexSize = std::max<vk::DeviceSize>(options.indexBytesPerPage, indexBytes);
      auto vertexBuffer = Buffer::create(*state_->device, BufferInfo{.size = vertexSize, .usage = vertexUsage, .use = MemoryUse::GpuOnly});
      if (!vertexBuffer) {
        logging::warning(poolChannel, "no memory for a vertex page of {} bytes: {}", vertexSize, vertexBuffer.error());
        return std::unexpected(MeshError::OutOfMemory);
      }
      auto indexBuffer = Buffer::create(*state_->device, BufferInfo{.size = indexSize, .usage = indexUsage, .use = MemoryUse::GpuOnly});
      if (!indexBuffer) {
        logging::warning(poolChannel, "no memory for an index page of {} bytes: {}", indexSize, indexBuffer.error());
        return std::unexpected(MeshError::OutOfMemory);
      }
      pages.push_back(std::make_unique<Mesh::Page>(std::move(*vertexBuffer), std::move(*indexBuffer)));
      Mesh::Page &page = *pages.back();
      auto vertexRange = page.vertices.allocate(vertexBytes, vertexAlignment);
      auto indexRange = page.indices.allocate(indexBytes, sizeof(std::uint32_t));
      ENGINE_CHECK(vertexRange && indexRange, "a page made for a mesh cannot hold it");
      if (!vertexRange || !indexRange) {
        return std::unexpected(MeshError::OutOfMemory);
      }
      mesh.page_ = &page;
      mesh.pageIndex_ = static_cast<std::uint32_t>(pages.size() - 1);
      mesh.vertexRange_ = *vertexRange;
      mesh.indexRange_ = *indexRange;
    }
    mesh.state_ = state_;
    state_->meshes.fetch_add(1, std::memory_order_relaxed);
  }
  mesh.vertexCount_ = vertexCount;
  mesh.indexCount_ = static_cast<std::uint32_t>(indices.size() / sizeof(std::uint32_t));
  mesh.pending_ = std::make_shared<Mesh::Pending>();
  mesh.pending_->count.store(2, std::memory_order_relaxed);

  // Whatever fails from here on drops `mesh`, which sets `cancelled` before it gives the ranges back through the retirer, so a copy
  // already queued is dropped by the uploader and can never land beside (or after) the bytes of the mesh that takes the range next.
  auto const finished = [pending = mesh.pending_]() noexcept { pending->count.fetch_sub(1, std::memory_order_release); };
  CancelToken const cancelled(mesh.pending_, &mesh.pending_->cancelled); // shares the allocation of `pending_`
  auto queued = uploader.upload(BufferTarget{mesh.page_->vertexBuffer.handle(), mesh.vertexRange_.offset, cancelled}, vertices, finished);
  if (!queued) {
    return std::unexpected(queued.error() == UploadError::StagingFull ? MeshError::StagingFull : MeshError::OutOfMemory);
  }
  queued = uploader.upload(BufferTarget{mesh.page_->indexBuffer.handle(), mesh.indexRange_.offset, cancelled}, indices, finished);
  if (!queued) {
    // Only the vertex copy is queued: it would take the count to one and the mesh is dropped, so nothing reads that count.
    return std::unexpected(queued.error() == UploadError::StagingFull ? MeshError::StagingFull : MeshError::OutOfMemory);
  }
  return mesh;
}

MeshPoolStats MeshPool::stats() const {
  MeshPoolStats result;
  std::lock_guard lock(state_->mutex);
  result.pages = static_cast<std::uint32_t>(state_->pages.size());
  result.meshes = state_->meshes.load(std::memory_order_relaxed);
  for (auto const &page : state_->pages) {
    RangeStats const v = page->vertices.stats();
    RangeStats const i = page->indices.stats();
    result.vertexBytesUsed += v.usedBytes;
    result.vertexBytesCapacity += v.capacity;
    result.indexBytesUsed += i.usedBytes;
    result.indexBytesCapacity += i.capacity;
  }
  return result;
}

} // namespace rhi
