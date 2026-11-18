#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "Gen/Generator.hpp"
#include "Gen/Tile.hpp"
#include "Jobs/Budget.hpp"
#include "Jobs/JobSystem.hpp"

/**
 * @file
 * The preview service (Docs/adr/014-generation-graph.md, section E): tiles of the generator regenerated on the job system as the document is edited, the
 * previous request cancelled by the next, only the newest result handed out. `Core` and not `Game`, because it needs the job system and not a GPU; what a
 * tile becomes (a mesh) is made by a function the request carries, on a job, so the owner thread's part is to take the finished thing and swap it in.
 *
 * Every request has a **stamp** (1, 2, 3, ...). A result carries the stamp of the request that made it and is handed out only while that is still the newest
 * request: a result that finishes after a newer request began is dropped and counted, as the asset database does with a stale import. A request's work is a group
 * of jobs, one for each few rows of the tile; the next request cancels the group (ADR 007: what is queued is dropped, what runs finishes), and a request that is
 * no longer wanted is kept until its jobs have all finished and then freed, because a job holds the request's buffers.
 */
namespace gen {

/** @brief What a request's `finish` made from the samples: a mesh, say. Opaque to the service. */
using TileProduct = std::shared_ptr<void const>;

/**
 * @brief Work to do with a tile's samples once they are all in, on the job that finished them (not the owner thread): turn them into a mesh, upload it. It is
 * given the group of the request, to poll `cancelled()` between its steps, and its product is what `collect` hands out. It must not throw, and it must not
 * touch anything the owner thread changes meanwhile.
 */
using TileFinish = std::function<TileProduct(TileSamples const &samples, jobs::JobGroup const &group)>;

/** @brief A finished tile: the request's stamp, its samples and whatever `finish` made. */
struct TileResult {
  std::uint64_t stamp = 0;
  std::shared_ptr<TileSamples const> samples;
  TileProduct product;
};

struct TileServiceOptions {
  /** How many rows of the tile make a job. At 100 ns a sample and 256 samples a row, 4 rows are about 100 microseconds: over the size rule of ADR 007 (about 50). */
  std::size_t rowsPerPiece = 4;
  jobs::Priority priority = jobs::Priority::Normal;
};

/** @brief What the service has done, for a test and an overlay. */
struct TileServiceStats {
  /** Requests accepted. */
  std::uint64_t requested = 0;
  /** Results handed out by `collect`. */
  std::uint64_t installed = 0;
  /** Finished results dropped because a newer request existed. */
  std::uint64_t staleResults = 0;
  /** Requests freed that never finished, because a newer one (or the service's end) cancelled them. */
  std::uint64_t cancelledRequests = 0;
  /** Jobs that ran, and jobs of cancelled requests that never did (counted when the request is freed). */
  std::uint64_t piecesRun = 0;
  std::uint64_t piecesSkipped = 0;
  /** Requests not yet freed: running, finished and waiting for `collect`, or cancelled and waiting for their jobs to finish. */
  std::size_t inFlight = 0;
};

/**
 * @brief Tiles of a generator on a job system. The owner thread (the one that made it) calls everything: `request` when the document's revision moved,
 * `collect` once a frame. The pieces and `finish` run on the pool.
 */
class TileService {
public:
  explicit TileService(jobs::JobSystem &jobs, TileServiceOptions options = {});
  /** @brief Cancels what is queued and waits for what runs. */
  ~TileService();

  TileService(TileService const &) = delete;
  TileService &operator=(TileService const &) = delete;

  /**
   * @brief Ask for a tile of `generator`, cancelling the previous request, and return the request's stamp. The generator is shared: it stays alive until the
   * request's jobs are done, so the owner may compile a new one the next frame. A request that `checkTile` refuses (or a null generator) is the error, and
   * does not cancel anything.
   */
  std::expected<std::uint64_t, std::string> request(std::shared_ptr<Generator const> generator, TileRequest const &request, TileFinish finish = {});

  /**
   * @brief The newest request's result if it has finished since the last call, else nothing; every older finished result is dropped and counted. Then it frees
   * requests whose jobs have all finished, **within the budget**: the first item of a call (the install, or if none the first freed request) is always done, so
   * a budget that is spent still makes progress, and the rest wait for the next call.
   */
  std::optional<TileResult> collect(jobs::Budget budget = jobs::Budget::unlimited());

  /** @brief Wait until every request has finished or been skipped, the newest included (its result stays for `collect`). For a program that closes and for tests. */
  void waitIdle();

  /** @brief The stamp of the newest request, 0 if none. */
  std::uint64_t latestStamp() const noexcept { return latest_; }

  TileServiceStats stats() const;

  /** @brief Hand the service to the calling thread, for a program that made it on one thread and runs it on another. */
  void adoptCurrentThread() noexcept { owner_ = std::this_thread::get_id(); }

private:
  struct Shared;
  struct Active;

  /** The last piece of a request ran: make the product and put the result where `collect` looks. On a pool thread. */
  static void complete(Active &active);
  /** A request whose jobs have all finished: add what it did to the stats. */
  void reap(Active &active);

  jobs::JobSystem &jobs_;
  TileServiceOptions options_;
  std::thread::id owner_;
  std::shared_ptr<Shared> shared_;
  std::vector<std::shared_ptr<Active>> inFlight_;
  std::uint64_t latest_ = 0;
  TileServiceStats stats_;
};

} // namespace gen
