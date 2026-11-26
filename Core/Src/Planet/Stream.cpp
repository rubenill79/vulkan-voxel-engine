#include "Planet/Stream.hpp"

#include <algorithm>
#include <set>

#include "Assert/Assert.hpp"
#include "Memory/Arena.hpp"
#include "Planet/Sampler.hpp"
#include "Profiler/Profiler.hpp"

namespace planet {

TileStreamer::TileStreamer(jobs::JobSystem &jobs, std::shared_ptr<gen::Program const> program, std::size_t entry, Shape const &shape, StreamOptions options)
    : jobs_(jobs), program_(std::move(program)), entry_(entry), shape_(shape), options_(options), owner_(std::this_thread::get_id()), shared_(std::make_shared<Shared>()) {
  ENGINE_CHECK(program_ != nullptr, "a streamer needs a program");
  ENGINE_CHECK(!checkShape(shape_), "the planet's shape passes checkShape");
  options_.maxInFlight = std::max<std::size_t>(options_.maxInFlight, 1);
}

TileStreamer::~TileStreamer() { cancelAllAndWait(); }

std::pair<std::size_t, std::size_t> TileStreamer::want(std::span<TileKey const> keys) {
  ENGINE_ASSERT(owner_ == std::this_thread::get_id(), "the streamer belongs to the thread that made it");
  std::set<TileKey> const wanted(keys.begin(), keys.end());
  for (auto const &[key, flag] : pending_) {
    if (!wanted.contains(key)) {
      flag->cancelled.store(true, std::memory_order_relaxed);
    }
  }
  std::size_t submitted = 0;
  std::size_t refused = 0;
  for (TileKey const key : keys) {
    if (pending_.contains(key)) {
      continue;
    }
    if (checkTileRequest(shape_, key)) {
      ++refused;
      continue;
    }
    if (pending_.size() >= options_.maxInFlight) {
      continue; // counted nowhere: the list is the owner's, and it asks again next frame
    }
    auto flag = std::make_shared<Flag>();
    pending_.emplace(key, flag);
    ++submitted;
    ++stats_.submitted;
    jobs_.submit(
        group_,
        [shared = shared_, flag, program = program_, entry = entry_, shape = shape_, key, summary = summary_]() noexcept {
          Done done;
          done.key = key;
          if (flag->cancelled.load(std::memory_order_relaxed)) {
            done.skipped = true;
          } else {
            double const begin = static_cast<double>(profiler::now());
            memory::ScratchScope scratch;
            TileSamples samples = sampleTile(*program, entry, shape, key);
            // What the voxels' edits do to this tile, if a summary reaches it: a change of height at every sample and a mark for the colour. A tile that none reaches is the sampler's own, untouched.
            std::optional<TileEdits> edits;
            if (summary && !summary->empty()) {
              edits = splatSummary(shape, key, *summary);
              if (edits) {
                applyTileEdits(samples, *edits);
              }
            }
            if (flag->cancelled.load(std::memory_order_relaxed)) {
              // The samples are made; the mesh is the dearer half, so a tile that was dropped meanwhile does not pay for it.
              done.skipped = true;
            } else {
              done.built.key = key;
              done.built.relief = Relief{samples.lowest, samples.highest};
              done.built.mesh = std::make_shared<TileMeshData const>(buildTileMesh(shape, samples, edits ? &*edits : nullptr));
              done.built.editRevision = summary ? summary->revision() : 0;
              done.built.sink = edits ? edits->sink : 0.0f;
              done.microseconds = (static_cast<double>(profiler::now()) - begin) / 1000.0;
            }
          }
          std::scoped_lock const lock(shared->mutex);
          shared->finished.push_back(std::move(done));
        },
        options_.priority, "planet tile");
  }
  return {submitted, refused};
}

std::size_t TileStreamer::collect(std::vector<TileBuilt> &out, jobs::Budget budget) {
  ENGINE_ASSERT(owner_ == std::this_thread::get_id(), "the streamer belongs to the thread that made it");
  std::vector<Done> done;
  {
    std::scoped_lock const lock(shared_->mutex);
    done.swap(shared_->finished);
  }
  std::size_t taken = 0;
  std::size_t handled = 0;
  for (; handled < done.size(); ++handled) {
    // The budget decides how many are taken; the first of a call is always taken, and the skipped ones cost nothing.
    Done &item = done[handled];
    if (!item.skipped && taken > 0 && budget.exhausted()) {
      break;
    }
    auto const at = pending_.find(item.key);
    bool const wasCancelled = at != pending_.end() && at->second->cancelled.load(std::memory_order_relaxed);
    bool const wasStale = at != pending_.end() && at->second->stale;
    if (at != pending_.end()) {
      pending_.erase(at);
    }
    if (item.skipped) {
      ++stats_.skipped;
      continue;
    }
    if (wasStale) {
      ++stats_.staleDiscarded;
      continue;
    }
    ++stats_.built;
    stats_.unwanted += wasCancelled ? 1 : 0;
    stats_.buildMicroseconds += item.microseconds;
    stats_.longestBuildMicroseconds = std::max(stats_.longestBuildMicroseconds, item.microseconds);
    if (relief_.size() >= options_.maxReliefEntries) {
      relief_.clear();
    }
    relief_[item.key] = item.built.relief;
    out.push_back(std::move(item.built));
    ++taken;
  }
  if (handled < done.size()) {
    // What the budget had no time for goes back in front of whatever finished meanwhile.
    std::scoped_lock const lock(shared_->mutex);
    shared_->finished.insert(shared_->finished.begin(), std::make_move_iterator(done.begin() + static_cast<std::ptrdiff_t>(handled)), std::make_move_iterator(done.end()));
  }
  return taken;
}

void TileStreamer::setSummary(std::shared_ptr<EditSummary const> summary, std::span<ColumnKey const> changed) {
  ENGINE_ASSERT(owner_ == std::this_thread::get_id(), "the streamer belongs to the thread that made it");
  summary_ = std::move(summary);
  if (!summary_ || changed.empty()) {
    return;
  }
  for (auto const &[key, flag] : pending_) {
    if (!flag->stale && summaryTouchesTile(shape_, summary_->lattice(), key, changed)) {
      flag->stale = true;
      flag->cancelled.store(true, std::memory_order_relaxed); // a queued job is skipped when its turn comes; one that runs finishes and is dropped at `collect`
    }
  }
}

std::optional<Relief> TileStreamer::relief(TileKey key) const {
  auto const at = relief_.find(key);
  if (at == relief_.end()) {
    return std::nullopt;
  }
  return at->second;
}

void TileStreamer::cancelAllAndWait() {
  for (auto const &[key, flag] : pending_) {
    flag->cancelled.store(true, std::memory_order_relaxed);
  }
  jobs_.wait(group_);
}

void TileStreamer::waitIdle() { jobs_.wait(group_); }

StreamStats TileStreamer::stats() const {
  StreamStats result = stats_;
  result.inFlight = pending_.size();
  result.cancelledInFlight = static_cast<std::size_t>(std::count_if(pending_.begin(), pending_.end(), [](auto const &item) { return item.second->cancelled.load(std::memory_order_relaxed); }));
  result.knownRelief = relief_.size();
  return result;
}

} // namespace planet
