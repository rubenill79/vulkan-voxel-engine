#pragma once

#include <atomic>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <thread>
#include <utility>
#include <vector>

#include "Gen/Program.hpp"
#include "Jobs/Budget.hpp"
#include "Jobs/JobSystem.hpp"
#include "Planet/ChunkMesh.hpp"
#include "Planet/Edits.hpp"
#include "Planet/Voxels.hpp"

/**
 * @file
 * Chunks made on the job system, nearest first (Docs/adr/017-streaming-chunks-and-the-hand-over.md, sections A and B): the part of streaming that needs no GPU. **A job is a column**
 * `{face, ci, cj}`: it samples the 34 x 34 surface of the column once, then makes every layer of it that the owner asked for (`fillChunk`, which tells an `Empty` and a `Solid` chunk apart
 * without blocks) and meshes the `Mixed` ones that have faces. ADR 016 measured a chunk at 0.5 ms whatever it held, because its surface was sampled again for every layer of its column and
 * 87% of a ball's chunks hold nothing to draw; here the sampling is shared. **What a chunk comes out as is bit for bit what `generateChunk` and `buildChunkMesh` give for it**: each lane
 * of the evaluator is a pure function of its point.
 *
 * The contract is `TileStreamer`'s (ADR 015, section F): the owner thread says which chunks are wanted, most urgent first (`want`), takes the finished ones (`collect`) and puts them where
 * they are used; **the streamer keeps no record of what it handed out**, so a chunk whose copy was dropped is made again simply by being wanted again.
 *
 * - **At most `maxInFlight` columns are out at a time**, taken from the front of the list, so the order the jobs start in is the order of the list.
 * - **A column with no chunk in the new list is cancelled**: one still queued is skipped when its turn comes, one that runs stops between two layers and hands out the layers it made.
 * - **A layer wanted after its column was submitted** is made by the next job of that column (the owner asks again after `collect`).
 * - Everything but the job bodies belongs to the owner thread (`ENGINE_ASSERT`); the destructor cancels what is queued and waits for what runs.
 */
namespace planet {

/** @brief A finished chunk: what it is, its surface's range and its mesh (null when it has no faces: an `Empty` or a `Solid` chunk, or a `Mixed` one with nothing to draw). */
struct ChunkBuilt {
  ChunkKey key;
  ChunkKind kind = ChunkKind::Empty;
  std::int32_t lowestSurface = 0;
  std::int32_t highestSurface = 0;
  /** The revision of the edits it was made with (`EditSnapshot::revision`, 0 for none): a field that has been told of a newer edit to this chunk does not take it (ADR 018, section C). */
  std::uint64_t editRevision = 0;
  std::shared_ptr<ChunkMeshData const> mesh;
};

/** @brief The bytes a chunk's mesh holds (vertices and indices): what the field budgets and the view's pool holds. */
std::uint64_t meshBytes(ChunkMeshData const &mesh) noexcept;

struct ChunkStreamOptions {
  /** The most columns submitted and not yet collected: enough to keep the workers busy between two frames, not so many that the front of the list waits behind the rest. */
  std::size_t maxInFlight = 16;
  jobs::Priority priority = jobs::Priority::Normal;
};

struct ChunkStreamStats {
  /** Columns submitted, finished and handed out by `collect`, and columns cancelled before they ran (counted when their turn comes). */
  std::uint64_t submittedColumns = 0;
  std::uint64_t builtColumns = 0;
  std::uint64_t skippedColumns = 0;
  /** Chunks handed out, and the columns that finished after the owner stopped wanting them (handed out all the same). **A column that ran sampled its surface once**: `builtColumns` is the number of samplings. */
  std::uint64_t chunks = 0;
  std::uint64_t unwanted = 0;
  /** Columns out now, and how many of them are cancelled. */
  std::size_t inFlight = 0;
  std::size_t cancelledInFlight = 0;
  /** The time the jobs took to make the columns that were handed out, in total and the longest one, in microseconds. */
  double buildMicroseconds = 0.0;
  double longestBuildMicroseconds = 0.0;
};

class ChunkStreamer {
public:
  /** @brief `entry` is the output of `program` that is the height. The world must pass `checkVoxelWorld`. */
  ChunkStreamer(jobs::JobSystem &jobs, std::shared_ptr<gen::Program const> program, std::size_t entry, VoxelWorld const &world, ChunkStreamOptions options = {});
  ~ChunkStreamer();
  ChunkStreamer(ChunkStreamer const &) = delete;
  ChunkStreamer &operator=(ChunkStreamer const &) = delete;

  /**
   * @brief Say which chunks are wanted, most urgent first (a column is as urgent as its first chunk). A column already out stays as it is; one out that has no chunk in the list is
   * cancelled; one in the list that is not out is submitted, with its chunks of the list in the list's order, while there is room (`maxInFlight`). Chunks that `checkChunkRequest` refuses are
   * left out and counted. @return How many columns were submitted now, and how many chunks were refused.
   */
  std::pair<std::size_t, std::size_t> want(std::span<ChunkKey const> keys);

  /**
   * @brief The edits that the columns submitted from now on are made with (ADR 018): a job holds the snapshot it was submitted with, and what it makes carries that snapshot's revision. A column
   * already out keeps the snapshot it has. Null is no edits.
   */
  void setEdits(std::shared_ptr<EditSnapshot const> edits) { edits_ = std::move(edits); }
  std::shared_ptr<EditSnapshot const> const &edits() const noexcept { return edits_; }

  /**
   * @brief Move the chunks of the columns that have finished into `out`, in the order the columns finished, within the budget: the first column is always taken, so a spent budget still
   * makes progress. @return How many chunks were taken.
   */
  std::size_t collect(std::vector<ChunkBuilt> &out, jobs::Budget budget = jobs::Budget::unlimited());

  /** @brief Whether a job for this column is out (queued, running, or finished and not collected). */
  bool inFlight(ColumnKey key) const { return pending_.contains(key); }

  /** @brief Cancel everything that is out and wait until no job runs; the finished ones stay for `collect`. For a program that closes and for tests. */
  void cancelAllAndWait();

  /** @brief Wait for every job that is out to finish (none cancelled): for tests. */
  void waitIdle();

  ChunkStreamStats stats() const;
  VoxelWorld const &world() const noexcept { return world_; }

private:
  struct Flag {
    std::atomic<bool> cancelled{false};
  };
  struct Done {
    ColumnKey key;
    bool skipped = false;
    std::vector<ChunkBuilt> chunks;
    double microseconds = 0.0;
  };
  struct Shared {
    std::mutex mutex;
    std::vector<Done> finished;
  };

  jobs::JobSystem &jobs_;
  std::shared_ptr<gen::Program const> program_;
  std::size_t entry_;
  VoxelWorld world_;
  ChunkStreamOptions options_;
  std::thread::id owner_;
  std::shared_ptr<Shared> shared_;
  jobs::JobGroup group_;
  /** The columns that are out; the owner's only. */
  std::map<ColumnKey, std::shared_ptr<Flag>> pending_;
  std::shared_ptr<EditSnapshot const> edits_;
  ChunkStreamStats stats_;
};

} // namespace planet
