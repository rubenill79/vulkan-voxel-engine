#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include <glm/glm.hpp>

#include "Gen/Program.hpp"
#include "Jobs/Budget.hpp"
#include "Jobs/JobSystem.hpp"
#include "Planet/ChunkStream.hpp"
#include "Planet/Voxels.hpp"

/**
 * @file
 * The voxel chunks around a camera (Docs/adr/017-streaming-chunks-and-the-hand-over.md, section C): which chunks are wanted, which stay and which go, over a `ChunkStreamer`. The owner
 * thread's orchestrator for one body, with no GPU in it.
 *
 * - **The wanted set** is `chunksAround(lattice, camera, loadRadius)`, made again when the camera has moved `reselectDistance` from where it was last made, **in the order it is asked for: by
 *   column, the column with the nearest chunk first, and a column's chunks nearest first** (ties by key: the same list on every machine). A column is one job and one sampling of the surface, so
 *   a column's chunks asked for together cost one sampling; asked for chunk by chunk, nearest first over the whole ball, they were sampled 3.7 times each (measured, ADR 017).
 * - **A chunk stays while it is within `loadRadius + keepMargin` of the camera or in the wanted set** (the margin is the hysteresis: a camera pacing a border makes nothing twice), and a
 *   **memory budget** drops the least recently used chunks outside the wanted set; a chunk of the wanted set is never dropped for the budget, and a budget that the wanted set alone passes
 *   is reported (`overBudget`), not obeyed.
 * - **The field keeps no mesh.** A chunk's mesh is handed out once, in `built()`, for the caller to put where it is used (a mesh pool), and a chunk dropped is handed out once, in
 *   `evicted()`, for the caller to free. What the field keeps is each chunk's kind, faces and bytes.
 * - **A settled field does no work**: with the camera still and every wanted chunk resident, `update` takes the lock of the streamer and nothing else.
 *
 * - **Edits** (ADR 018, section C): `edited(snapshot, changed)` gives the streamer the new overlay and marks the listed chunks **stale**. A stale chunk that is resident **stays** (the view shows its mesh
 *   until the new one has copied) and is asked for again; one outside the wanted set is dropped; **a chunk that finishes with an older revision than the field has been told of is discarded and
 *   asked for again** (`staleDiscarded`), so a job that began before an edit never puts its answer in.
 *
 * **The chunks that are resident when the streaming has finished are the same at any number of workers**, with the same blocks and meshes: a chunk is a pure function of its key (and of the edits).
 */
namespace planet {

struct FieldOptions {
  /** Chunks that hold a cell within this many metres of the camera are wanted. */
  double loadRadius = 192.0;
  /** A chunk within `loadRadius + keepMargin` of the camera stays, wanted or not: one chunk's diagonal is the least that stops a chunk at the edge from being made and dropped in turn. */
  double keepMargin = 64.0;
  /** The camera has to move this far from the place the wanted set was made for it before the set is made again. */
  double reselectDistance = 8.0;
  /** The most chunks asked of the streamer in one `update`. */
  std::size_t maxRequest = 512;
  /** The bytes of meshes that may stay (soft: see above). */
  std::uint64_t budgetBytes = std::uint64_t{512} << 20;
  ChunkStreamOptions stream;
};

/** @brief What is wrong with these options, in a sentence, or nothing. */
std::optional<std::string> checkFieldOptions(FieldOptions const &options);

/** @brief What the field knows of a chunk it holds. */
struct ChunkInfo {
  ChunkKind kind = ChunkKind::Empty;
  std::uint32_t faces = 0;
  std::uint64_t bytes = 0;
  /** An edit has changed this chunk since it was made: it is on show and asked for again. */
  bool stale = false;
};

struct FieldStats {
  /** Wanted chunks, resident chunks and their bytes now. */
  std::size_t wanted = 0;
  std::size_t resident = 0;
  std::uint64_t residentBytes = 0;
  /** Times the wanted set was made, and times the missing chunks were looked for. */
  std::uint64_t selections = 0;
  std::uint64_t scans = 0;
  /** Chunks handed out in `built()`, chunks that arrived after they were no longer kept (dropped), and chunks evicted by distance and by the budget. */
  std::uint64_t built = 0;
  std::uint64_t discarded = 0;
  std::uint64_t evictedByDistance = 0;
  std::uint64_t evictedByBudget = 0;
  /** Chunks dropped because an edit made them stale and they were not wanted, and chunks that finished with an older revision than the field had been told of (discarded). */
  std::uint64_t evictedStale = 0;
  std::uint64_t staleDiscarded = 0;
  /** The resident chunks that are stale now. */
  std::size_t stale = 0;
  /** The wanted chunks that are not resident, and the columns out. */
  std::size_t missing = 0;
  std::size_t columnsInFlight = 0;
  /** Whether the wanted set alone is over the budget. */
  bool overBudget = false;
};

class ChunkField {
public:
  /** @brief `entry` is the output of `program` that is the height. The world must pass `checkVoxelWorld` and the options `checkFieldOptions`. */
  ChunkField(jobs::JobSystem &jobs, std::shared_ptr<gen::Program const> program, std::size_t entry, VoxelWorld const &world, FieldOptions options = {});

  /**
   * @brief Move the camera to `position` (metres from the planet's centre, in the body frame's axes) in frame `frame` (from 1, never going back): make the wanted set if the camera moved, take the
   * finished chunks within `budget` (the first column always), ask for the missing ones, nearest first, and drop what is too far or over the memory budget. `built()` and `evicted()` are what this
   * call changed.
   */
  void update(glm::dvec3 const &position, std::uint64_t frame, jobs::Budget budget = jobs::Budget::unlimited());

  /** @brief The chunks the last `update` took, in the order they finished, **handed out once** (a chunk that was already resident and arrives again replaces the old: it is listed here and not in `evicted()`). */
  std::span<ChunkBuilt const> built() const noexcept { return built_; }
  /** @brief The chunks the last `update` dropped, handed out once (the ones `edited` dropped since the update before are here too). */
  std::span<ChunkKey const> evicted() const noexcept { return evicted_; }

  bool contains(ChunkKey key) const { return resident_.contains(key); }
  std::optional<ChunkInfo> info(ChunkKey key) const;
  /** @brief The resident chunks, sorted by key. */
  std::vector<ChunkKey> resident() const;
  /** @brief The wanted chunks in the order they are asked for (columns nearest first, a column's chunks nearest first), as of the last selection. */
  std::span<ChunkKey const> wanted() const noexcept { return wanted_; }

  /**
   * @brief Tell the field the overlay has changed (ADR 018): `snapshot` is the overlay now (the streamer makes every column submitted from now on with it) and `changed` the chunks that may now differ
   * (`EditChange::chunks`). Owner thread, between two `update`s.
   */
  void edited(std::shared_ptr<EditSnapshot const> snapshot, std::span<ChunkKey const> changed);

  /** @brief Whether the wanted set is made, every chunk of it is resident and fresh, and no column is out. */
  bool settled() const noexcept;

  /** @brief Wait for the columns that are out and take them all, as `update` would with no budget: for tests and for a program that closes. */
  void waitIdle();

  FieldStats stats() const;
  ChunkStreamStats streamStats() const { return streamer_.stats(); }
  FieldOptions const &options() const noexcept { return options_; }
  VoxelWorld const &world() const noexcept { return streamer_.world(); }

  /** @brief The centre of a chunk in the body frame, metres from the planet's centre: where distances to it are taken. */
  glm::dvec3 chunkCentre(ChunkKey key) const noexcept;

private:
  struct Entry {
    ChunkInfo info;
    std::uint64_t frame = 0;
  };
  enum class Reason { Distance, Budget, Stale };

  void select(glm::dvec3 const &position, std::uint64_t frame);
  void takeFinished(std::uint64_t frame, jobs::Budget budget);
  void request();
  bool kept(ChunkKey key, glm::dvec3 const &position) const;
  bool isWanted(ChunkKey key) const;
  void drop(ChunkKey key, Reason reason);
  void evictByDistance(glm::dvec3 const &position);
  void evictByBudget(std::uint64_t frame);

  ChunkStreamer streamer_;
  FieldOptions options_;
  std::thread::id owner_;
  std::vector<ChunkKey> wanted_;
  /** The same keys in `ChunkKey` order, for membership. */
  std::vector<ChunkKey> wantedSorted_;
  std::map<ChunkKey, Entry> resident_;
  /** The revision a chunk must be made with at least, for the chunks an edit changed that are resident or in flight. */
  std::map<ChunkKey, std::uint64_t> needed_;
  std::uint64_t residentBytes_ = 0;
  glm::dvec3 selectedAt_{0.0};
  glm::dvec3 camera_{0.0};
  bool selected_ = false;
  std::uint64_t lastFrame_ = 0;
  /** The first index of `wanted_` that may be missing: everything before it is resident. */
  std::size_t firstMissing_ = 0;
  bool needScan_ = true;
  std::vector<ChunkBuilt> built_;
  std::vector<ChunkKey> evicted_;
  /** What `edited` dropped between two updates: handed out by the next `update`, which would otherwise clear it unseen. */
  std::vector<ChunkKey> deferredEvicted_;
  FieldStats stats_;
};

} // namespace planet
