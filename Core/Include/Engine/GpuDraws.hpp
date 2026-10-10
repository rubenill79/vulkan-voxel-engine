#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <vector>

#include <glm/glm.hpp>
#include <vulkan/vulkan_raii.hpp>

#include "Engine/Buffer.hpp"
#include "Engine/ChunkVisibility.hpp"
#include "Engine/Device.hpp"
#include "Engine/MeshPool.hpp"
#include "Engine/OcclusionBuffer.hpp"

class Material;

/**
 * @brief One mesh of a chunk as the GPU's table holds it (the layout is cull.slang's Drawable). The table has an entry for each mesh of the world's
 * chunks that is drawn as opaque faces: what looks out of the chunk, each part that looks into a region of its see-through space, and the merged
 * mesh of the sun's shadow map.
 */
struct GpuDrawable {
  /** @brief The flags of the entry. */
  static constexpr uint32_t VALID = 1u << 0;
  /** @brief The merged mesh for the shadow map: it is drawn in no other pass. */
  static constexpr uint32_t SHADOW_MESH = 1u << 1;
  /** @brief The chunk has a merged mesh for the shadow map (its other meshes are then not drawn into it). */
  static constexpr uint32_t HAS_SHADOW_MESH = 1u << 2;
  /** @brief The faces that look into one region of the chunk's see-through space (the region's number is in bits 4 to 6). */
  static constexpr uint32_t PART = 1u << 3;
  /** @brief The entry that the chunk's counts are made on (one for each chunk). */
  static constexpr uint32_t PRIMARY = 1u << 7;

  float origin[3] = {0.0f, 0.0f, 0.0f};
  uint32_t pad = 0;
  /** @brief The corners of the box around the chunk's meshes, in blocks from the origin: x, y and z in a byte each. */
  uint32_t boundsLow = 0;
  uint32_t boundsHigh = 0;
  /** @brief The chunk's x in the low 16 bits and y in the high ones. */
  uint32_t coordXY = 0;
  /** @brief VALID and the others, and in the high 16 bits the chunk's z. */
  uint32_t flags = 0;
  uint32_t firstIndex = 0;
  int32_t vertexOffset = 0;
  uint32_t indexCount = 0;
  uint32_t page = 0;
  /** @brief The six groups of faces by direction (see MeshRange::faceGroups), 16 bits each, the first in the low bits of the first number. */
  std::array<uint32_t, 3> groups = {0, 0, 0};
  float scale = 1.0f;
};
static_assert(sizeof(GpuDrawable) == 64, "cull.slang's Drawable is 64 bytes");

/**
 * @brief Everything the frame's culling on the GPU is told (the layout is cull.slang's CullParams): World::appendDrawItems() works the same out
 * for its own culling.
 */
struct GpuCullParams {
  /** @brief Bits of flags (the numbers are cull.slang's FLAG_*). */
  static constexpr uint32_t FLAG_CULLING = 1u << 0;
  static constexpr uint32_t FLAG_CAVES = 1u << 1;
  static constexpr uint32_t FLAG_OCCLUSION = 1u << 2;
  static constexpr uint32_t FLAG_SUN = 1u << 3;
  static constexpr uint32_t FLAG_HULL = 1u << 4;
  static constexpr uint32_t FLAG_SHADOW_OCCLUSION = 1u << 5;
  static constexpr uint32_t FLAG_DIRECTIONS = 1u << 6;
  static constexpr uint32_t FLAG_EYE = 1u << 7;
  static constexpr uint32_t FLAG_FADE = 1u << 8;
  static constexpr uint32_t FLAG_NO_SHADOW_PASS = 1u << 9;

  /** @brief How many entries of each kind of plane list: the camera's frustum, the sun's, and each reflection's, six planes each. */
  std::array<glm::vec4, 30> planes{};
  std::array<glm::vec4, 32> hullEdges{};
  std::array<glm::vec4, 4> sunColumns{};
  std::array<glm::vec4, 4> occlusionColumns{};
  glm::vec4 occlusionEye{0.0f};
  glm::vec4 occlusionInfo{0.0f};
  std::array<glm::vec4, 4> shadowColumns{};
  glm::vec4 shadowInfo{0.0f};
  glm::vec4 eye{0.0f};
  glm::vec4 fade{0.0f};
  std::array<glm::vec4, 3> mirrorEye{};
  glm::vec4 mirrorArea{0.0f};
  /** @brief The number of entries (set by GpuDraws), the flags, the grid's dimension, the stamp of the search. */
  glm::uvec4 counts{0};
  /** @brief The mask of the grid, its layers, the gap that is drawn rather than left (indices), the faces the shadow pass draws. */
  glm::uvec4 grid{0};
  /** @brief The margin of the camera's picture, the margin of the sun's, the edges of the outline, the number of reflections. */
  glm::ivec4 margins{0};
  /** @brief Where each pass's segments are in the commands (set by GpuDraws). */
  std::array<glm::uvec4, (6 * 64 + 1 + 3) / 4> keyBase{};
};
static_assert(sizeof(GpuCullParams) == 2928, "cull.slang's CullParams");

/**
 * @brief What the GPU's culling counted in a frame (read back some frames later).
 */
struct GpuDrawStats {
  uint32_t hiddenChunks = 0;
  uint32_t occludedChunks = 0;
  uint32_t shadowOccludedChunks = 0;
  uint32_t seenChunks = 0;
  uint32_t shadowCasters = 0;
  uint32_t mainMeshes = 0;
  uint32_t mainTriangles = 0;
  uint32_t shadowTriangles = 0;
  uint32_t mirrorTriangles = 0;
  uint32_t mirrorMeshes = 0;
  uint32_t commands = 0;
  uint32_t overflowed = 0;
};

/**
 * @brief The chunks' opaque meshes culled and turned into draw commands on the GPU, so that the CPU does not have to.
 *
 * The CPU culls every chunk of the world each frame (World::cullRange()) and writes the draw commands of every pass (Renderer::buildDraws()): at a
 * long view distance that is most of what it does. Here the CPU keeps a table of the meshes (add() and remove() as chunks are meshed and unloaded)
 * and a copy of the caves' search grid (ChunkVisibility::takeGpuUpdates()), says each frame what the camera, the sun and the reflections see
 * (beginFrame()), and a compute shader (cull.slang) does the rest: it makes, for the main pass, the dissolving chunks, the sun's shadow map and each
 * reflection, the draw commands of what each draws, in segments by pool page, with counts that the passes' indirect count draws read (see
 * recordMain(), recordShadow(), recordMirror()). Everything it decides is what World::cullRange() decides; the CPU still makes the rest (the
 * see-through surfaces, the plants, the far terrain, the models).
 */
class GpuDraws {
public:
  /** @brief The most pool pages that can be drawn this way (the commands are in segments by page); with more the CPU draws. */
  static constexpr uint32_t MAX_PAGES = 64;
  /** @brief The most entries the table holds. */
  static constexpr uint32_t CAPACITY = 1u << 18;
  /** @brief What add() returns when the table is full. */
  static constexpr uint32_t NO_SLOT = UINT32_MAX;
  /** @brief The lists of commands the check compares (see expect()): the main pass, the dissolving chunks, the shadow map, and each reflection. */
  static constexpr std::size_t PASS_LISTS = 6;

  /**
   * @brief Create the pipelines and the tables.
   * @param device The device (must outlive this).
   * @param shaderDirectory Where cull.spv is.
   * @param pool The mesh pool whose pages are drawn.
   * @param framesInFlight How many frames can be in flight.
   */
  GpuDraws(Device const &device, std::filesystem::path const &shaderDirectory, MeshPool const &pool, uint32_t framesInFlight);

  /** @brief Whether the GPU can do this (it needs to draw as many commands as a number the GPU wrote says). */
  bool isSupported() const { return supported; }

  /** @brief Switch it on or off (it starts on). Off, the world draws on the CPU, and the table is not kept. */
  void setEnabled(bool on) { enabled = on && supported; }
  bool isEnabled() const { return enabled; }

  /**
   * @brief Put an entry in the table.
   * @param drawable What to draw (VALID is added to its flags).
   * @return Its place, or NO_SLOT if the table is full (the CPU then draws the mesh).
   */
  uint32_t add(GpuDrawable drawable);

  /**
   * @brief Take an entry out of the table.
   * @param slot What add() returned.
   */
  void remove(uint32_t slot);

  /** @brief Take every entry out. */
  void clear();

  /** @brief How many entries there are. */
  uint32_t getUsed() const { return used; }

  /**
   * @brief Start a frame that is culled and drawn on the GPU: the caller fills in what the frame sees.
   * @return The parameters to fill in (counts.x, counts.w and keyBase are set by GpuDraws).
   */
  GpuCullParams &beginFrame();

  /**
   * @brief Give the pictures of nearer surfaces that the frame's culling uses (null: none), and the material the chunks are drawn with.
   * @param camera The camera's picture, or null.
   * @param sun The sun's, or null.
   * @param material The chunks' material.
   */
  void setPictures(OcclusionBuffer const *camera, OcclusionBuffer const *sun, Material const *material);

  /**
   * @brief Give what changed in the caves' search grid since the last frame.
   * @param updates The cells that changed.
   * @param reset True if the GPU's copy is to be cleared first (the grid was made again).
   * @param dimension The grid's width (a power of two).
   * @param layers How many layers it has, with the open sky above them.
   */
  void setCells(std::vector<GpuCellUpdate> const &updates, bool reset, uint32_t dimension, uint32_t layers);

  /** @brief Whether the frame being built is culled and drawn by the GPU (beginFrame() was called since the last record() or skip()). */
  bool isFrameActive() const { return frameActive; }

  /**
   * @brief The frame is not drawn this way after all (record() is not called): nothing is left of the frame slot's last use.
   * @param frame The frame slot.
   */
  void skip(uint32_t frame) {
    frameActive = false;
    slots[frame].recorded = false;
  }

  /** @brief Whether the pool has more pages than the commands have segments for, in which case the CPU draws. */
  bool fits() const;

  /**
   * @brief Record the frame's culling: the updates of the tables, and the pass that makes the commands.
   * @param commandBuffer The frame's commands, before the first pass that draws.
   * @param frame The frame slot.
   */
  void record(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame);

  /** @brief The passes that draw what record() made. */
  enum class Pass : uint32_t { Main = 0, Fade = 1, Shadow = 2, Mirror0 = 3 };

  /**
   * @brief Record the draws of a pass (the pipeline, the descriptor sets and the material's are bound by the caller; the material is material()).
   * @param commandBuffer The commands.
   * @param frame The frame slot.
   * @param pass Which.
   * @param mirror For a reflection, its number.
   * @return How many draw calls were recorded.
   */
  uint32_t recordDraws(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, Pass pass, uint32_t mirror = 0) const;

  /** @brief The material the chunks are drawn with. */
  Material const *material() const { return chunkMaterial; }

  /**
   * @brief Whether the frame slot has commands that are to be drawn (they were made by record(), and a check is not under way, which only compares
   * them with the CPU's).
   */
  bool hasFrame(uint32_t frame) const { return slots[frame].recorded && !readbackRequested; }

  /**
   * @brief Read what the culling that this frame slot made the last time counted (call after its fence was waited on).
   * @param frame The frame slot.
   * @param stats Where to put it.
   * @return False if the slot has not made any.
   */
  bool readStats(uint32_t frame, GpuDrawStats &stats);

  /**
   * @brief Read back the commands of a pass of the last frame this slot made (for checking them against the CPU's): every command as five numbers.
   * @param frame The frame slot (its fence was waited on).
   * @param pass The pass.
   * @param mirror For a reflection, its number.
   * @param out Where the commands are put: indexCount, firstIndex, vertexOffset, page, entry (the instance), of each.
   * @return False if nothing was recorded for it.
   */
  bool readCommands(uint32_t frame, Pass pass, uint32_t mirror, std::vector<std::array<uint32_t, 5>> &out);

  /** @brief Ask for the commands of the next frames to be copied somewhere the CPU can read them (the check: see expect()); they are not drawn then. */
  void setReadback(bool on) { readbackRequested = on; }

  /**
   * @brief For the check of the GPU's culling: say what commands a pass of the frame being built should come to, as the CPU's culling decided (indexCount,
   * firstIndex, vertexOffset, page). When the frame has been drawn, readStats() compares them with what the GPU made and says what differs.
   * @param list Which pass: 0 main, 1 dissolving, 2 shadow, 3 to 5 the reflections.
   * @param commands The commands, in no particular order.
   */
  void expect(std::size_t list, std::vector<std::array<uint32_t, 4>> const &commands);

private:
  struct DrawableUpdate {
    uint32_t slot;
    uint32_t spare[3];
    GpuDrawable drawable;
  };
  static_assert(sizeof(DrawableUpdate) == 80);

  struct Slot {
    vk::raii::DescriptorSet set = nullptr;
    Buffer params;
    Buffer drawableUpdates;
    Buffer cellUpdates;
    Buffer occlusion;
    Buffer shadowOcclusion;
    Buffer commands;
    Buffer instances;
    Buffer counters;
    Buffer countsReadback;
    Buffer commandsReadback;
    uint32_t drawableUpdateCapacity = 0;
    uint32_t cellUpdateCapacity = 0;
    uint32_t commandCapacity = 0;
    uint32_t instanceCapacity = 0;
    uint32_t occlusionCapacity = 0;
    uint32_t shadowCapacity = 0;
    uint32_t commandsRead = 0;
    bool recorded = false;
    bool commandsCopied = false;
    std::array<std::vector<std::array<uint32_t, 4>>, PASS_LISTS> expected;
    uint32_t pageCount = 0;
    std::array<uint32_t, 6 * MAX_PAGES + 1> keyStart{};
  };

  Device const &device;
  MeshPool const &pool;
  bool supported = false;
  bool enabled = true;
  vk::raii::DescriptorSetLayout setLayout = nullptr;
  vk::raii::PipelineLayout pipelineLayout = nullptr;
  vk::raii::Pipeline cullPipeline = nullptr;
  vk::raii::Pipeline cellPipeline = nullptr;
  vk::raii::Pipeline drawablePipeline = nullptr;
  vk::raii::DescriptorPool descriptorPool = nullptr;
  std::vector<Slot> slots;
  Buffer drawables; // the table (device local)
  Buffer cells;     // the copy of the search grid
  uint32_t cellCapacity = 0;

  // The table.
  std::vector<uint32_t> freeSlots;
  std::vector<uint32_t> slotPage;
  std::vector<uint32_t> pageEntries;
  uint32_t tableEnd = 0;
  uint32_t used = 0;

  // What changed since the last frame was recorded (the entries to write once each: pendingOf says where a slot's is).
  std::vector<DrawableUpdate> pendingDrawables;
  std::vector<uint32_t> pendingOf;
  std::vector<GpuCellUpdate> pendingCells;
  bool cellsReset = false;
  uint32_t gridDimension = 0;
  uint32_t gridLayers = 0;

  // The frame being built.
  GpuCullParams params;
  bool frameActive = false;
  std::vector<float> occlusionValues;
  std::vector<float> shadowValues;
  Material const *chunkMaterial = nullptr;
  bool readbackRequested = false;
  std::vector<uint32_t> latestScratch;
  std::array<std::vector<std::array<uint32_t, 4>>, PASS_LISTS> pendingExpected;
  uint32_t checkReports = 0;
  void check(uint32_t frame);

  void createPipelines(std::filesystem::path const &shaderDirectory);
  void ensureCells(uint32_t cellCount);
  static void ensureBuffer(Device const &device, Buffer &buffer, uint32_t &capacity, uint32_t needed, vk::DeviceSize elementSize,
                           vk::BufferUsageFlags usage, vk::MemoryPropertyFlags properties);
};
