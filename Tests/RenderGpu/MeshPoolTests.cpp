// The mesh pool on a real GPU (Docs/adr/010-drawing-a-scene.md, section D): meshes arrive exactly in their page and are ready only after
// the frame that carries them has completed, a range comes back only after the frame that may draw it, a pool that is gone leaves its
// meshes valid, and eight threads making and dropping meshes while frames run lose nothing. No window. Every test ends by asking the
// validation layer's channel whether it said anything.

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <latch>
#include <memory>
#include <random>
#include <span>
#include <thread>
#include <vector>

#include <doctest/doctest.h>

#include "Assert/Assert.hpp"
#include "GpuSupport.hpp"
#include "RHI/Frames.hpp"
#include "RHI/MeshPool.hpp"
#include "RHI/Resources.hpp"
#include "RHI/Upload.hpp"

using namespace rhi;

namespace {

/** Bytes that tell their own place: no two neighbours are alike and no two seeds give the same run. */
std::vector<std::uint8_t> pattern(std::size_t size, std::uint32_t seed) {
  std::vector<std::uint8_t> bytes(size);
  for (std::size_t i = 0; i < size; ++i) {
    bytes[i] = static_cast<std::uint8_t>(i * 7 + seed * 31 + (i >> 8) * 13 + 3);
  }
  return bytes;
}

/** `triangles` triangles whose indices are all below `vertexCount` and tell their seed. */
std::vector<std::uint32_t> indicesOf(std::uint32_t triangles, std::uint32_t vertexCount, std::uint32_t seed) {
  std::vector<std::uint32_t> indices(static_cast<std::size_t>(triangles) * 3);
  for (std::size_t i = 0; i < indices.size(); ++i) {
    indices[i] = static_cast<std::uint32_t>((i * 5 + seed * 11) % vertexCount);
  }
  return indices;
}

/** A mesh's bytes: `vertexCount` vertices of 32 bytes and `triangles` triangles. */
struct Source {
  Source(std::uint32_t vertexCount, std::uint32_t triangles, std::uint32_t seed)
      : vertexCount(vertexCount), vertices(pattern(static_cast<std::size_t>(vertexCount) * 32, seed)), indices(indicesOf(triangles, vertexCount, seed)) {}

  std::expected<Mesh, MeshError> makeIn(MeshPool &pool, Uploader &uploader, std::uint32_t alignment = 32) const {
    return pool.create(uploader, vertices, vertexCount, alignment, indices);
  }

  std::uint32_t vertexCount;
  std::vector<std::uint8_t> vertices;
  std::vector<std::uint32_t> indices;
};

struct Rig {
  explicit Rig(gpu::World &world, vk::DeviceSize staging = 4 << 20, vk::DeviceSize budget = 8 << 20) : world(world), loop(*world.device, 2) {
    auto made = Uploader::create(*world.device, {.stagingBytes = staging, .budgetBytes = budget});
    REQUIRE_MESSAGE(made.has_value(), made.error());
    uploader = std::move(*made);
    auto copyOut = Buffer::create(*world.device, BufferInfo{.size = 1 << 20, .usage = vk::BufferUsageFlagBits::eTransferDst, .use = MemoryUse::Readback});
    REQUIRE_MESSAGE(copyOut.has_value(), copyOut.error());
    readback = std::move(*copyOut);
  }

  /** One frame: collect what has completed, record the queued uploads, add `extra`, submit and wait. */
  template <class Extra> void frame(Extra &&extra) {
    Frame frame = loop.begin();
    uploader->collect(loop.completed());
    uploader->record(frame);
    extra(*frame.commands);
    loop.submit(frame);
    loop.waitIdle();
    uploader->collect(loop.completed());
  }
  void frame() {
    frame([](vk::raii::CommandBuffer &) {});
  }

  /** The bytes of `[offset, offset + size)` of a GPU buffer, copied out in a frame of their own. */
  std::vector<std::uint8_t> read(vk::Buffer source, vk::DeviceSize offset, vk::DeviceSize size) {
    frame([&](vk::raii::CommandBuffer &commands) {
      commands.copyBuffer(source, readback.handle(), vk::BufferCopy{offset, 0, size});
      vk::MemoryBarrier2 const barrier{.srcStageMask = vk::PipelineStageFlagBits2::eCopy,
                                       .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                                       .dstStageMask = vk::PipelineStageFlagBits2::eHost,
                                       .dstAccessMask = vk::AccessFlagBits2::eHostRead};
      commands.pipelineBarrier2(vk::DependencyInfo{.memoryBarrierCount = 1, .pMemoryBarriers = &barrier});
    });
    readback.invalidate();
    auto const *bytes = static_cast<std::uint8_t const *>(readback.mapped());
    return std::vector<std::uint8_t>(bytes, bytes + size);
  }

  /** Whether the mesh's vertices and indices in the pool are the source's, byte for byte. */
  bool holds(Mesh const &mesh, Source const &source) {
    return read(mesh.vertexBuffer(), mesh.vertexOffset(), source.vertices.size()) == source.vertices &&
           read(mesh.indexBuffer(), static_cast<vk::DeviceSize>(mesh.firstIndex()) * 4, source.indices.size() * 4) ==
               std::vector<std::uint8_t>(reinterpret_cast<std::uint8_t const *>(source.indices.data()),
                                          reinterpret_cast<std::uint8_t const *>(source.indices.data()) + source.indices.size() * 4);
  }

  gpu::World &world;
  FrameLoop loop;
  std::unique_ptr<Uploader> uploader;
  Buffer readback;
};

int failedChecks = 0;
void countFailure(assertion::Failure const &) { ++failedChecks; }

} // namespace

TEST_CASE("a_mesh_arrives_exactly_in_its_page_and_is_ready_only_once_both_copies_have_completed") {
  GPU_WORLD(world);
  Rig rig(world);
  MeshPool pool(*world.device);
  Source const source(100, 60, 1);
  auto made = source.makeIn(pool, *rig.uploader);
  REQUIRE(made.has_value());
  Mesh mesh = std::move(*made);
  CHECK(mesh.vertexCount() == 100);
  CHECK(mesh.indexCount() == 180);
  CHECK_FALSE(mesh.ready());
  CHECK(mesh.vertexOffset() % 32 == 0);
  CHECK(mesh.firstIndex() * 4 >= 0);
  CHECK(mesh.vertexAddress() != 0);

  // Recorded and submitted, not collected: not ready yet, whatever the GPU has done by now.
  Frame frame = rig.loop.begin();
  rig.uploader->record(frame);
  rig.loop.submit(frame);
  rig.loop.waitIdle();
  CHECK_FALSE(mesh.ready());
  rig.uploader->collect(rig.loop.completed());
  CHECK(mesh.ready());

  CHECK(rig.holds(mesh, source));
  MeshPoolStats const stats = pool.stats();
  CHECK(stats.pages == 1);
  CHECK(stats.meshes == 1);
  CHECK(stats.vertexBytesUsed == 3200);
  CHECK(stats.indexBytesUsed == 720);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("meshes_share_a_page_without_touching_each_other_and_each_vertex_range_is_aligned_as_asked") {
  GPU_WORLD(world);
  Rig rig(world);
  MeshPool pool(*world.device);
  std::vector<Source> sources;
  std::vector<Mesh> meshes;
  for (std::uint32_t i = 0; i < 12; ++i) {
    sources.emplace_back(10 + i * 13, 5 + i * 3, i + 1);
  }
  for (std::uint32_t i = 0; i < sources.size(); ++i) {
    auto made = sources[i].makeIn(pool, *rig.uploader, i % 2 == 0 ? 32 : 256);
    REQUIRE(made.has_value());
    CHECK(made->vertexOffset() % (i % 2 == 0 ? 32 : 256) == 0);
    CHECK(made->pageIndex() == 0);
    meshes.push_back(std::move(*made));
  }
  rig.frame();
  for (std::size_t i = 0; i < meshes.size(); ++i) {
    CHECK(meshes[i].ready());
    CHECK(rig.holds(meshes[i], sources[i]));
  }
  // The address is the page's plus the offset: two meshes of one page differ by exactly the difference of their offsets.
  CHECK(meshes[3].vertexAddress() - meshes[2].vertexAddress() == meshes[3].vertexOffset() - meshes[2].vertexOffset());
  CHECK(pool.stats().pages == 1);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_range_comes_back_only_after_the_frame_that_may_draw_it_has_completed") {
  GPU_WORLD(world);
  Rig rig(world);
  // A page holds exactly four meshes of 1,024 vertex bytes and 192 index bytes.
  MeshPool pool(*world.device, {.vertexBytesPerPage = 4096, .indexBytesPerPage = 768});
  Source const source(32, 16, 3);
  std::vector<Mesh> meshes;
  for (int i = 0; i < 4; ++i) {
    auto made = source.makeIn(pool, *rig.uploader);
    REQUIRE(made.has_value());
    CHECK(made->pageIndex() == 0);
    meshes.push_back(std::move(*made));
  }
  rig.frame();
  CHECK(pool.stats().pages == 1);
  vk::DeviceSize const freedOffset = meshes[1].vertexOffset();

  // Drop one inside a frame: the frame may draw it, so its range is not free until that frame has completed.
  Frame frame = rig.loop.begin();
  meshes[1] = Mesh();
  CHECK(pool.stats().meshes == 3);
  CHECK(pool.stats().vertexBytesUsed == 4096);
  auto early = source.makeIn(pool, *rig.uploader);
  REQUIRE(early.has_value());
  CHECK(early->pageIndex() == 1);
  rig.uploader->record(frame);
  rig.loop.submit(frame);
  rig.loop.waitIdle();

  // The next frame's begin collects the retired range; now the page has its hole again.
  Frame next = rig.loop.begin();
  auto later = source.makeIn(pool, *rig.uploader);
  REQUIRE(later.has_value());
  CHECK(later->pageIndex() == 0);
  CHECK(later->vertexOffset() == freedOffset);
  rig.uploader->record(next);
  rig.loop.submit(next);
  rig.loop.waitIdle();
  rig.uploader->collect(rig.loop.completed());
  CHECK(rig.holds(*later, source));
  CHECK(pool.stats().pages == 2);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_mesh_dropped_before_its_copy_is_recorded_leaves_the_next_mesh_in_its_range_with_its_own_bytes") {
  GPU_WORLD(world);
  Rig rig(world);
  MeshPool pool(*world.device, {.vertexBytesPerPage = 1024, .indexBytesPerPage = 192});
  Source const first(32, 16, 5);
  Source const second(32, 16, 6);
  Frame one = rig.loop.begin();
  auto doomed = first.makeIn(pool, *rig.uploader);
  REQUIRE(doomed.has_value());
  vk::DeviceSize const offset = doomed->vertexOffset();
  *doomed = Mesh(); // retired, stamped with frame one; its copies are still waiting in the queue
  rig.loop.submit(one);
  rig.loop.waitIdle();

  Frame two = rig.loop.begin();
  rig.uploader->collect(rig.loop.completed());
  auto heir = second.makeIn(pool, *rig.uploader);
  REQUIRE(heir.has_value());
  CHECK(heir->pageIndex() == 0);
  CHECK(heir->vertexOffset() == offset);
  // The dropped mesh's two copies (vertices and indices) are still queued: the uploader drops them when it records this frame, so nothing
  // is written twice into the range (two copies with nothing between them have no order, which the synchronization layer reported).
  rig.uploader->record(two);
  CHECK(rig.uploader->stats().cancelled == 2);
  rig.loop.submit(two);
  rig.loop.waitIdle();
  rig.uploader->collect(rig.loop.completed());
  CHECK(heir->ready());
  CHECK(rig.holds(*heir, second));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_mesh_larger_than_a_page_gets_a_page_of_its_own_and_an_ordinary_one_still_uses_the_first") {
  GPU_WORLD(world);
  Rig rig(world);
  MeshPool pool(*world.device, {.vertexBytesPerPage = 4096, .indexBytesPerPage = 1024});
  Source const small(8, 4, 1);
  Source const large(400, 200, 2); // 12,800 vertex bytes and 2,400 index bytes
  auto a = small.makeIn(pool, *rig.uploader);
  auto big = large.makeIn(pool, *rig.uploader);
  auto b = small.makeIn(pool, *rig.uploader);
  REQUIRE((a && big && b));
  CHECK(a->pageIndex() == 0);
  CHECK(big->pageIndex() == 1);
  CHECK(b->pageIndex() == 0);
  MeshPoolStats const stats = pool.stats();
  CHECK(stats.pages == 2);
  CHECK(stats.vertexBytesCapacity >= 4096 + 12800);
  CHECK(stats.indexBytesCapacity >= 1024 + 2400);
  rig.frame();
  CHECK(rig.holds(*big, large));
  CHECK(rig.holds(*a, small));
  CHECK(rig.holds(*b, small));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("meshes_outlive_their_pool_and_the_pages_go_with_the_last_of_them") {
  GPU_WORLD(world);
  Rig rig(world);
  Source const source(64, 30, 9);
  Mesh survivor;
  {
    MeshPool pool(*world.device);
    auto made = source.makeIn(pool, *rig.uploader);
    REQUIRE(made.has_value());
    survivor = std::move(*made);
  }
  rig.frame();
  CHECK(survivor.ready());
  CHECK(rig.holds(survivor, source));
  survivor = Mesh();
  rig.frame();
  rig.frame();
  CHECK(world.device->retirer().counters().pending == 0);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_request_that_is_not_a_mesh_is_refused_and_a_full_staging_ring_asks_to_try_again_without_leaking_a_range") {
  GPU_WORLD(world);
  Rig rig(world, 64 * 1024);
  MeshPool pool(*world.device);
  {
    assertion::ScopedHandler const handler(&countFailure);
    failedChecks = 0;
    std::vector<std::uint8_t> const vertices(96, 1);
    std::vector<std::uint32_t> const triangle{0, 1, 2};
    std::vector<std::uint32_t> const notTriangles{0, 1, 2, 0};
    CHECK(pool.create(*rig.uploader, {}, 3, 32, triangle).error() == MeshError::Invalid);
    CHECK(pool.create(*rig.uploader, vertices, 3, 32, std::span<std::uint32_t const>()).error() == MeshError::Invalid);
    CHECK(pool.create(*rig.uploader, vertices, 3, 32, notTriangles).error() == MeshError::Invalid);
    CHECK(pool.create(*rig.uploader, vertices, 3, 24, triangle).error() == MeshError::Invalid);
    CHECK(pool.create(*rig.uploader, vertices, 0, 32, triangle).error() == MeshError::Invalid);
    CHECK(failedChecks == 5);
    CHECK(pool.stats().pages == 0);
  }
  // A ring of 64 KiB holds one mesh of 40 KiB and not two.
  Source const big(1000, 100, 4);
  auto first = big.makeIn(pool, *rig.uploader);
  REQUIRE(first.has_value());
  auto refused = big.makeIn(pool, *rig.uploader);
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error() == MeshError::StagingFull);
  CHECK(pool.stats().meshes == 1);
  rig.frame();
  rig.frame();
  // Nothing was left behind by the refused call: after the frames it can be made, and the pool holds two meshes' bytes, no more.
  auto retry = big.makeIn(pool, *rig.uploader);
  REQUIRE(retry.has_value());
  rig.frame();
  CHECK(rig.holds(*retry, big));
  CHECK(pool.stats().meshes == 2);
  CHECK(pool.stats().vertexBytesUsed == 2 * 32000);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("eight_threads_making_and_dropping_meshes_while_frames_run_leave_every_range_free_and_every_copy_intact") {
  GPU_WORLD(world);
  Rig rig(world, 8 << 20);
  // Small pages, so that pages fill and new ones are made while the threads run.
  MeshPool pool(*world.device, {.vertexBytesPerPage = 256 << 10, .indexBytesPerPage = 64 << 10});
  constexpr int threads = 8;
  constexpr int perThread = 150;
  std::atomic<int> made{0};
  std::atomic<int> refused{0};
  std::latch start(threads + 1);
  std::vector<std::thread> workers;
  std::vector<std::vector<Mesh>> kept(threads);
  std::vector<std::vector<Source>> keptSources(threads);
  for (int t = 0; t < threads; ++t) {
    workers.emplace_back([&, t] {
      std::mt19937 random(77 + t);
      std::vector<Mesh> alive;
      start.arrive_and_wait();
      for (int i = 0; i < perThread; ++i) {
        Source source(8 + random() % 120, 4 + random() % 60, t * 1000 + i);
        auto mesh = source.makeIn(pool, *rig.uploader, 16u << (random() % 4));
        if (!mesh) {
          ++refused;
          std::this_thread::yield();
          continue;
        }
        ++made;
        alive.push_back(std::move(*mesh));
        if (alive.size() > 6) {
          alive.erase(alive.begin());
        }
        if (i == perThread - 1) {
          // The last ones stay, with their sources, to be read back.
          keptSources[t].push_back(std::move(source));
        }
      }
      kept[t] = std::move(alive);
    });
  }
  start.arrive_and_wait();
  // The frame thread: collect, record, submit, over and over until the threads are done.
  int frames = 0;
  bool allDone = false;
  while (!allDone) {
    Frame frame = rig.loop.begin();
    rig.uploader->collect(rig.loop.completed());
    rig.uploader->record(frame);
    rig.loop.submit(frame);
    ++frames;
    allDone = made.load() + refused.load() >= threads * perThread;
  }
  for (std::thread &worker : workers) {
    worker.join();
  }
  rig.loop.waitIdle();
  rig.frame();
  CHECK(made.load() > threads * perThread / 2);
  // Every mesh still held is ready, and the last mesh of each thread holds the bytes it was made from.
  for (int t = 0; t < threads; ++t) {
    for (Mesh const &mesh : kept[t]) {
      CHECK(mesh.ready());
    }
    if (!keptSources[t].empty() && !kept[t].empty() && kept[t].back().vertexCount() == keptSources[t][0].vertexCount) {
      CHECK(rig.holds(kept[t].back(), keptSources[t][0]));
    }
  }
  kept.clear();
  rig.frame();
  rig.frame();
  MeshPoolStats const stats = pool.stats();
  CHECK(stats.meshes == 0);
  CHECK(stats.vertexBytesUsed == 0);
  CHECK(stats.indexBytesUsed == 0);
  CHECK(frames > 1);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_page_whose_index_range_is_full_does_not_keep_the_vertex_range_it_tried_and_the_mesh_goes_to_a_new_page") {
  GPU_WORLD(world);
  Rig rig(world);
  // Room for four meshes of vertices and for one of indices.
  MeshPool pool(*world.device, {.vertexBytesPerPage = 4096, .indexBytesPerPage = 192});
  Source const source(32, 16, 8);
  auto a = source.makeIn(pool, *rig.uploader);
  auto b = source.makeIn(pool, *rig.uploader);
  REQUIRE((a && b));
  CHECK(a->pageIndex() == 0);
  CHECK(b->pageIndex() == 1);
  // Two meshes' vertices and no more: the first page's attempt for `b` took 1,024 bytes and gave them back.
  CHECK(pool.stats().vertexBytesUsed == 2048);
  CHECK(pool.stats().indexBytesUsed == 384);
  rig.frame();
  CHECK(rig.holds(*a, source));
  CHECK(rig.holds(*b, source));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_staging_ring_too_full_for_the_vertices_refuses_the_mesh_before_anything_is_queued_for_it_and_it_can_be_made_after_a_frame") {
  GPU_WORLD(world);
  Rig rig(world, 64 * 1024);
  MeshPool pool(*world.device);
  // 40,000 vertex bytes: one fits in the ring of 64 KiB and the second finds 24,000 left.
  Source const source(1250, 10, 12);
  auto first = source.makeIn(pool, *rig.uploader);
  REQUIRE(first.has_value());
  UploadStats const before = rig.uploader->stats();
  auto refused = source.makeIn(pool, *rig.uploader);
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error() == MeshError::StagingFull);
  // The refusal came at the vertex copy, so no copy was queued for it, and its two ranges are on their way back.
  CHECK(rig.uploader->stats().queued == before.queued);
  CHECK(pool.stats().meshes == 1);
  rig.frame();
  rig.frame();
  CHECK(pool.stats().vertexBytesUsed == 40000);
  auto retry = source.makeIn(pool, *rig.uploader);
  REQUIRE(retry.has_value());
  rig.frame();
  CHECK(rig.holds(*retry, source));
  CHECK(rig.holds(*first, source));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_mesh_whose_vertices_have_arrived_and_whose_indices_have_not_is_not_ready_and_an_empty_or_moved_from_mesh_never_is") {
  GPU_WORLD(world);
  // One byte of budget: a frame records one copy (the first always goes), so the vertices come in one frame and the indices in the next.
  Rig rig(world, 4 << 20, 1);
  MeshPool pool(*world.device);
  Source const source(100, 60, 14);
  auto made = source.makeIn(pool, *rig.uploader);
  REQUIRE(made.has_value());
  Mesh mesh = std::move(*made);
  CHECK_FALSE(Mesh().ready());
  CHECK_FALSE(made->ready());
  CHECK_FALSE(mesh.ready());
  rig.frame();
  CHECK(rig.uploader->stats().queued == 1);
  CHECK_FALSE(mesh.ready());
  rig.frame();
  CHECK(rig.uploader->stats().queued == 0);
  CHECK(mesh.ready());
  Mesh const moved = std::move(mesh);
  CHECK(moved.ready());
  CHECK_FALSE(mesh.ready());
  CHECK(rig.holds(moved, source));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}
