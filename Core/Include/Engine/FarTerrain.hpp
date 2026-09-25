#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtx/hash.hpp>

#include "Engine/Frustum.hpp"
#include "Engine/Material.hpp"
#include "Engine/Mesh.hpp"
#include "Engine/MeshPool.hpp"
#include "Engine/Renderer.hpp"
#include "Engine/ThreadPool.hpp"

/**
 * @brief What the terrain looks like at one place, seen from far away.
 */
struct FarTerrainSample {
  /** @brief The height of the surface, in blocks (the sea's surface where there is sea). */
  float height = 0.0f;
  /** @brief The color of the surface, in linear RGB. */
  glm::vec3 color{1.0f};
  /** @brief The surface mirrors the sky, as the water of the chunks does (see Water). */
  bool reflective = false;
};

/**
 * @brief What the far terrain is doing, for the debug overlay.
 */
struct FarTerrainStats {
  /** @brief Tiles that are built and drawn. */
  std::size_t tiles = 0;
  /** @brief Tiles being built, or built and waiting to be put on the GPU. */
  std::size_t building = 0;
  /** @brief Triangles in the tiles that are built. */
  std::size_t triangles = 0;
};

/**
 * @brief The terrain beyond the chunks: cheap, coarse tiles that reach far past the loaded chunks, so that the
 * horizon is a real horizon.
 *
 * The chunks around the camera are drawn in full detail, which costs generating, meshing, storing and drawing every
 * block of them. Out there nobody can see blocks, so instead the terrain is covered with tiles: square grids of
 * triangles whose corners are the height and color of the terrain (asked from a sampler function, on worker threads).
 * Tiles come in rings that get bigger and coarser with the distance from the focus: every tile has the same number of
 * cells, and each ring's tiles are twice the size of the ring inside it. Only the outermost ring reaches REACH.
 *
 * The tiles are drawn as a backdrop: before the chunks, the coarsest ring first, with the depth buffer cleared after
 * each ring (see DRAW_BACKDROP), so a finer ring, and then the chunks, simply paint over what is under them. That
 * way a tile can overlap the ring inside it, or the chunks, without the surfaces fighting each other, and the seams
 * between rings can't open up into gaps.
 */
class FarTerrain {
public:
  /**
   * @brief Tells what the terrain looks like at a block position. It is called from worker threads, several at once,
   * so it must not touch anything that changes. The positions are multiples of the cell size of the ring asked
   * about, so it is called at the same positions each time.
   */
  using Sampler = std::function<FarTerrainSample(int x, int y)>;

  /** @brief How many rings of tiles there are. */
  static constexpr int LEVELS = 4;
  /** @brief How many cells one edge of a tile has. */
  static constexpr int CELLS = 32;
  /** @brief How big a tile of the innermost ring is, in blocks; each ring's tiles are twice as big. */
  static constexpr int BASE_TILE_SIZE = 128;
  /** @brief How far from the focus the terrain reaches, in blocks. */
  static constexpr float REACH = static_cast<float>(BASE_TILE_SIZE * 4 << (LEVELS - 1));

  /**
   * @brief Create the far terrain; it does nothing until a sampler is set.
   * @param meshPool The pool the tiles' meshes are created in (must outlive it).
   * @param workers The threads that build tiles, as background jobs (must outlive it, or at least be stopped before
   * it is destroyed, since the jobs they run use it).
   */
  FarTerrain(MeshPool &meshPool, ThreadPool &workers);

  FarTerrain(FarTerrain const &) = delete;
  FarTerrain &operator=(FarTerrain const &) = delete;

  /**
   * @brief Set what the terrain looks like, and forget every tile.
   * @param newSampler The sampler.
   * @param newPlainTile The layer of the material's texture that is plain white: the tiles use it, so that their
   * color is the vertex color.
   */
  void setSampler(Sampler newSampler, uint32_t newPlainTile);

  /**
   * @brief Set the material the tiles are drawn with (the one the world's chunks use, so that its texture array has
   * the plain tile).
   * @param newMaterial The material.
   */
  void setMaterial(std::shared_ptr<Material const> newMaterial) { material = std::move(newMaterial); }

  /**
   * @brief Turn the far terrain on or off. Off, it frees its tiles and draws nothing.
   * @param enable True to show it.
   */
  void setEnabled(bool enable) { enabled = enable; }

  /**
   * @brief Get whether the far terrain is on.
   * @return True if it is.
   */
  bool isEnabled() const { return enabled; }

  /**
   * @brief Set how far around the focus tiles are not wanted, because something finer covers the ground there. The engine
   * sets it to 0: tiles cover the ground under the chunks too, which are drawn over them, so that terrain that has not been
   * generated or meshed yet still shows as low-poly terrain instead of the sky.
   * @param blocks The radius, in blocks. Tiles are only built beyond it.
   */
  void setInnerRadius(float blocks) { innerRadius = blocks; }

  /**
   * @brief Build the tiles that are needed around a point and drop the ones that aren't: call once a frame.
   *
   * The work is spread over frames: adding a finished tile to the GPU stops when the budget is used up (after at
   * least one), and picks up again next frame.
   * @param focus The point in world coordinates, e.g. what the camera looks at.
   * @param budgetMs About how long the call may take, in milliseconds.
   */
  void update(glm::vec3 const &focus, float budgetMs);

  /**
   * @brief Add the tiles that could be on screen to a draw list.
   * @param drawList The list to add to.
   * @param frustum What the camera sees, or nullptr to add every tile.
   * @param mirror The reflections of the water: tiles above a mirror's plane and in its view are drawn into it (the same
   * draw item can be in the main pass too). Null draws none.
   * @param waterLevels Told the height of the water surface of the tiles the camera sees, and how much of it there is, so
   * that the next frame's mirrors can be chosen. Null skips it.
   */
  void appendDrawItems(std::vector<DrawItem> &drawList, Frustum const *frustum, MirrorCulling const *mirror = nullptr,
                       WaterLevels *waterLevels = nullptr) const;

  /**
   * @brief Get what the far terrain is doing.
   * @return The statistics.
   */
  FarTerrainStats getStats() const;

private:
  enum class State : uint8_t { Requested, Ready };

  // The height of the water in a tile that has none.
  static constexpr float NO_WATER = -1.0e30f;

  // A tile is named by its position in its ring's grid of tiles (x and y) and its ring (z).
  struct Tile {
    State state = State::Requested;
    std::shared_ptr<Mesh const> mesh;
    MeshRange range;
    glm::vec3 boxMin{0.0f};
    glm::vec3 boxMax{0.0f};
    float waterHeight = NO_WATER;
  };

  struct BuiltTile {
    MeshData mesh;
    float minHeight = 0.0f;
    float maxHeight = 0.0f;
    // The height of its surface that mirrors the sky (the sea), if it has one.
    float waterHeight = NO_WATER;
  };

  struct Result {
    glm::ivec3 key;
    uint32_t epoch;
    BuiltTile tile;
  };

  MeshPool &meshPool;
  std::shared_ptr<Sampler const> sampler;
  uint32_t plainTile = 0;
  std::shared_ptr<Material const> material;
  bool enabled = true;
  float innerRadius = 0.0f;

  std::unordered_map<glm::ivec3, Tile> tiles;
  std::size_t inFlight = 0;
  std::size_t maxInFlight;
  // Bumped whenever the state is thrown away, so that results of jobs from before it are dropped.
  uint32_t epoch = 0;

  // What the last scan covered: it repeats only when the focus or the inner radius moved, or while it was cut short.
  glm::ivec2 scannedFocus{0};
  float scannedRadius = -1.0f;
  bool backlog = true;

  std::mutex resultsMutex;
  std::vector<Result> finished;
  std::deque<Result> ready;

  // The jobs on these threads use this object, so the threads must be stopped before it is destroyed.
  ThreadPool &workers;

  void clear();
  bool isWanted(int level, glm::ivec2 coord, glm::vec2 focus, float margin) const;
  static BuiltTile buildTile(Sampler const &sampler, uint32_t plainTile, int level, glm::ivec2 coord);
};
