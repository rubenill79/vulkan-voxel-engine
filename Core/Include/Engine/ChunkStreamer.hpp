#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtx/hash.hpp>

#include "Engine/Chunk.hpp"
#include "Engine/ThreadPool.hpp"
#include "Engine/World.hpp"

/**
 * @brief What the streamer is doing, for the debug overlay.
 */
struct StreamingStats {
  /** @brief Columns of chunks that are loaded. */
  std::size_t loadedColumns = 0;
  /** @brief Columns being generated, or generated and waiting to be added to the world. */
  std::size_t generatingColumns = 0;
  /** @brief How many chunks around the camera are meshed and drawn. */
  int viewRadius = 0;
};

/**
 * @brief Keeps the chunks around a point loaded, so that the world can be as big as you like.
 *
 * Each frame it looks at which columns of chunks (a chunk position on the ground plane, all layers) are within
 * the view distance of the focus point, asks a generator function on worker threads for the missing ones,
 * nearest first, and adds the finished ones to the world; columns that are far behind are removed. The
 * terrain never has to exist as a whole: the generator only has to be able to make any column on demand.
 * Edited chunks are kept by the world when their column goes and come back with it (see World::removeColumn()).
 *
 * It loads one ring of columns beyond the view distance, because a chunk can only be meshed once the columns
 * around it are loaded (see World::setStreaming()); the outer ring itself is never drawn.
 */
class ChunkStreamer {
public:
  /**
   * @brief Makes the chunks of one column: one entry per layer, from the bottom, empty for a chunk that would
   * have no blocks. It is called from worker threads, several at once, so it must not touch anything that
   * changes.
   */
  using Generator = std::function<std::vector<std::optional<Chunk>>(glm::ivec2 column)>;

  /**
   * @brief Create a streamer; it does nothing until a generator is set.
   * @param world The world to fill (must outlive the streamer).
   * @param workers The threads that generate columns, as background jobs (must outlive the streamer, or at least
   * be stopped before it is destroyed, since the jobs they run use the streamer).
   */
  ChunkStreamer(World &world, ThreadPool &workers);

  ChunkStreamer(ChunkStreamer const &) = delete;
  ChunkStreamer &operator=(ChunkStreamer const &) = delete;

  /**
   * @brief Set the terrain generator, and forget everything about what was loaded. Turns the world's streaming
   * mode on. Set it while the world has no generated chunks (at startup, or right after a saved world was
   * loaded), or chunks made by the old generator stay until they scroll away.
   * @param newGenerator The generator.
   * @param newLayers How many chunks tall the generated terrain is.
   */
  void setGenerator(Generator newGenerator, int newLayers);

  /**
   * @brief Set how far around the focus chunks are meshed and drawn.
   * @param chunks The distance in chunks, from 2 to MAX_VIEW_RADIUS.
   */
  void setViewRadius(int chunks);

  /**
   * @brief Get how far around the focus chunks are meshed and drawn.
   * @return The distance in chunks.
   */
  int getViewRadius() const { return viewRadius; }

  /**
   * @brief Load and unload columns around a point: call once a frame.
   *
   * The work is spread over frames: it stops when the budget is used up (after at least one column), and picks
   * up again next frame. While the focus stays in one column and nothing is left over, a call does next to
   * nothing.
   * @param focus The point in world coordinates, e.g. what the camera looks at.
   * @param budgetMs About how long the call may take, in milliseconds.
   */
  void update(glm::vec3 const &focus, float budgetMs);

  /**
   * @brief Get what the streamer is doing.
   * @return The statistics.
   */
  StreamingStats getStats() const;

  /** @brief The largest view distance that can be set, in chunks. */
  static constexpr int MAX_VIEW_RADIUS = 96;

private:
  enum class State : uint8_t { Requested, Loaded };

  struct Result {
    glm::ivec2 column;
    uint32_t epoch;
    std::vector<std::optional<Chunk>> chunks;
  };

  World &world;
  Generator generator;
  int layers = 1;
  int viewRadius = 24;

  std::unordered_map<glm::ivec2, State> columns;
  // Column offsets from the focus, nearest first, out to the largest radius; built once.
  std::vector<glm::ivec2> offsets;
  std::vector<int> offsetDistancesSquared;

  // What the last scans covered, so that the columns aren't walked again each frame for nothing: a scan for
  // missing columns resumes at requestCursor (into `offsets`) while requestBacklog says it was cut short, and
  // a scan for columns to unload repeats while unloadBacklog says it was. Moving to another column or changing
  // the view distance starts both over.
  glm::ivec2 scannedFocus{0};
  int scannedRadius = -1;
  std::size_t requestCursor = 0;
  bool requestBacklog = true;
  bool unloadBacklog = true;

  // Generation jobs that were started but whose result hasn't been added or dropped yet.
  std::size_t inFlight = 0;
  std::size_t maxInFlight;
  // How many of `columns` are still Requested (the rest are Loaded), for getStats().
  std::size_t requestedColumns = 0;
  // Bumped whenever the state is thrown away, so that results of jobs from before it are dropped.
  uint32_t epoch = 0;
  uint32_t seenWorldEpoch = 0;
  std::mutex resultsMutex;
  std::vector<Result> finished;
  std::deque<Result> ready;

  // The jobs on these threads use this streamer, so the threads must be stopped before it is destroyed.
  ThreadPool &workers;

  void reset();
};
