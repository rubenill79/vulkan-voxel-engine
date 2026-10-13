#include "Engine/ChunkStreamer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numeric>
#include <utility>

namespace {

// How far beyond the view distance columns are loaded, and how far beyond it they are unloaded. The gap between
// the two keeps a column from being loaded and unloaded over and over while the focus hovers at a boundary.
constexpr int LOAD_MARGIN = 1;
constexpr int UNLOAD_MARGIN = 4;

// The most work done per frame, so that a big change (a jump to a new place) is spread out.
constexpr std::size_t MAX_INSTALLS_PER_FRAME = 32;
constexpr std::size_t MAX_REMOVALS_PER_FRAME = 64;

int distanceSquared(glm::ivec2 const &a, glm::ivec2 const &b) {
  glm::ivec2 d = a - b;
  return d.x * d.x + d.y * d.y;
}

} // namespace

ChunkStreamer::ChunkStreamer(World &world, ThreadPool &workers)
    : world(world), maxInFlight(std::max(8u, workers.getThreadCount() * 4u)), workers(workers) {
  // Every offset within the largest radius (plus the load margin), nearest first.
  constexpr int LIMIT = MAX_VIEW_RADIUS + LOAD_MARGIN;
  for (int y = -LIMIT; y <= LIMIT; ++y) {
    for (int x = -LIMIT; x <= LIMIT; ++x) {
      if (x * x + y * y <= LIMIT * LIMIT) {
        offsets.emplace_back(x, y);
      }
    }
  }
  std::ranges::stable_sort(offsets, [](glm::ivec2 const &a, glm::ivec2 const &b) {
    return a.x * a.x + a.y * a.y < b.x * b.x + b.y * b.y;
  });
  offsetDistancesSquared.reserve(offsets.size());
  for (glm::ivec2 const &offset : offsets) {
    offsetDistancesSquared.push_back(offset.x * offset.x + offset.y * offset.y);
  }
}

void ChunkStreamer::setGenerator(Generator newGenerator, int newLayers) {
  generator = std::move(newGenerator);
  layers = std::max(1, newLayers);
  world.setStreaming(static_cast<bool>(generator));
  world.setVisibilityRange(viewRadius + UNLOAD_MARGIN, layers);
  reset();
  seenWorldEpoch = world.getEpoch();
}

void ChunkStreamer::setViewRadius(int chunks) {
  viewRadius = std::clamp(chunks, 2, MAX_VIEW_RADIUS);
  world.setVisibilityRange(viewRadius + UNLOAD_MARGIN, layers);
}

void ChunkStreamer::reset() {
  // What arrived but wasn't used is dropped; jobs still running hand back a result of the old epoch, which is
  // dropped when it comes.
  columns.clear();
  requestedColumns = 0;
  {
    std::lock_guard lock(resultsMutex);
    inFlight -= finished.size();
    finished.clear();
  }
  inFlight -= ready.size();
  ready.clear();
  ++epoch;

  scannedRadius = -1; // so that the next update scans everything
}

StreamingStats ChunkStreamer::getStats() const {
  return StreamingStats{.loadedColumns = columns.size() - requestedColumns, .generatingColumns = requestedColumns,
                        .viewRadius = viewRadius};
}

void ChunkStreamer::update(glm::vec3 const &focus, float budgetMs) {
  if (!generator) {
    return;
  }
  using Clock = std::chrono::steady_clock;
  auto start = Clock::now();
  auto overBudget = [&] { return std::chrono::duration<float, std::milli>(Clock::now() - start).count() >= budgetMs; };

  if (world.getEpoch() != seenWorldEpoch) {
    // The world was cleared (a save was loaded): nothing that was loaded is there any more.
    reset();
    seenWorldEpoch = world.getEpoch();
  }

  glm::ivec2 focusColumn(static_cast<int>(std::floor(focus.x / CHUNK_SIZE)),
                         static_cast<int>(std::floor(focus.y / CHUNK_SIZE)));
  int unloadRadius = viewRadius + UNLOAD_MARGIN;
  if (focusColumn != scannedFocus || viewRadius != scannedRadius) {
    scannedFocus = focusColumn;
    scannedRadius = viewRadius;
    requestCursor = 0;
    requestBacklog = true;
    unloadBacklog = true;
  }

  // Take what the workers finished, and add some of it to the world (unless it is out of range by now). Adding a
  // column costs main thread time, so it stops when the budget is used up (after the first, so that it can't stall).
  {
    std::lock_guard lock(resultsMutex);
    for (Result &result : finished) {
      ready.push_back(std::move(result));
    }
    finished.clear();
  }
  std::size_t installed = 0;
  while (!ready.empty() && installed < MAX_INSTALLS_PER_FRAME && (installed == 0 || !overBudget())) {
    Result result = std::move(ready.front());
    ready.pop_front();
    --inFlight;
    if (result.epoch != epoch) {
      continue;
    }
    uint32_t const place = columns.find(result.column);
    if (place == ColumnTable::NONE || columns.cell(place).state != State::Requested) {
      continue;
    }
    --requestedColumns;
    if (distanceSquared(result.column, focusColumn) > unloadRadius * unloadRadius) {
      columns.erase(place); // the focus moved on while it was being made
      continue;
    }
    world.installColumn(result.column, layers, std::move(result.chunks));
    columns.markLoaded(place);
    ++installed;
  }

  // Ask for the missing columns, nearest first, as long as the workers aren't already backed up. Nearer offsets
  // that were already asked for are skipped by starting at the cursor.
  if (requestBacklog) {
    int loadRadius = viewRadius + LOAD_MARGIN;
    int loadRadiusSquared = loadRadius * loadRadius;
    bool complete = true;
    std::size_t i = requestCursor;
    for (; i < offsets.size() && offsetDistancesSquared[i] <= loadRadiusSquared; ++i) {
      if (inFlight >= maxInFlight) {
        complete = false;
        break;
      }
      glm::ivec2 column = focusColumn + offsets[i];
      if (columns.find(column) != ColumnTable::NONE) {
        continue;
      }
      // (Another column that has this column's place: the focus jumped, and that one is a long way from it. It is given up now; a result of it that comes is dropped.)
      ColumnTable::Cell const &there = columns.cell(ColumnTable::placeOf(column));
      if (there.used) {
        if (there.state == State::Loaded) {
          world.removeColumn(glm::ivec2(there.x, there.y));
        } else {
          --requestedColumns;
        }
        columns.erase(ColumnTable::placeOf(column));
      }
      columns.insertRequested(column);
      ++requestedColumns;
      ++inFlight;
      workers.submit(
          [this, column, epoch = epoch, generate = generator] {
            std::vector<std::optional<Chunk>> chunks = generate(column);
            std::lock_guard lock(resultsMutex);
            finished.push_back(Result{column, epoch, std::move(chunks)});
          },
          JobPriority::Background, "generate column");
    }
    requestCursor = i;
    requestBacklog = !complete;
  }

  // Drop the columns that are far behind. Ones still being generated stay listed until their result comes.
  if (unloadBacklog) {
    bool complete = true;
    std::size_t removed = 0;
    std::vector<uint32_t> const &loaded = columns.getLoaded();
    for (std::size_t i = 0; i < loaded.size();) {
      uint32_t const place = loaded[i];
      glm::ivec2 const column(columns.cell(place).x, columns.cell(place).y);
      if (distanceSquared(column, focusColumn) > unloadRadius * unloadRadius) {
        if (removed >= MAX_REMOVALS_PER_FRAME || (removed > 0 && overBudget())) {
          complete = false;
          break;
        }
        world.removeColumn(column);
        columns.erase(place); // (the last of the list takes its index: it is looked at next)
        ++removed;
      } else {
        ++i;
      }
    }
    unloadBacklog = !complete;
  }
}
