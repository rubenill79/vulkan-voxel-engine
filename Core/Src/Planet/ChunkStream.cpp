#include "Planet/ChunkStream.hpp"

#include <algorithm>
#include <array>
#include <set>

#include "Assert/Assert.hpp"
#include "Memory/Arena.hpp"
#include "Profiler/Profiler.hpp"

namespace planet {

std::uint64_t meshBytes(ChunkMeshData const &mesh) noexcept {
  return static_cast<std::uint64_t>(mesh.vertices.size()) * sizeof(gen::TileVertex) + static_cast<std::uint64_t>(mesh.indices.size()) * sizeof(std::uint32_t);
}

ChunkStreamer::ChunkStreamer(jobs::JobSystem &jobs, std::shared_ptr<gen::Program const> program, std::size_t entry, VoxelWorld const &world, ChunkStreamOptions options)
    : jobs_(jobs), program_(std::move(program)), entry_(entry), world_(world), options_(options), owner_(std::this_thread::get_id()), shared_(std::make_shared<Shared>()) {
  ENGINE_CHECK(program_ != nullptr, "a streamer needs a program");
  ENGINE_CHECK(!checkVoxelWorld(world_), "the voxel world passes checkVoxelWorld");
  options_.maxInFlight = std::max<std::size_t>(options_.maxInFlight, 1);
}

ChunkStreamer::~ChunkStreamer() { cancelAllAndWait(); }

std::pair<std::size_t, std::size_t> ChunkStreamer::want(std::span<ChunkKey const> keys) {
  ENGINE_ASSERT(owner_ == std::this_thread::get_id(), "the streamer belongs to the thread that made it");
  // The columns of the list, in the order of their first chunk, each with its chunks of the list in the list's order.
  std::vector<ColumnKey> order;
  std::map<ColumnKey, std::vector<ChunkKey>> layers;
  std::size_t refused = 0;
  for (ChunkKey const key : keys) {
    if (checkChunkRequest(world_, key)) {
      ++refused;
      continue;
    }
    ColumnKey const column = columnOf(key);
    auto const [at, added] = layers.try_emplace(column);
    if (added) {
      order.push_back(column);
    }
    if (std::find(at->second.begin(), at->second.end(), key) == at->second.end()) {
      at->second.push_back(key);
    }
  }
  for (auto const &[column, flag] : pending_) {
    if (!layers.contains(column)) {
      flag->cancelled.store(true, std::memory_order_relaxed);
    }
  }
  std::size_t submitted = 0;
  for (ColumnKey const column : order) {
    if (pending_.contains(column)) {
      continue;
    }
    if (pending_.size() >= options_.maxInFlight) {
      break; // the list is the owner's, and it asks again next frame
    }
    auto flag = std::make_shared<Flag>();
    pending_.emplace(column, flag);
    ++submitted;
    ++stats_.submittedColumns;
    jobs_.submit(
        group_,
        [shared = shared_, flag, program = program_, entry = entry_, world = world_, edits = edits_, column, wanted = std::move(layers[column])]() noexcept {
          Done done;
          done.key = column;
          if (!flag->cancelled.load(std::memory_order_relaxed)) {
            double const begin = static_cast<double>(profiler::now());
            memory::ScratchScope scratch;
            std::array<float, surfaceCount> heights{};
            sampleSurface(*program, entry, world, ChunkKey{column.face, column.ci, column.cj, 0}, heights);
            for (ChunkKey const key : wanted) {
              if (flag->cancelled.load(std::memory_order_relaxed)) {
                break; // the layers made so far are good; the rest is the owner's to ask for again
              }
              ChunkBlocks const blocks = fillChunk(world, key, heights, edits.get());
              ChunkBuilt built;
              built.key = key;
              built.editRevision = edits ? edits->revision() : 0;
              built.kind = blocks.kind;
              built.lowestSurface = blocks.lowestSurface;
              built.highestSurface = blocks.highestSurface;
              if (blocks.kind == ChunkKind::Mixed) {
                ChunkMeshData mesh = buildChunkMesh(world, blocks);
                if (mesh.faces > 0) {
                  built.mesh = std::make_shared<ChunkMeshData const>(std::move(mesh));
                }
              }
              done.chunks.push_back(std::move(built));
            }
            done.microseconds = (static_cast<double>(profiler::now()) - begin) / 1000.0;
          }
          done.skipped = done.chunks.empty();
          std::scoped_lock const lock(shared->mutex);
          shared->finished.push_back(std::move(done));
        },
        options_.priority, "planet chunks");
  }
  return {submitted, refused};
}

std::size_t ChunkStreamer::collect(std::vector<ChunkBuilt> &out, jobs::Budget budget) {
  ENGINE_ASSERT(owner_ == std::this_thread::get_id(), "the streamer belongs to the thread that made it");
  std::vector<Done> done;
  {
    std::scoped_lock const lock(shared_->mutex);
    done.swap(shared_->finished);
  }
  std::size_t taken = 0;
  std::size_t columnsTaken = 0;
  std::size_t handled = 0;
  for (; handled < done.size(); ++handled) {
    // The budget decides how many columns are taken; the first of a call is always taken, and the skipped ones cost nothing.
    Done &item = done[handled];
    if (!item.skipped && columnsTaken > 0 && budget.exhausted()) {
      break;
    }
    auto const at = pending_.find(item.key);
    bool const wasCancelled = at != pending_.end() && at->second->cancelled.load(std::memory_order_relaxed);
    if (at != pending_.end()) {
      pending_.erase(at);
    }
    if (item.skipped) {
      ++stats_.skippedColumns;
      continue;
    }
    ++stats_.builtColumns;
    stats_.unwanted += wasCancelled ? 1 : 0;
    stats_.buildMicroseconds += item.microseconds;
    stats_.longestBuildMicroseconds = std::max(stats_.longestBuildMicroseconds, item.microseconds);
    stats_.chunks += item.chunks.size();
    taken += item.chunks.size();
    ++columnsTaken;
    for (ChunkBuilt &chunk : item.chunks) {
      out.push_back(std::move(chunk));
    }
  }
  if (handled < done.size()) {
    // What the budget had no time for goes back in front of whatever finished meanwhile.
    std::scoped_lock const lock(shared_->mutex);
    shared_->finished.insert(shared_->finished.begin(), std::make_move_iterator(done.begin() + static_cast<std::ptrdiff_t>(handled)), std::make_move_iterator(done.end()));
  }
  return taken;
}

void ChunkStreamer::cancelAllAndWait() {
  for (auto const &[column, flag] : pending_) {
    flag->cancelled.store(true, std::memory_order_relaxed);
  }
  jobs_.wait(group_);
}

void ChunkStreamer::waitIdle() { jobs_.wait(group_); }

ChunkStreamStats ChunkStreamer::stats() const {
  ChunkStreamStats result = stats_;
  result.inFlight = pending_.size();
  result.cancelledInFlight = static_cast<std::size_t>(std::count_if(pending_.begin(), pending_.end(), [](auto const &item) { return item.second->cancelled.load(std::memory_order_relaxed); }));
  return result;
}

} // namespace planet
