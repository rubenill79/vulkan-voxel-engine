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
        [shared = shared_, flag, program = program_, entry = entry_, shape = shape_, key]() noexcept {
          Done done;
          done.key = key;
          if (flag->cancelled.load(std::memory_order_relaxed)) {
            done.skipped = true;
          } else {
            double const begin = static_cast<double>(profiler::now());
            memory::ScratchScope scratch;
            TileSamples const samples = sampleTile(*program, entry, shape, key);
            if (flag->cancelled.load(std::memory_order_relaxed)) {
              // The samples are made; the mesh is the dearer half, so a tile that was dropped meanwhile does not pay for it.
              done.skipped = true;
            } else {
              done.built.key = key;
              done.built.relief = Relief{samples.lowest, samples.highest};
              done.built.mesh = std::make_shared<TileMeshData const>(buildTileMesh(shape, samples));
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
    if (at != pending_.end()) {
      pending_.erase(at);
    }
    if (item.skipped) {
      ++stats_.skipped;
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
