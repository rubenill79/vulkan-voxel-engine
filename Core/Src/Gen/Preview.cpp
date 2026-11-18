#include "Gen/Preview.hpp"

#include <algorithm>

#include "Assert/Assert.hpp"

namespace gen {

/** What the jobs hand to the owner thread: the finished results, under a lock that only a push and a swap take. */
struct TileService::Shared {
  std::mutex mutex;
  std::vector<TileResult> finished;
};

/**
 * One request: everything its jobs need, held by the jobs and by the service. The service keeps it until the group is done (a job's captures are destroyed
 * before the job counts as finished, so a group that is done has no job that holds this), and only then lets go: the group is a member, and a group must not
 * be destroyed with jobs pending.
 */
struct TileService::Active {
  std::uint64_t stamp = 0;
  std::shared_ptr<Generator const> generator;
  TileRequest request;
  TileFinish finish;
  std::shared_ptr<TileSamples> samples;
  std::shared_ptr<Shared> shared;
  std::size_t pieces = 0;
  /** Pieces that have not finished: the one that takes it to zero makes the product. */
  std::atomic<std::size_t> remaining{0};
  /** Pieces that ran (a cancelled one that was still queued never does). */
  std::atomic<std::size_t> run{0};
  /** Whether a result was put where `collect` looks. */
  std::atomic<bool> published{false};
  jobs::JobGroup group;
};

TileService::TileService(jobs::JobSystem &jobs, TileServiceOptions options)
    : jobs_(jobs), options_(options), owner_(std::this_thread::get_id()), shared_(std::make_shared<Shared>()) {
  options_.rowsPerPiece = std::max<std::size_t>(options_.rowsPerPiece, 1);
}

TileService::~TileService() {
  for (std::shared_ptr<Active> const &active : inFlight_) {
    active->group.cancel();
  }
  for (std::shared_ptr<Active> const &active : inFlight_) {
    jobs_.wait(active->group);
  }
}

std::expected<std::uint64_t, std::string> TileService::request(std::shared_ptr<Generator const> generator, TileRequest const &tile, TileFinish finish) {
  ENGINE_ASSERT(std::this_thread::get_id() == owner_, "a tile service belongs to the thread that made it");
  if (!generator) {
    return std::unexpected("there is no generator to make a tile of");
  }
  if (std::optional<std::string> const problem = checkTile(tile)) {
    return std::unexpected(*problem);
  }

  auto active = std::make_shared<Active>();
  active->stamp = latest_ + 1;
  active->generator = std::move(generator);
  active->request = tile;
  active->finish = std::move(finish);
  active->shared = shared_;
  active->samples = std::make_shared<TileSamples>();
  active->samples->request = tile;
  active->samples->heights.resize(static_cast<std::size_t>(tile.count) * tile.count);
  std::size_t const rowsPerPiece = options_.rowsPerPiece;
  active->pieces = (static_cast<std::size_t>(tile.count) + rowsPerPiece - 1) / rowsPerPiece;
  active->remaining.store(active->pieces, std::memory_order_relaxed);

  // The next request makes the previous ones' queued work pointless: drop it. What runs finishes (a piece is short), and the request is freed when its group is done.
  for (std::shared_ptr<Active> const &older : inFlight_) {
    older->group.cancel();
  }
  latest_ = active->stamp;
  ++stats_.requested;
  inFlight_.push_back(active);

  for (std::size_t first = 0; first < tile.count; first += rowsPerPiece) {
    std::size_t const last = std::min<std::size_t>(first + rowsPerPiece, tile.count);
    jobs_.submit(
        active->group,
        [active, first, last]() noexcept {
          TileSamples &samples = *active->samples;
          std::size_t const columns = samples.request.count;
          sampleTileRows(*active->generator, active->request, first, last, std::span<float>(samples.heights).subspan(first * columns, (last - first) * columns));
          active->run.fetch_add(1, std::memory_order_relaxed);
          // The last piece to finish sees every other piece's rows (the release on each decrement, the acquire here) and makes the product.
          if (active->remaining.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            complete(*active);
          }
        },
        options_.priority, "tile rows");
  }
  return active->stamp;
}

void TileService::complete(Active &active) {
  // Superseded while its last piece ran: nobody wants it, and the product (a mesh) is the expensive part.
  if (active.group.cancelled()) {
    return;
  }
  TileProduct product;
  if (active.finish) {
    product = active.finish(*active.samples, active.group);
  }
  if (active.group.cancelled()) {
    return;
  }
  active.published.store(true, std::memory_order_relaxed);
  std::lock_guard const lock(active.shared->mutex);
  active.shared->finished.push_back(TileResult{active.stamp, active.samples, std::move(product)});
}

std::optional<TileResult> TileService::collect(jobs::Budget budget) {
  ENGINE_ASSERT(std::this_thread::get_id() == owner_, "a tile service belongs to the thread that made it");
  std::vector<TileResult> finished;
  {
    std::lock_guard const lock(shared_->mutex);
    finished.swap(shared_->finished);
  }
  std::optional<TileResult> installed;
  for (TileResult &result : finished) {
    if (result.stamp == latest_ && !installed) {
      installed = std::move(result);
    } else {
      ++stats_.staleResults;
    }
  }
  std::size_t items = 0;
  if (installed) {
    ++stats_.installed;
    ++items;
  }
  // Free the requests whose jobs have finished, oldest first, as many as the budget allows (the first item of the call is always done).
  for (std::size_t i = 0; i < inFlight_.size() && budget.allowsItem(items);) {
    if (inFlight_[i]->group.isDone()) {
      reap(*inFlight_[i]);
      inFlight_.erase(inFlight_.begin() + static_cast<std::ptrdiff_t>(i));
      ++items;
    } else {
      ++i;
    }
  }
  return installed;
}

void TileService::reap(Active &active) {
  // Done already: this returns at once, and clears a cancel that nobody has waited for.
  jobs_.wait(active.group);
  std::size_t const run = active.run.load(std::memory_order_relaxed);
  stats_.piecesRun += run;
  stats_.piecesSkipped += active.pieces - run;
  if (!active.published.load(std::memory_order_relaxed)) {
    ++stats_.cancelledRequests;
  }
}

void TileService::waitIdle() {
  ENGINE_ASSERT(std::this_thread::get_id() == owner_, "a tile service belongs to the thread that made it");
  for (std::shared_ptr<Active> const &active : inFlight_) {
    jobs_.wait(active->group);
  }
}

TileServiceStats TileService::stats() const {
  TileServiceStats result = stats_;
  result.inFlight = inFlight_.size();
  return result;
}

} // namespace gen
