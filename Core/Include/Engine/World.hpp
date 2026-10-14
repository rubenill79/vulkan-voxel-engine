#pragma once

#include <cstddef>
#include <deque>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/hash.hpp>

#include "Engine/BinaryIO.hpp"
#include "Engine/CasterRegion.hpp"
#include "Engine/Chunk.hpp"
#include "Engine/ChunkMesher.hpp"
#include "Engine/ChunkVisibility.hpp"
#include "Engine/Frustum.hpp"
#include "Engine/GpuDraws.hpp"
#include "Engine/Material.hpp"
#include "Engine/Mesh.hpp"
#include "Engine/MeshPool.hpp"
#include "Engine/Mirror.hpp"
#include "Engine/OcclusionBuffer.hpp"
#include "Engine/Ray.hpp"
#include "Engine/Renderer.hpp"
#include "Engine/ThreadPool.hpp"

/**
 * @brief How much the world holds, for the debug overlay and for finding the engine's limits.
 */
struct WorldStats {
  /** @brief Chunks in the world. */
  std::size_t chunks = 0;
  /** @brief Chunks that have a mesh on the GPU (the rest are empty, hidden or not meshed yet). */
  std::size_t meshedChunks = 0;
  /** @brief Chunks waiting to have their mesh (re)built, including the ones being meshed right now. */
  std::size_t pendingChunks = 0;
  /** @brief Chunks being meshed on the worker threads, or meshed but not yet handed to the GPU. */
  std::size_t meshesInFlight = 0;
  /** @brief Columns of chunks that are loaded (see installColumn()). */
  std::size_t loadedColumns = 0;
  /** @brief Edited chunks kept in memory although their column is not loaded, to come back with it. */
  std::size_t editedChunksKept = 0;
  /** @brief Vertices in all the chunk meshes. */
  std::size_t vertices = 0;
  /** @brief Indices in all the chunk meshes (three per triangle). */
  std::size_t indices = 0;
  /** @brief Bytes of vertex and index data the chunk meshes hold on the GPU. */
  std::size_t meshBytes = 0;
};

/**
 * @brief How many chunks World::appendDrawItems() put in a draw list.
 */
struct ChunkDrawCounts {
  /** @brief Chunks the camera can see. */
  std::size_t seen = 0;
  /** @brief Chunks that are drawn into the sun's shadow map (they may cast a shadow into view). */
  std::size_t shadowCasters = 0;
  /**
   * @brief Chunks inside the camera's view that were skipped because nothing can be seen into them from where the camera
   * is (closed-off caves, or the ground under a hill); see World::setCaveCulling().
   */
  std::size_t hidden = 0;
  /**
   * @brief Chunks inside the camera's view that were skipped because they were behind nearer surfaces in a recent frame
   * (the ground over a cave); see World::setOcclusionCulling().
   */
  std::size_t occluded = 0;
  /** @brief What the caves' search did in this call: 0 none, 1 made whole, 2 added to (chunks came), 3 kept as it was (see ChunkVisibility::search()). */
  uint8_t search = 0;
  /**
   * @brief Chunks in the sun's shadow map's reach that were skipped because a recent shadow map showed them behind nearer
   * surfaces, so they could not have changed it; see World::setShadowOcclusionCulling().
   */
  std::size_t shadowOccluded = 0;
};

/**
 * @brief Where a ray hit the world, as found by World::raycast().
 */
struct BlockHit {
  /** @brief The block that was hit, in world coordinates. */
  glm::ivec3 block;
  /**
   * @brief The face that was hit, as the direction it points away from the block. The empty cell in front
   * of the face, where a block could be placed against it, is block + normal. All zero if the ray
   * started inside the block.
   */
  glm::ivec3 normal;
  /** @brief What kind of block it is. */
  BlockId id;
  /** @brief How far along the ray the face was hit. */
  float distance;
};

/**
 * @brief The voxel terrain: a set of chunks, each with its own mesh.
 *
 * Chunks are plain data, not entities. The world hands the renderer one draw item per non-empty
 * chunk; a chunk at chunk coordinate c is drawn at c * CHUNK_SIZE. A chunk's mesh depends on its
 * neighbours (faces between two solid chunks are hidden), so adding or replacing a chunk only marks it
 * and its neighbours dirty.
 *
 * Meshing happens on worker threads: update() copies the blocks a dirty chunk's mesh depends on, hands
 * the copy to a worker, and later picks up the finished geometry and queues it for upload to the GPU. A
 * chunk that changes while its mesh is being built gets built again, and the outdated result is thrown away.
 */
class World {
public:
  /**
   * @brief Create an empty world.
   * @param meshPool The pool chunk meshes are created in (must outlive the world).
   * @param workers The threads that mesh chunks (must outlive the world, or at least be stopped before it is
   * destroyed, since the jobs they run use the world).
   */
  World(MeshPool &meshPool, ThreadPool &workers);

  /**
   * @brief Set how each BlockId looks. Set before update() first meshes any chunk.
   * @param types The block types, indexed by BlockId.
   */
  void setBlockTypes(std::vector<BlockType> types) {
    blockTypes = std::make_shared<std::vector<BlockType> const>(std::move(types));
    swayTiles = {};
    for (BlockType const &type : *blockTypes) {
      if (!type.sways) {
        continue;
      }
      for (uint32_t tile : {type.topTile, type.sideTile, type.bottomTile}) {
        if (tile < 128) {
          swayTiles[tile >> 5] |= 1u << (tile & 31u);
        }
      }
    }
  }

  /**
   * @brief Which tiles (layers of the world's texture) belong to blocks that sway in the wind (BlockType::sways): bit `tile & 31` of word `tile >> 5`. The renderer's
   * vertex shader moves the faces of those tiles that the mesher marked.
   */
  std::array<uint32_t, 4> const &getSwayTiles() const { return swayTiles; }

  /**
   * @brief Set the material every chunk is drawn with. Its texture is an array with one layer per block
   * tile (BlockType::topTile and friends index it), shown once per block face.
   * @param newMaterial The material.
   */
  void setMaterial(std::shared_ptr<Material const> newMaterial) { material = std::move(newMaterial); }

  /**
   * @brief Set where the colors of the land come from, for the blocks that follow them (BlockType::landTint). The chunks that are
   * loaded are meshed again.
   * @param sampler Tells the colors at a block column; called from the threads that mesh the chunks. Empty for none.
   */
  void setLandTint(LandTintSampler sampler);

  /**
   * @brief Add or replace a chunk. Its mesh, and its neighbours' meshes, are rebuilt by update(); a
   * replaced chunk keeps drawing its old mesh until then.
   * @param coord The chunk coordinate.
   * @param chunk The chunk's blocks.
   * @param modified Whether the chunk differs from what a generator would make, so it must be saved and kept
   * when it is unloaded. Chunks set by hand are; see installColumn() for generated ones.
   */
  void setChunk(glm::ivec3 const &coord, Chunk chunk, bool modified = true);

  /**
   * @brief Turn on streaming mode: a chunk is only meshed once the columns all around it are loaded (with
   * installColumn()), so that it isn't meshed again and again as its neighbours arrive one by one. Also, load()
   * keeps a saved world's chunks aside for installColumn() instead of adding them right away.
   * @param enabled True for streaming mode.
   */
  void setStreaming(bool enabled) { streaming = enabled; }

  /**
   * @brief Add the chunks a generator made for one column (a chunk position on the ground plane, all layers).
   * An edited chunk that was kept when the column was unloaded takes the place of the generated one, and so
   * does any edit made before the generated chunks arrived.
   * @param column The column's coordinate.
   * @param layers How many chunks tall the generator's terrain is.
   * @param generated The generated chunks from the bottom; empty entries are chunks with no blocks.
   */
  void installColumn(glm::ivec2 const &column, int layers, std::vector<std::optional<Chunk>> generated);

  /**
   * @brief Unload a column: remove its chunks and meshes. Edited chunks are kept in memory (and in saves) and come
   * back with the column; the rest can be generated again.
   * @param column The column's coordinate.
   */
  void removeColumn(glm::ivec2 const &column);

  /**
   * @brief Check whether a column was installed and not removed.
   * @param column The column's coordinate.
   * @return True if it is loaded (even if it has no chunks in it).
   */
  bool isColumnLoaded(glm::ivec2 const &column) const { return loadedColumns.contains(column); }

  /**
   * @brief Get how many times the world has been cleared, so that whatever tracks what is loaded can tell when
   * that is no longer true.
   * @return The count.
   */
  uint32_t getEpoch() const { return epoch; }

  /**
   * @brief Check whether the chunks cover the ground over a rectangle, so that anything drawn under them there (the far terrain) can't be
   * seen: every column of chunks that the rectangle touches is loaded, and every chunk in those columns has been meshed (a chunk that is
   * meshed again is drawn as it was until then). Only a streaming world can say yes; it reads many chunks, so ask now and then.
   * @param low The rectangle's corner with the smallest x and y, in blocks.
   * @param high The corner with the largest x and y.
   * @return True if it is covered.
   */
  bool chunksMeshedOver(glm::vec2 low, glm::vec2 high) const;

  /**
   * @brief Remove every chunk (and mesh), leaving an empty world. Meshes still being built are thrown away
   * when they arrive.
   */
  void clear();

  /**
   * @brief Write the chunks that were modified (edited, or set by hand), loaded or not, even if the edit emptied
   * them: their position and blocks, run-length compressed. Chunks that a generator made and nobody changed
   * are left out, since the generator makes them again.
   * @param out Where to write.
   */
  void save(BinaryWriter &out) const;

  /**
   * @brief Replace the world with the chunks written by save() (or by an older version that wrote every
   * chunk). The data is read and checked first, so if it is damaged the world is left as it was.
   *
   * In streaming mode the chunks are kept aside and appear as their columns are installed.
   * @param in The saved data.
   * @throws std::runtime_error If the data is damaged.
   */
  void load(BinaryReader &in);

  /**
   * @brief Start meshing chunks that were added or changed (edited ones first, then oldest first), and take
   * the meshes the workers have finished and queue them for upload to the GPU.
   * @param maxChunksToApply The most finished meshes to take in this call, so that adding many chunks at
   * once spreads the copying over several frames.
   * @param budgetMs About how long this call may take, in milliseconds: it stops taking meshes when that is
   * used up (but always takes one, so it never stalls), and starting new meshing jobs gets half as much. What is
   * left waits for the next frame, so a burst of chunks can't make one long frame.
   */
  void update(std::size_t maxChunksToApply, float budgetMs);

  /**
   * @brief Get a chunk.
   * @param coord The chunk coordinate.
   * @return The chunk, or nullptr if there is none there.
   */
  Chunk const *getChunk(glm::ivec3 const &coord) const;

  /**
   * @brief Get a block.
   * @param position The block position in world coordinates.
   * @return The block, or BLOCK_AIR if there is no chunk there.
   */
  BlockId getBlock(glm::ivec3 const &position) const;

  /**
   * @brief Change a block, creating its chunk if there is none. The changed chunk (and any neighbour whose
   * border faces it touches) is re-meshed by the next update(), ahead of chunks that are merely waiting
   * to be meshed for the first time.
   * @param position The block position in world coordinates.
   * @param id The new block; BLOCK_AIR removes it.
   * @return True if the block changed, false if it already was that block.
   */
  bool setBlock(glm::ivec3 const &position, BlockId id);

  /**
   * @brief Find the first solid block along a ray.
   * @param ray Where to look from and in which direction.
   * @param maxDistance How far along the ray to look.
   * @param hitFluids Whether fluid blocks (water) count. Left out they are like air: the ray passes through
   * them and hits what is under the water.
   * @return What the ray hit, or nothing if it reached maxDistance first.
   */
  std::optional<BlockHit> raycast(Ray const &ray, float maxDistance, bool hitFluids = false) const;

  /**
   * @brief Get how a kind of block is defined.
   * @param id The block.
   * @return Its entry in the block type table, or nullptr for BLOCK_AIR and ids that have none.
   */
  BlockType const *getBlockType(BlockId id) const {
    return id != BLOCK_AIR && id < blockTypes->size() ? &(*blockTypes)[id] : nullptr;
  }

  /**
   * @brief Check whether a kind of block is a fluid (see BlockType::fluid).
   * @param id The block.
   * @return True for fluids; false for air, solids and unknown ids.
   */
  bool isFluid(BlockId id) const {
    BlockType const *type = getBlockType(id);
    return type && type->fluid;
  }

  /**
   * @brief Check whether a chunk is waiting to have its mesh (re)built.
   * @param coord The chunk coordinate.
   * @return True if the chunk exists and its mesh is out of date (or being rebuilt right now).
   */
  bool isPending(glm::ivec3 const &coord) const {
    auto it = chunks.find(coord);
    return it != chunks.end() && (it->second.dirty || it->second.meshing);
  }

  /**
   * @brief Get how many chunks the world holds.
   * @return The chunk count.
   */
  std::size_t getChunkCount() const { return chunks.size(); }

  /**
   * @brief Get what the world holds; cheap, the totals are kept up to date as meshes are rebuilt.
   * @return The stats.
   */
  WorldStats getStats() const;

  /**
   * @brief Append a draw item for every chunk that has something to draw and could be on screen, or could cast
   * a shadow onto what is.
   * @param drawList The list to append to.
   * @param cameraFrustum What the camera sees; chunks entirely outside it are not drawn in the main pass. Null
   * draws them all.
   * @param sunFrustum What the sun's shadow map covers; chunks inside it are drawn into the shadow map. Null
   * draws none (no shadows).
   * @param eye Where the camera is. With it (and a camera frustum, and streaming mode), chunks that no line of sight
   * from the camera can reach are not drawn in the main pass either; see setCaveCulling(). They still cast shadows.
   * @param occlusion What the camera saw a few frames ago (see Renderer::getOcclusion()). With it, chunks that were hidden
   * behind nearer surfaces are not drawn in the main pass either; see setOcclusionCulling(). Null skips nothing.
   * @param occlusionMargin How much to widen each chunk's box when looking it up in that picture, in parts of the picture,
   * for the camera's movement since (see OcclusionBuffer::motion()).
   * @param shadowOcclusion What the sun's shadow map held a few frames ago (see Renderer::getShadowOcclusion()). With it,
   * chunks that were hidden behind nearer surfaces from the sun are not drawn into the shadow map; see
   * setShadowOcclusionCulling(). Null skips nothing.
   * @param shadowOcclusionMargin The same widening for that picture (see OcclusionBuffer::sunMotion()).
   * @param mirror The reflections of the water: chunks above a mirror's plane, near its center and in its view are drawn into
   * it (the same draw item can be in the main pass too). Null draws none.
   * @param waterLevels Told the height of the water surfaces of the chunks the camera sees, and how much of them there is, so
   * that the next frame's mirrors can be chosen. Null skips it.
   * @param shadowDirections The directions of faces the shadow map's pass draws (see directionsDrawnAlong()); the rest are left
   * out of what a chunk adds to it, when direction culling is on (see setDirectionCulling()).
   * @param sunShadow How the shadow map is fitted this frame. With its outline of what is seen (SunShadow::hullEdges), a chunk
   * that lies outside it is left out of the shadow map: it can shadow nothing that is seen. Null draws every chunk in the map.
   * @param traceDistance With more than 0 and an eye, the opaque faces of every chunk within this many blocks of the eye are marked as what reflection rays can hit and
   * the shadows of lamps are cast by (DrawItem::traced), also those of chunks that are out of the camera's view or hidden: such an item has no pass, it is only for the
   * acceleration structure.
   * @return How many chunks are in each pass.
   *
   * With many chunks the work is shared with the world's worker threads (each takes ranges of the chunks one after another, and the
   * calling thread takes ranges too): the draw list comes out in the same order as if one thread had done it all. Call it from one
   * thread only, and don't change the world while it runs.
   */
  ChunkDrawCounts appendDrawItems(std::vector<DrawItem> &drawList, Frustum const *cameraFrustum,
                                  Frustum const *sunFrustum, std::optional<glm::vec3> const &eye = std::nullopt,
                                  OcclusionBuffer const *occlusion = nullptr, int occlusionMargin = 1,
                                  OcclusionBuffer const *shadowOcclusion = nullptr, int shadowOcclusionMargin = 1,
                                  MirrorCulling const *mirror = nullptr, WaterLevels *waterLevels = nullptr,
                                  uint8_t shadowDirections = ALL_FACE_DIRECTIONS,
                                  SunShadow const *sunShadow = nullptr, float traceDistance = 0.0f, std::vector<RayItem> *rayItems = nullptr) const;

  /**
   * @brief Switch occlusion culling on or off (it starts on). appendDrawItems() skips the chunks that a picture of a recent
   * frame shows were hidden behind nearer surfaces: the ground over a cave, the far side of a hill. It works from the depth
   * of frames already drawn, so a chunk that comes into view from behind something can appear a few frames late.
   * @param enabled True to skip the chunks that were hidden.
   */
  void setOcclusionCulling(bool enabled) { occlusionCulling = enabled; }

  /**
   * @brief Check whether occlusion culling is on.
   * @return True if it is.
   */
  bool isOcclusionCullingEnabled() const { return occlusionCulling; }

  /**
   * @brief Switch the same for the sun's shadow map on or off (it starts on). A chunk that lies behind nearer surfaces as
   * the sun sees it (a cave under the ground) changes nothing in the shadow map, so appendDrawItems() leaves it out. It
   * works from the shadow map of a recent frame, so a chunk the sun starts to see can be missing from the shadows for a
   * few frames.
   * @param enabled True to leave out the chunks that were hidden from the sun.
   */
  void setShadowOcclusionCulling(bool enabled) { shadowOcclusionCulling = enabled; }

  /**
   * @brief Check whether occlusion culling of the shadow map is on.
   * @return True if it is.
   */
  bool isShadowOcclusionCullingEnabled() const { return shadowOcclusionCulling; }

  /**
   * @brief Switch direction culling on or off (it starts on). A chunk's opaque mesh keeps its faces grouped by the direction they
   * look, and appendDrawItems() asks each pass to draw only the groups that look toward its viewer: the faces that look away
   * would be culled after the vertex shader anyway, so this changes nothing on the screen and saves the GPU about half of
   * its triangles.
   * @param enabled True to leave out the faces that look away.
   */
  void setDirectionCulling(bool enabled) { directionCulling = enabled; }

  /**
   * @brief Check whether direction culling is on.
   * @return True if it is.
   */
  bool isDirectionCullingEnabled() const { return directionCulling; }

  /**
   * @brief Switch the outline of what is seen, for the sun's shadow map, on or off (it starts on). The map is fitted to a square
   * around a sphere around what the camera sees, which is a lot more than a view that reaches out in a wedge; a chunk that lies
   * outside the outline of what is seen (along the sun's rays) can shadow nothing that is seen, so appendDrawItems() leaves it
   * out of the map. Nothing on the screen changes.
   * @param enabled True to leave out the chunks that can't shadow anything seen.
   */
  void setShadowOutlineCulling(bool enabled) { shadowOutlineCulling = enabled; }

  /**
   * @brief Check whether the shadow map's outline culling is on.
   * @return True if it is.
   */
  bool isShadowOutlineCullingEnabled() const { return shadowOutlineCulling; }

  /**
   * @brief Switch drawing the nearest chunks first on or off (it starts on). appendDrawItems() puts each chunk in a ring by how
   * far it is from the camera (DrawItem::depthBucket), and the renderer draws the nearest ring first, so that the depth test
   * stops what is behind the ground and the hills in front before it is shaded. Nothing on the screen changes.
   * @param enabled True to draw the nearest first.
   */
  void setNearestFirst(bool enabled) { nearestFirst = enabled; }

  /**
   * @brief Set how far from the camera the plants (BlockType::plant) are drawn: a chunk whose middle is farther than this (and a
   * chunk's width) leaves its plants out of the main pass; 0 leaves them all out. Grass and flowers are many and small, and a couple
   * of hundred blocks away they are a few pixels.
   * @param blocks The distance, in blocks.
   */
  void setPlantDistance(float blocks) { plantDistance = blocks; }

  /**
   * @brief Get how far from the camera the plants are drawn.
   * @return The distance, in blocks.
   */
  float getPlantDistance() const { return plantDistance; }

  /**
   * @brief Set how the chunks dissolve into the far terrain at the edge of the loaded world (see ChunkFade): appendDrawItems() gives
   * the chunks that reach into the dissolving DRAW_MAIN_FADE, and leaves out of the main pass those that lie beyond it. Set it
   * every frame, to where the streaming is centered.
   * @param fade The fade.
   */
  void setChunkFade(ChunkFade const &fade) { chunkFade = fade; }

  /**
   * @brief Let the GPU cull the chunks' opaque meshes and make their draw commands (see GpuDraws), when the frame allows it: the world keeps the GPU's table
   * of the meshes up to date, and appendDrawItems() leaves what the GPU does out of the draw list.
   * @param draws The GPU's side (must outlive the world), or null for none.
   */
  void setGpuDraws(GpuDraws *draws);

  /**
   * @brief Say whether the coming frames can be drawn that way (not while the draws are traced, or in the wireframe view: the CPU makes them then).
   * @param allowed True if they can.
   */
  void setGpuDrawing(bool allowed) { gpuAllowed = allowed; }

  /**
   * @brief Say how far the rays' structures want chunks for the sun's shadows, and whether the shadow map is not drawn. The chunks the GPU draws on its own are given to
   * the structures by the CPU, as items that are not drawn (DrawItem::rayOnly), so that the GPU can keep drawing while rays are traced.
   * @param shadowReach How far from the eye, in blocks, a chunk can cast a shadow that is traced (0: none are traced).
   * @param shadowMapUnused True if the shadow map is not drawn, so the GPU need not make its commands.
   */
  void setRayReach(float shadowReach, bool shadowMapUnused, uint32_t tracedConfig = 0) {
    rayShadowReach = shadowReach;
    shadowMapOff = shadowMapUnused;
    rayTracedConfig = tracedConfig;
  }

  /**
   * @brief Say whether the rays' structures may keep the list of the sun's shadow casters from frame to frame (see CasterRegion). Not while something besides the world's
   * chunks casts a shadow into them (an entity's mesh, which is given every frame and would be lost in a frame that keeps the list).
   * @param allowed True if they may.
   */
  void setRayKeepAllowed(bool allowed) { rayKeepAllowed = allowed; }

  /**
   * @brief Whether the last appendDrawItems() left out the meshes that reflection rays hit (DrawItem::traced) because the structures the rays are traced against
   * hold them already: they are the chunks within the rays' reach of the eye, which are the same from frame to frame while the eye stays in one cell of the world (a
   * chunk's width) and no chunk within that reach changes (one that is farther, streamed in at the edge of the world, does not matter), and going through every chunk to say so
   * again took more time than all the rest of recording the frame. The list that
   * is kept is made for the cell's middle and a reach longer by a cell's half diagonal, so it holds for any eye in the cell. Not while the sun's shadows are traced
   * (what casts them depends on the camera and the sun, and is given every frame).
   * @return True if the draw items have no traced meshes in this frame, because the list of the last frame holds.
   */
  bool isTracedSetKept() const { return tracedKept; }

  /**
   * @brief Say that the structures were made from the traced meshes that the last appendDrawItems() gave, so that the next frames, while nothing changes, may be
   * asked to keep them (isTracedSetKept()).
   */
  void confirmTracedSet(glm::vec3 const &listEye = glm::vec3(0.0f), float listReach2 = std::numeric_limits<float>::infinity()) {
    confirmedKey = pendingKey;
    confirmedRegion = pendingRegion;
    confirmedListEye = listEye;
    confirmedListReach2 = listReach2;
    staleList = false;
  }

  /** @brief Say that the structures do not hold the list the world thought they did: the next appendDrawItems() gives the traced meshes again. */
  void forgetTracedSet() { confirmedKey.valid = false; }

  /**
   * @brief Check the GPU's culling against the CPU's: both cull, the CPU draws, and the commands the GPU makes are compared with the ones the CPU's
   * decisions come to (see GpuDraws).
   * @param on True to check.
   */
  void setGpuCheck(bool on) { gpuCheck = on; }

  /** @brief How many meshes the GPU's table holds (zero when the GPU does not draw the chunks). */
  uint32_t getGpuEntryCount() const { return gpuDraws ? gpuDraws->getUsed() : 0; }

  /**
   * @brief Switch the GPU's culling and drawing of the chunks' opaque meshes on or off (it starts on, when there is a GPU side to it: see setGpuDraws()).
   * Off, the CPU culls every chunk and makes every draw command, as it did before the GPU could.
   * @param enabled True to let the GPU do it.
   */
  void setGpuCulling(bool enabled) { gpuCulling = enabled; }
  bool isGpuCullingEnabled() const { return gpuCulling; }

  /**
   * @brief Check whether the world is streaming (loading the chunks around the camera as it moves) or holds a fixed set.
   * @return True if it is streaming.
   */
  bool isStreaming() const { return streaming; }

  /**
   * @brief Check whether the nearest chunks are drawn first.
   * @return True if they are.
   */
  bool isNearestFirstEnabled() const { return nearestFirst; }

  /**
   * @brief Set how small a group of faces has to be to be drawn anyway when it lies between two that are drawn. Each stretch of
   * indices that is drawn costs the GPU a draw command, and a small group that looks away costs less than one: it is joined to
   * its neighbours instead. Zero never joins; a very large number always does (every chunk is drawn in one piece, or not at all).
   * @param indices A gap of fewer indices than this is drawn.
   */
  void setDirectionRunGap(uint32_t indices) { directionRunGap = indices; }

  /**
   * @brief Get the gap set by setDirectionRunGap().
   * @return The number of indices.
   */
  uint32_t getDirectionRunGap() const { return directionRunGap; }

  /**
   * @brief Tell the world how far around the camera chunks can be loaded, and how tall the terrain is, so that it can
   * keep track of which chunks can be seen into (see setCaveCulling()). The streamer does this; it has to be done
   * before that works.
   * @param radius How many chunks around the camera, on the ground plane, can be loaded.
   * @param layers How many chunks tall the generator's terrain is.
   */
  void setVisibilityRange(int radius, int layers);

  /**
   * @brief Switch cave culling on or off (it starts on). Each chunk knows which of its faces can be seen through to
   * which others, and appendDrawItems() searches outwards from the camera's chunk through those; a chunk it does not
   * reach (a cave with no way in, the rock under a hill) has nothing anyone could see, so it is not drawn. Only in
   * streaming mode, for the terrain's layers.
   * @param enabled True to skip the chunks that can't be seen into.
   */
  void setCaveCulling(bool enabled) { caveCulling = enabled; }


  /**
   * @brief Check whether cave culling is on.
   * @return True if it is.
   */
  bool isCaveCullingEnabled() const { return caveCulling; }

  /**
   * @brief Tell where the water and the ice that the camera could see are, for the reflections (see WaterScreen): every chunk in view that has some,
   * whether the search for what can be seen reaches it or not (the places are a rectangle on the screen, and one that is too big costs only some drawing).
   * @param screen Told the surfaces.
   * @param frustum What the camera sees.
   */
  void addWaterSurfaces(WaterScreen &screen, Frustum const &frustum) const;

  /**
   * @brief Get the box around all the chunks that have a mesh (the ones that can be drawn or cast shadows).
   * @return The box's minimum and maximum corner in world coordinates, or nothing if there are none.
   */
  std::optional<std::pair<glm::vec3, glm::vec3>> getBounds() const;

private:
  static constexpr uint32_t NO_RENDERABLE = UINT32_MAX;

  struct ChunkEntry {
    Chunk chunk;
    // Where the chunk's mesh is in `renderables`, or NO_RENDERABLE if it has none (no visible faces, or
    // not meshed yet).
    uint32_t renderable = NO_RENDERABLE;
    // True while the chunk is waiting in a queue to have its mesh rebuilt.
    bool dirty = false;
    // True while a worker is building its mesh from a copy of its blocks.
    bool meshing = false;
    // Changes with every change that matters to the mesh (numbers are never reused, not even by a chunk that
    // is unloaded and loaded again); a finished mesh is only used if it was started at the chunk's current
    // version.
    uint32_t version = 0;
    // The version the mesh being built (see meshing) was started at.
    uint32_t jobVersion = 0;
    // True if the chunk differs from what a generator would make: it is saved, and kept when unloaded.
    bool modified = false;
    // The see-through space of the chunk in regions (see ChunkMeshes::regions); it is all assumed to be one until the chunk has been
    // meshed.
    ChunkRegions regions = ChunkRegions::unknown();
    // True once a mesh of the chunk has been made (it may have none: no visible faces); the chunk is drawn as it was until the next one is.
    bool meshed = false;
  };

  // A mesh a worker has finished, on its way back to the main thread.
  struct MeshResult {
    glm::ivec3 coord;
    uint32_t version;
    uint32_t epoch;
    ChunkMeshes meshes;
  };

  // What culling a chunk needs, for every drawable chunk each frame: kept in one small contiguous array (24 bytes each), apart from
  // the chunks' 4 KB of voxel data and from what drawing one needs (renderableMeshes), so that walking them all streams through a
  // small block of memory.
  struct Renderable {
    glm::ivec3 coord;
    // The box around the chunk's meshes, from the chunk's origin (the culling tests use it).
    ChunkBounds bounds;
    // The heights of the surfaces that mirror in the chunk (see ChunkMeshes::waterLevels).
    uint32_t waterLevels = 0;

    glm::vec3 origin() const { return glm::vec3(coord * CHUNK_SIZE); }
  };

  // The faces of opaque blocks that look into one region of a chunk's see-through space (see ChunkMeshes::regionParts); the mesh is null if
  // there are none.
  struct RegionPart {
    std::shared_ptr<Mesh const> mesh;
    MeshRange range;
    FaceGroups groups{};
  };

  // The meshes of a chunk: the faces of opaque blocks and of translucent blocks; either can be null, but not both. Where they are is
  // kept beside them, so that a draw list can be built without touching the meshes (an indexCount of zero means there is none).
  // renderableMeshes[i] belongs to renderables[i].
  struct RenderableMeshes {
    std::shared_ptr<Mesh const> opaque;
    std::shared_ptr<Mesh const> translucent;
    std::shared_ptr<Mesh const> plants;
    // The faces of the opaque blocks again, merged for the sun's shadow map (see ChunkMeshes::shadow), which draws this and not `opaque`
    // and `parts`.
    std::shared_ptr<Mesh const> shadow;
    // For a chunk with more than one region of see-through space: what looks into each (the region of that number), apart from
    // `opaque`, which is what looks out of the chunk. Empty for the others.
    std::vector<RegionPart> parts;
    MeshRange opaqueRange;
    MeshRange translucentRange;
    MeshRange plantRange;
    MeshRange shadowRange;
    // The places of the opaque meshes (the faces that look out, each part, the merged shadow mesh) in the GPU's table (see setGpuDraws()), and whether
    // all of them are there: if so the GPU culls and draws them, and the CPU leaves them out of the draw list.
    std::vector<uint32_t> gpuSlots;
    bool gpuCovered = false;
    // How the opaque mesh's indices are grouped by face direction (see ChunkMeshes::opaqueGroups); opaqueRange carries a copy.
    FaceGroups opaqueGroups{};
    // The same for the shadow mesh (see ChunkMeshes::shadowGroups); shadowRange carries a copy.
    FaceGroups shadowGroups{};
  };

  MeshPool &meshPool;
  // Shared with the meshing jobs, which read it on their own threads; replaced, never modified.
  std::shared_ptr<std::vector<BlockType> const> blockTypes = std::make_shared<std::vector<BlockType> const>();
  std::array<uint32_t, 4> swayTiles{};
  // Shared with the meshing jobs in the same way (null: none).
  std::shared_ptr<LandTintSampler const> landTint;
  std::shared_ptr<Material const> material;
  std::unordered_map<glm::ivec3, ChunkEntry> chunks;
  std::vector<Renderable> renderables;
  std::vector<RenderableMeshes> renderableMeshes;
  // The chunks that have water or ice (the heights of their surfaces: see ChunkMeshes::waterLevels), by coordinate: a few of all of them, which
  // addWaterSurfaces() goes over instead of every chunk.
  struct WaterChunk {
    glm::ivec3 coord{0};
    ChunkBounds bounds;
    uint32_t levels = 0;
  };
  std::vector<WaterChunk> waterChunks;                // (contiguous: a sea is thousands of them, and every frame goes over them)
  std::unordered_map<glm::ivec3, uint32_t> waterPlace; // where each one is in waterChunks
  void noteWater(glm::ivec3 const &coord, ChunkBounds const &bounds, uint32_t levels);
  // Chunks to re-mesh: edits go through urgentQueue, which update() empties first. A chunk can be in both;
  // the dirty flag makes sure it is only meshed once.
  std::deque<glm::ivec3> dirtyQueue;
  std::deque<glm::ivec3> urgentQueue;
  std::size_t pendingCount = 0;
  // The box around the drawable chunks, worked out from `renderables` (a small contiguous array) the next time
  // it is needed after chunks were added or removed.
  mutable std::pair<glm::vec3, glm::vec3> cachedBounds;
  mutable bool boundsDirty = true;
  // The lowest and highest layer any chunk was ever put in, so that a whole column can be found or removed.
  int seenMinZ = 0;
  int seenMaxZ = 0;

  // Cave culling: what the chunks around the camera can be seen through (see setCaveCulling()). Searching changes it,
  // although drawing only reads the world.
  mutable ChunkVisibility visibility;
  bool caveCulling = true;
  bool occlusionCulling = true;
  bool shadowOcclusionCulling = true;
  bool directionCulling = true;
  bool nearestFirst = true;
  float plantDistance = 256.0f;
  ChunkFade chunkFade;
  bool shadowOutlineCulling = true;
  // How far around the camera chunks can be loaded (see setVisibilityRange()), in chunks: the rings that chunks are sorted into
  // by distance cover it.
  int visibilityRadius = 0;
  // A gap of fewer indices between two groups of faces that are drawn is drawn too (see setDirectionRunGap()): about the
  // triangles that cost as much as a draw command does.
  uint32_t directionRunGap = 384;

  // Streaming: see setStreaming(). The loaded columns, and the modified chunks of columns that were unloaded.
  bool streaming = false;
  std::unordered_set<glm::ivec2> loadedColumns;
  // How many chunks each loaded column has, and how many of them have been meshed (see chunksMeshedOver()).
  struct ColumnMeshes {
    uint16_t chunks = 0;
    uint16_t meshed = 0;
  };
  std::unordered_map<glm::ivec2, ColumnMeshes> columnMeshes;
  std::unordered_map<glm::ivec3, Chunk> editedChunks;
  uint32_t versionCounter = 0;
  // Running totals over all chunk meshes, for getStats().
  std::size_t meshVertices = 0;
  std::size_t meshIndices = 0;

  // Meshes the workers have finished (guarded by resultsMutex), and the ones the main thread has taken from
  // there but not applied yet. inFlight counts the jobs whose result hasn't been applied or dropped.
  std::mutex resultsMutex;
  std::vector<MeshResult> finished;
  std::deque<MeshResult> ready;
  std::size_t inFlight = 0;
  std::size_t maxInFlight;
  // Counts the times the world was cleared: a mesh started before that belongs to chunks that are gone.
  uint32_t epoch = 0;

  // The jobs on these threads use this world, so the threads must be stopped before the world is destroyed.
  ThreadPool &workers;

  void markDirty(glm::ivec3 const &coord, bool urgent = false);
  void setEntryState(ChunkEntry &entry, bool dirty, bool meshing);
  void insertChunk(glm::ivec3 const &coord, Chunk chunk, bool modified);
  void removeChunk(glm::ivec3 const &coord);
  bool neighbourColumnsLoaded(glm::ivec3 const &coord) const;
  void dispatchMeshing(glm::ivec3 const &coord, ChunkEntry &entry);
  void applyMeshResult(MeshResult &result);
  void setMeshes(glm::ivec3 const &coord, ChunkEntry &entry, ChunkBounds const &bounds, uint32_t waterLevels,
                 RenderableMeshes meshes);

  // The GPU's table of the meshes (see setGpuDraws()).
  GpuDraws *gpuDraws = nullptr;
  bool gpuCulling = true;
  bool gpuEntriesKept = false; // whether the table holds the chunks' meshes (the GPU's drawing is on)
  bool gpuAllowed = true;
  bool gpuCheck = false;
  float rayShadowReach = 0.0f;
  bool shadowMapOff = false;
  bool rayKeepAllowed = true;
  uint32_t rayTracedConfig = 0;
  // What a list of traced meshes was made for (see isTracedSetKept()).
  struct TracedKey {
    glm::ivec3 cell{0};
    float distance = 0.0f;
    // How far from the eye the sun's shadows are traced, when the list holds their casters (zero: it holds none: see CasterRegion).
    float shadowReach = 0.0f;
    uint32_t config = 0;
    uint32_t epoch = 0;
    bool valid = false;
    bool operator==(TracedKey const &other) const {
      return valid && other.valid && cell == other.cell && distance == other.distance && shadowReach == other.shadowReach && config == other.config &&
             epoch == other.epoch;
    }
  };
  mutable TracedKey pendingKey;
  mutable TracedKey confirmedKey;
  // What the casters of the sun's shadows in the list were chosen from (made in a frame that gives the list, confirmed when the structures were made from it).
  mutable CasterRegion pendingRegion;
  mutable CasterRegion confirmedRegion;
  // Where the confirmed list's farthest mesh was, when more were asked for than the structure takes (squared distance from the eye the list was made for): a chunk that
  // changes beyond it is not in a list that is made again, so it does not make the list out of date (the world's edge, streaming in, is out there).
  glm::vec3 confirmedListEye{0.0f};
  float confirmedListReach2 = std::numeric_limits<float>::infinity();
  // Chunks far from the eye that came or went since the list was made (the world's edge streaming by under a moving camera): they do not make it out of date at once, but
  // when it has been so for a little while (see setMeshes()).
  mutable bool staleList = false;
  mutable std::chrono::steady_clock::time_point staleSince;
  mutable bool tracedKept = false;
  void syncGpuEntries();
  void addGpuEntries(glm::ivec3 const &coord, ChunkBounds const &bounds, RenderableMeshes &meshes);
  void releaseGpuEntries(RenderableMeshes &meshes);

  // Culling the chunks into a draw list is shared between threads: each takes ranges of the renderables one after another, and
  // makes the draw items of its range in a CullSlice of its own (see appendDrawItems()).
  struct CullContext;
  struct CullSlice;
  struct CullJob;
  void cullRange(CullContext const &context, std::size_t first, std::size_t last, CullSlice &out) const;
};
