#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <vector>

#include "Gen/Program.hpp"
#include "Jobs/Budget.hpp"
#include "Jobs/JobSystem.hpp"
#include "Planet/Bounds.hpp"
#include "Planet/Mapping.hpp"
#include "Planet/Mesh.hpp"
#include "Planet/Planet.hpp"

/**
 * @file
 * Tiles made on the job system, nearest first (Docs/adr/015-far-terrain-on-a-sphere.md, section F): the part of streaming that needs no GPU. A job is **one tile**: its
 * samples from the graph and its mesh (about a millisecond at 64 cells, well over the size rule of ADR 007, which is why a tile is not cut into rows as the preview's is).
 * The owner thread says which tiles are missing and most urgent first (`want`), takes the finished ones (`collect`) and puts them where they are used; **the streamer keeps
 * no record of what was handed out**, so a tile whose copy was dropped is made again simply by being wanted again.
 *
 * - **At most `maxInFlight` jobs are out at a time** (submitted and not collected), taken from the front of the wanted list, so the order the jobs start in is the order of
 *   the list (the jobs queue is first in, first out within a priority) and a camera that moves is never behind a long queue.
 * - **A tile that is no longer wanted is cancelled**: one still queued is skipped when its turn comes (a flag, not a run), one that runs finishes and is handed out all the
 *   same (the owner may keep it for later or drop it).
 * - **The range of every tile that was built** (`relief`) is kept for the selection, which needs a tile's samples to bound its sphere long after the mesh is gone.
 * - Everything but the job bodies belongs to the owner thread (`ENGINE_ASSERT`), and the destructor cancels what is queued and waits for what runs.
 */
namespace planet {

/** @brief A finished tile: its range as the graph gave it (before any widening) and its mesh, in a block that outlives the streamer. */
struct TileBuilt {
  TileKey key;
  Relief relief;
  std::shared_ptr<TileMeshData const> mesh;
};

struct StreamOptions {
  /** The most tiles submitted and not yet collected: enough to keep the workers busy between two frames, not so many that the front of the list waits behind the rest. */
  std::size_t maxInFlight = 32;
  jobs::Priority priority = jobs::Priority::Normal;
  /** The most tiles whose range is kept; past it the table is cleared (a tile then bounds its sphere by an ancestor's samples or the planet's range, which is looser, never wrong). */
  std::size_t maxReliefEntries = std::size_t{1} << 20;
};

struct StreamStats {
  /** Tiles submitted, finished and handed out by `collect`, and tiles cancelled before they ran (counted when their turn comes). */
  std::uint64_t submitted = 0;
  std::uint64_t built = 0;
  std::uint64_t skipped = 0;
  /** Finished after the owner stopped wanting them (handed out all the same). */
  std::uint64_t unwanted = 0;
  /** Submitted and not collected now, and how many of them are cancelled. */
  std::size_t inFlight = 0;
  std::size_t cancelledInFlight = 0;
  /** Tiles whose range is known. */
  std::size_t knownRelief = 0;
  /** The time the jobs took to make tiles that were handed out, in total and the longest one, in microseconds. */
  double buildMicroseconds = 0.0;
  double longestBuildMicroseconds = 0.0;
};

class TileStreamer {
public:
  /** @brief `entry` is the output of `program` that is the height (`Program::find`). The shape must pass `checkShape`. */
  TileStreamer(jobs::JobSystem &jobs, std::shared_ptr<gen::Program const> program, std::size_t entry, Shape const &shape, StreamOptions options = {});
  ~TileStreamer();
  TileStreamer(TileStreamer const &) = delete;
  TileStreamer &operator=(TileStreamer const &) = delete;

  /**
   * @brief Say which tiles are wanted, most urgent first. A tile already in flight stays as it is; one in flight that is not in the list is cancelled; one in the list that
   * is not in flight is submitted while there is room (`maxInFlight`). Tiles that `checkTileRequest` refuses are left out and counted in the return's second field.
   * @return How many were submitted now, and how many were refused.
   */
  std::pair<std::size_t, std::size_t> want(std::span<TileKey const> keys);

  /**
   * @brief Move the tiles that have finished into `out`, in the order they finished, within the budget: the first is always taken, so a spent budget still makes progress.
   * Their ranges are put in the table. @return How many were taken.
   */
  std::size_t collect(std::vector<TileBuilt> &out, jobs::Budget budget = jobs::Budget::unlimited());

  /** @brief The range of a tile's own samples, if it was built and collected (not widened: `widenedRelief` and `reliefBound` do that). */
  std::optional<Relief> relief(TileKey key) const;

  /** @brief Whether a job for this tile is out (queued, running, or finished and not collected). */
  bool inFlight(TileKey key) const { return pending_.contains(key); }

  /** @brief Cancel everything that is out and wait until no job runs; the finished ones stay for `collect`. For a program that closes and for tests. */
  void cancelAllAndWait();

  /** @brief Wait for every job that is out to finish (none cancelled): for tests. */
  void waitIdle();

  StreamStats stats() const;
  Shape const &shape() const noexcept { return shape_; }

private:
  struct Flag {
    std::atomic<bool> cancelled{false};
  };
  struct Done {
    TileKey key;
    bool skipped = false;
    TileBuilt built;
    double microseconds = 0.0;
  };
  struct Shared {
    std::mutex mutex;
    std::vector<Done> finished;
  };

  jobs::JobSystem &jobs_;
  std::shared_ptr<gen::Program const> program_;
  std::size_t entry_;
  Shape shape_;
  StreamOptions options_;
  std::thread::id owner_;
  std::shared_ptr<Shared> shared_;
  jobs::JobGroup group_;
  /** The jobs that are out, by tile; the owner's only. */
  std::map<TileKey, std::shared_ptr<Flag>> pending_;
  std::map<TileKey, Relief> relief_;
  StreamStats stats_;
};

} // namespace planet
