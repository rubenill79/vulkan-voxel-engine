#include "Planet/ChunkField.hpp"

#include <algorithm>
#include <cmath>
#include <format>

#include "Assert/Assert.hpp"

namespace planet {

namespace {

/** The radius of a sphere around a chunk's centre that holds the whole chunk: half the diagonal of 32 cells of 1 m (27.7 m) with room for cells up to 1.5 m far from home. */
constexpr double chunkBoundRadius = 42.0;

constexpr double largestLoadRadius = 1024.0;

} // namespace

std::optional<std::string> checkFieldOptions(FieldOptions const &options) {
  if (!std::isfinite(options.loadRadius) || options.loadRadius <= 0.0 || options.loadRadius > largestLoadRadius) {
    return std::format("the load radius must be above 0 and at most {} m (it is {})", largestLoadRadius, options.loadRadius);
  }
  if (!std::isfinite(options.keepMargin) || options.keepMargin < 0.0 || options.keepMargin > largestLoadRadius) {
    return std::format("the keep margin must be from 0 to {} m (it is {})", largestLoadRadius, options.keepMargin);
  }
  if (!std::isfinite(options.reselectDistance) || options.reselectDistance <= 0.0 || options.reselectDistance > options.loadRadius) {
    return std::format("the reselect distance must be above 0 and at most the load radius, {} m (it is {})", options.loadRadius, options.reselectDistance);
  }
  if (options.maxRequest < 1 || options.maxRequest > 65536) {
    return std::format("the most chunks asked for at once must be from 1 to 65536 (it is {})", options.maxRequest);
  }
  return std::nullopt;
}

ChunkField::ChunkField(jobs::JobSystem &jobs, std::shared_ptr<gen::Program const> program, std::size_t entry, VoxelWorld const &world, FieldOptions options)
    : streamer_(jobs, std::move(program), entry, world, options.stream), options_(options), owner_(std::this_thread::get_id()) {
  ENGINE_CHECK(!checkFieldOptions(options_), "the field's options pass checkFieldOptions");
}

glm::dvec3 ChunkField::chunkCentre(ChunkKey key) const noexcept {
  constexpr std::int64_t size = chunkCells;
  constexpr std::int64_t half = chunkCells / 2;
  Cell const middle{key.face, static_cast<std::int32_t>(key.ci * size + half), static_cast<std::int32_t>(key.cj * size + half), static_cast<std::int32_t>(key.ck * size + half)};
  return cellCentre(streamer_.world().lattice, middle);
}

bool ChunkField::isWanted(ChunkKey key) const { return std::binary_search(wantedSorted_.begin(), wantedSorted_.end(), key); }

bool ChunkField::kept(ChunkKey key, glm::dvec3 const &position) const {
  if (isWanted(key)) {
    return true;
  }
  return glm::length(chunkCentre(key) - position) - chunkBoundRadius <= options_.loadRadius + options_.keepMargin;
}

void ChunkField::select(glm::dvec3 const &position, std::uint64_t frame) {
  ++stats_.selections;
  std::vector<ChunkKey> const around = chunksAround(streamer_.world().lattice, position, options_.loadRadius);
  wantedSorted_ = around; // `chunksAround` is sorted by key
  struct Item {
    double distance;
    ChunkKey key;
  };
  std::vector<Item> items;
  items.reserve(around.size());
  for (ChunkKey const key : around) {
    items.push_back({glm::length(chunkCentre(key) - position), key});
  }
  // The order is by column, because a column is one job and one sampling of the surface: its chunks asked for together are made from one sampling, and asked for in several scans they would be
  // sampled again each time (measured: 3.7 samplings of a column when the order was chunk by chunk). `around` is sorted by key, so a column is a run of it.
  struct Run {
    double nearest;
    std::size_t begin;
    std::size_t end;
  };
  std::vector<Run> runs;
  for (std::size_t at = 0; at < items.size();) {
    Run run{items[at].distance, at, at + 1};
    while (run.end < items.size() && columnOf(items[run.end].key) == columnOf(items[at].key)) {
      run.nearest = std::min(run.nearest, items[run.end].distance);
      ++run.end;
    }
    runs.push_back(run);
    at = run.end;
  }
  std::stable_sort(runs.begin(), runs.end(), [&items](Run const &a, Run const &b) { return a.nearest != b.nearest ? a.nearest < b.nearest : items[a.begin].key < items[b.begin].key; });
  wanted_.clear();
  wanted_.reserve(items.size());
  for (Run const &run : runs) {
    auto const first = items.begin() + static_cast<std::ptrdiff_t>(run.begin);
    auto const last = items.begin() + static_cast<std::ptrdiff_t>(run.end);
    std::stable_sort(first, last, [](Item const &a, Item const &b) { return a.distance != b.distance ? a.distance < b.distance : a.key < b.key; });
    for (auto item = first; item != last; ++item) {
      wanted_.push_back(item->key);
      if (auto const at = resident_.find(item->key); at != resident_.end()) {
        at->second.frame = std::max(at->second.frame, frame); // the wanted are the most recently used
      }
    }
  }
  selectedAt_ = position;
  selected_ = true;
  firstMissing_ = 0;
  needScan_ = true;
}

void ChunkField::drop(ChunkKey key, Reason reason) {
  auto const at = resident_.find(key);
  if (at == resident_.end()) {
    return;
  }
  residentBytes_ -= at->second.info.bytes;
  resident_.erase(at);
  needed_.erase(key); // asked for again, it is made with the overlay as it is then
  (reason == Reason::Stale ? deferredEvicted_ : evicted_).push_back(key);
  ++(reason == Reason::Budget ? stats_.evictedByBudget : reason == Reason::Stale ? stats_.evictedStale : stats_.evictedByDistance);
}

void ChunkField::evictByDistance(glm::dvec3 const &position) {
  std::vector<ChunkKey> far;
  for (auto const &[key, entry] : resident_) {
    if (!kept(key, position)) {
      far.push_back(key);
    }
  }
  for (ChunkKey const key : far) {
    drop(key, Reason::Distance);
  }
}

void ChunkField::takeFinished(std::uint64_t frame, jobs::Budget budget) {
  std::vector<ChunkBuilt> finished;
  streamer_.collect(finished, budget);
  if (!finished.empty()) {
    needScan_ = true;
  }
  for (ChunkBuilt &chunk : finished) {
    if (!kept(chunk.key, camera_)) {
      ++stats_.discarded; // it was wanted when its column was asked for, and the camera has gone since
      needed_.erase(chunk.key);
      continue;
    }
    if (auto const need = needed_.find(chunk.key); need != needed_.end()) {
      if (chunk.editRevision < need->second) {
        ++stats_.staleDiscarded; // its job began before an edit that changes it: asked for again
        needScan_ = true;
        continue;
      }
      needed_.erase(need);
    }
    Entry entry;
    entry.info.kind = chunk.kind;
    entry.info.faces = chunk.mesh ? chunk.mesh->faces : 0;
    entry.info.bytes = chunk.mesh ? meshBytes(*chunk.mesh) : 0;
    entry.frame = frame;
    if (auto const old = resident_.find(chunk.key); old != resident_.end()) {
      residentBytes_ -= old->second.info.bytes;
      old->second = entry;
    } else {
      resident_.emplace(chunk.key, entry);
    }
    residentBytes_ += entry.info.bytes;
    ++stats_.built;
    built_.push_back(std::move(chunk));
  }
}

void ChunkField::evictByBudget(std::uint64_t frame) {
  if (residentBytes_ <= options_.budgetBytes) {
    stats_.overBudget = false;
    return;
  }
  struct Candidate {
    std::uint64_t frame;
    ChunkKey key;
  };
  std::vector<Candidate> candidates;
  for (auto const &[key, entry] : resident_) {
    if (entry.frame < frame && !isWanted(key)) {
      candidates.push_back({entry.frame, key});
    }
  }
  std::stable_sort(candidates.begin(), candidates.end(), [](Candidate const &a, Candidate const &b) { return a.frame != b.frame ? a.frame < b.frame : a.key < b.key; });
  for (Candidate const &candidate : candidates) {
    if (residentBytes_ <= options_.budgetBytes) {
      break;
    }
    drop(candidate.key, Reason::Budget);
  }
  stats_.overBudget = residentBytes_ > options_.budgetBytes;
}

void ChunkField::request() {
  ++stats_.scans;
  std::vector<ChunkKey> missing;
  std::size_t first = wanted_.size();
  for (std::size_t at = firstMissing_; at < wanted_.size() && missing.size() < options_.maxRequest; ++at) {
    if (auto const have = resident_.find(wanted_[at]); have != resident_.end() && !have->second.info.stale) {
      continue;
    }
    if (missing.empty()) {
      first = at;
    }
    missing.push_back(wanted_[at]);
  }
  firstMissing_ = first;
  needScan_ = false;
  streamer_.want(missing);
}

void ChunkField::update(glm::dvec3 const &position, std::uint64_t frame, jobs::Budget budget) {
  ENGINE_ASSERT(owner_ == std::this_thread::get_id(), "the field belongs to the thread that made it");
  ENGINE_ASSERT(frame >= 1 && frame >= lastFrame_, "frames start at 1 and never go back");
  lastFrame_ = std::max(frame, lastFrame_);
  built_.clear();
  evicted_ = std::move(deferredEvicted_);
  deferredEvicted_.clear();
  camera_ = position;
  if (!selected_ || glm::length(position - selectedAt_) >= options_.reselectDistance) {
    select(position, frame);
    evictByDistance(position);
  }
  takeFinished(frame, budget);
  evictByBudget(frame);
  if (needScan_) {
    request();
  }
}

void ChunkField::edited(std::shared_ptr<EditSnapshot const> snapshot, std::span<ChunkKey const> changed) {
  ENGINE_ASSERT(owner_ == std::this_thread::get_id(), "the field belongs to the thread that made it");
  std::uint64_t const revision = snapshot ? snapshot->revision() : 0;
  streamer_.setEdits(std::move(snapshot));
  for (ChunkKey const key : changed) {
    auto const at = resident_.find(key);
    if (at == resident_.end() && !streamer_.inFlight(columnOf(key))) {
      continue; // nothing of it is held or on its way: it is made with the overlay as it is, when it is asked for
    }
    std::uint64_t &need = needed_[key];
    need = std::max(need, revision);
    if (at == resident_.end()) {
      continue;
    }
    if (!isWanted(key)) {
      drop(key, Reason::Stale); // kept only by the margin: a stale mesh there is wrong, and cheap to make again
      continue;
    }
    at->second.info.stale = true;
  }
  needScan_ = true;
  firstMissing_ = 0;
}

void ChunkField::waitIdle() { streamer_.waitIdle(); }

bool ChunkField::settled() const noexcept { return selected_ && !needScan_ && firstMissing_ == wanted_.size() && streamer_.stats().inFlight == 0; }

std::optional<ChunkInfo> ChunkField::info(ChunkKey key) const {
  auto const at = resident_.find(key);
  if (at == resident_.end()) {
    return std::nullopt;
  }
  return at->second.info;
}

std::vector<ChunkKey> ChunkField::resident() const {
  std::vector<ChunkKey> keys;
  keys.reserve(resident_.size());
  for (auto const &[key, entry] : resident_) {
    keys.push_back(key);
  }
  return keys;
}

FieldStats ChunkField::stats() const {
  FieldStats result = stats_;
  result.wanted = wanted_.size();
  result.resident = resident_.size();
  result.stale = static_cast<std::size_t>(std::count_if(resident_.begin(), resident_.end(), [](auto const &item) { return item.second.info.stale; }));
  result.residentBytes = residentBytes_;
  result.missing = static_cast<std::size_t>(std::count_if(wanted_.begin(), wanted_.end(), [this](ChunkKey key) { return !resident_.contains(key); }));
  result.columnsInFlight = streamer_.stats().inFlight;
  return result;
}

} // namespace planet
