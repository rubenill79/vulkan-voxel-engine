#pragma once

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <functional>
#include <limits>
#include <memory>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>
#include <vulkan/vulkan_raii.hpp>

#include "Engine/Buffer.hpp"
#include "Engine/Device.hpp"
#include "Engine/Mesh.hpp"
#include "Engine/MeshPool.hpp"

class Model;
class ThreadPool;

/** @brief The bits of an instance's mask (what a ray's mask is tested against): the shadow rays see the shadow casters, the reflection rays the surfaces they show. */
constexpr uint8_t RT_MASK_SHADOW = 0x01;
constexpr uint8_t RT_MASK_REFLECTION = 0x02;

/** @brief RayItem::flags: reflection rays and the lamps' shadow rays hit the mesh (DrawItem::traced). */
constexpr uint8_t RAY_ITEM_TRACED = 1;
/** @brief RayItem::flags: the mesh casts a shadow into the sun's rays (a DrawItem with DRAW_SHADOW). */
constexpr uint8_t RAY_ITEM_CASTS = 2;

/**
 * @brief A mesh of a chunk that the structures rays are traced against take, and that is not drawn (the GPU draws the chunk on its own, see GpuDraws): where it is and what the
 * rays do with it, as a DrawItem with `rayOnly` says, in a fraction of the size. With rays traced over a long view a frame has tens of thousands of these, and the draw
 * items (a matrix, a material, a dozen fields for the passes) are big enough for their copies to cost a part of the frame.
 */
struct RayItem {
  MeshRange mesh;
  /** @brief Where the mesh is: its chunk's origin, the translation of its place. */
  glm::vec3 position{0.0f};
  uint8_t flags = 0;
};

/**
 * @brief What the ray tracing side of the renderer holds and did in the last frame, for the debug overlay and the settings window.
 */
struct RayTracingStats {
  /** @brief How many instances the last frame's top level acceleration structure has (chunk meshes and models that can be hit by a ray). */
  uint32_t instances = 0;
  /** @brief How many bottom level acceleration structures are alive (one for each mesh that is in range, and for each model). */
  uint32_t geometries = 0;
  /** @brief How many were built in the last frame. */
  uint32_t built = 0;
  /** @brief How many meshes in range were left out of the last frame for lack of a structure: the frame's budget of builds was used up. They are built in the next frames. */
  uint32_t waiting = 0;
  /** @brief The triangles the structures alive hold. */
  uint64_t triangles = 0;
  /** @brief The GPU memory the structures alive occupy, in bytes. */
  uint64_t bytes = 0;
  /** @brief The CPU time record() took in the last frame, in milliseconds, and the part of it that went into making and recording the bottom level structures. */
  float cpuMs = 0.0f;
  float buildCpuMs = 0.0f;
  /**
   * @brief What the last frame did to its top level structure: 0 nothing (the frame slot's own was built from these very instances), 1 refit (only the models' places
   * changed: the structure is updated in place), 2 built whole.
   */
  uint32_t topLevelAction = 2;
  /** @brief 1 if the list of meshes was made this frame (and not kept from the frame before). */
  uint32_t listBuilt = 0;
  /** @brief How many instances the top level structure's limit left out of the list this frame (the farthest). */
  uint32_t cut = 0;
  /** @brief How many of the list's farthest instances gave their place to a nearer mesh that was given a structure this frame, the list being full. */
  uint32_t swapped = 0;
  /** @brief How many structures were let go of this frame to make room in the memory budget for nearer meshes that waited (see RayTracing::record()). */
  uint32_t dropped = 0;
};

/**
 * @brief The acceleration structures that shaders trace rays against: a bottom level structure for each mesh that casts shadows (and each model), and, rebuilt
 * every frame, a top level structure with a copy of one of them for every chunk and model that is in range (VK_KHR_acceleration_structure; the shaders
 * trace with ray queries, VK_KHR_ray_query, from the fragment and compute stages the scene is already drawn by: there is no separate ray tracing pipeline).
 *
 * A chunk mesh is built from where it already is, in the mesh pool's pages, as the 16-bit positions the vertices hold (read as snorm, which the instance's
 * transform scales back to blocks), so that the chunks cost no extra memory for geometry; models are built from their own buffers. A mesh is built once, the
 * first frame it is in range (at most a number of them per frame, nearest first, so that walking into new land does not stall a frame), and dropped some frames
 * after it was last in range, or once it is gone: a mesh that is made again (a chunk that changed) is another mesh with its own number (MeshRange::serial).
 *
 * Use: beginFrame(), then addMesh() / addModel() for everything that can be hit by a ray, then record() in the frame's command buffer after the mesh pool's
 * uploads. The shaders read getTopLevel() (binding 6 of the global descriptor set) and getInstanceTable().
 */
class RayTracing {
public:
  /** @brief How many instances the top level structure can have. More are left out (the farthest). */
  static constexpr uint32_t MAX_INSTANCES = 32768;

  /**
   * @brief Create the (empty) top level structure of each frame slot.
   * @param device The device; it must support ray tracing (Device::supportsRayTracing()).
   * @param pool The pool the chunk meshes live in.
   * @param framesInFlight How many frame slots the renderer has.
   */
  RayTracing(Device const &device, MeshPool const &pool, uint32_t framesInFlight);

  RayTracing(RayTracing const &) = delete;
  RayTracing &operator=(RayTracing const &) = delete;

  /**
   * @brief Start a frame's list of what can be hit by a rays, forgetting the last one.
   * @param frameNumber A number that goes up by one every frame (structures not used for a while are dropped by it).
   * @param eye Where the camera is: what is nearer is built and kept first.
   * @param keepMeshes True to keep the last frame's meshes (the ones given to addMesh()) as they are, and no more are given in this frame: what the world has near the
   * eye does not change from one frame to the next while the eye stays in a cell of it (see World::isTracedSetKept()), and going through every chunk's meshes to say so
   * again cost more than the rest of recording. The models are always given again. If there is no list to keep (none was given), lackedMeshSet() is true after record().
   */
  void beginFrame(uint64_t frameNumber, glm::vec3 const &eye, bool keepMeshes = false);

  /**
   * @brief addMesh() for a mesh whose place is a translation (a chunk's): the same instance, without a matrix to take it from.
   * @param mesh The mesh.
   * @param position Where its origin is.
   * @param mask Which rays hit it.
   */
  void addMeshAt(MeshRange const &mesh, glm::vec3 const &position, uint8_t mask);

  /**
   * @brief Say that a list of meshes that are not drawn (RayItem) are to be hit by rays in this frame: what addMeshAt() does for each, and the structures for them found and
   * the instances made in record(), a range of the list at a time on the workers (tens of thousands of them are a few milliseconds on one thread). The list is not copied: it has
   * to stay as it is until record().
   * @param items The items.
   * @param tracedMask The mask of an item with RAY_ITEM_TRACED (reflection rays, and the lamps' shadow rays, hit it).
   * @param traced Whether the items with RAY_ITEM_TRACED are asked for.
   * @param casts Whether the items with RAY_ITEM_CASTS (they cast a shadow into the sun's rays) are asked for.
   * @param castReach2 How far from the eye a caster is asked for, squared.
   */
  void addItems(std::vector<RayItem> const &items, uint8_t tracedMask, bool traced, bool casts, float castReach2);

  /**
   * @brief Set the threads that the work of record() on the frame's list may be spread over.
   * @param pool The pool, or nothing to do all of it in the calling thread.
   */
  void setWorkers(ThreadPool *pool) { workers = pool; }

  /**
   * @brief Say that a mesh of the pool is to be hit by rays in this frame (and, with keepMeshes, in the frames after it, until a frame that is not kept).
   * @param mesh Where it is (MeshRange::vertexCount and serial must be set: they are, for a range from Mesh::getRange()).
   * @param model Where it is: the matrix of its draw item (the range's scale is applied here).
   * @param mask Which rays can hit it (RT_MASK_SHADOW, RT_MASK_REFLECTION, or both). A mesh that is added twice has the masks of both.
   */
  void addMesh(MeshRange const &mesh, glm::mat4 const &model, uint8_t mask);

  /**
   * @brief Say that a copy of a model is to be hit by rays in this frame.
   * @param model The model.
   * @param transform Where it is: its own space to the world's.
   * @param mask Which rays can hit it.
   */
  void addModel(Model const &model, glm::mat4 const &transform, uint8_t mask);

  /**
   * @brief Build the structures that are missing and the frame's top level structure. Call it after the pool's uploads, before anything traces.
   * @param commandBuffer The frame's commands.
   * @param frame The frame slot.
   */
  void record(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame);

  /**
   * @brief Get a frame slot's top level structure, to put in the global descriptor set: it is the same handle for the life of the object.
   * @param frame The frame slot.
   * @return The structure.
   */
  vk::AccelerationStructureKHR getTopLevel(uint32_t frame) const { return *slots[frame].topLevel; }

  /**
   * @brief Get a frame slot's table of instances: for the instance with custom index i (InstanceID() in a shader) the addresses of its vertices and indices
   * (see RtInstance in common.slang), which the shader that traced a ray reads the triangle it hit through.
   * @param frame The frame slot.
   * @return The buffer.
   */
  vk::Buffer getInstanceTable(uint32_t frame) const { return slots[frame].table.getBuffer(); }

  /** @brief The size of the table of instances, in bytes. */
  vk::DeviceSize getInstanceTableSize() const { return vk::DeviceSize{MAX_INSTANCES} * 32; }

  /**
   * @brief Get what was done in the last frame.
   * @return The statistics.
   */
  RayTracingStats const &getStats() const { return stats; }

  /** @brief Whether the last record() made its list of meshes from what addMesh() was given (and not from the last frame's). */
  bool builtMeshSet() const { return meshSetBuilt; }

  /** @brief Whether the last frame was asked to keep the meshes of the frame before and had none: it is traced against models only, and addMesh() is needed again. */
  bool lackedMeshSet() const { return meshSetLacking; }

  /**
   * @brief How far the list that the last frame that made one holds reaches, as a squared distance from getListEye(): when there were more meshes than the top level
   * structure takes, the farthest were left out, and this is the distance of the farthest it kept; a mesh farther than that would not be in the list if it were made
   * again, so a chunk that changes out there leaves it as it is. Infinity when nothing was left out.
   */
  float getListReach2() const { return listReach2; }

  /** @brief The eye the list that the last frame that made one holds was made for (the distances of getListReach2() are from it). */
  glm::vec3 const &getListEye() const { return listEye; }

  /**
   * @brief Set how many structures may be built in a frame at most, and how many triangles they may hold together (see the class description).
   * @param count The structures; at least 1.
   * @param triangles The triangles; at least 1.
   */
  void setBuildBudget(uint32_t count, uint32_t triangles) {
    maxBuilds = count > 0 ? count : 1;
    maxBuildTriangles = triangles > 0 ? triangles : 1;
  }

  /**
   * @brief Set how long a frame's list of structures is kept without being asked for: the ones of what is out of range are freed after this many frames.
   * @param frames The number of frames.
   */
  void setKeepFrames(uint32_t frames) { keepFrames = frames > 0 ? frames : 1; }

  /**
   * @brief Set how much CPU time record() may spend, in milliseconds, before it stops making new structures for the frame (the rest wait for the next frames, nearest
   * first). Making one (its handle, its size, its build) costs the driver tens of microseconds on the CPU, so a frame that has to make the sixty-four that the budget of
   * builds allows takes milliseconds: the time limit keeps a frame from stalling when new land comes into range. At least one is made in every frame.
   * @param milliseconds The time; 0 for no limit.
   */
  void setBuildCpuBudget(float milliseconds) { buildBudgetMs = milliseconds; }

  /**
   * @brief Set how much GPU memory the structures of meshes may take, in bytes: when they are at it, the meshes without one wait (nearest first), and the structures that
   * are not asked for are let go of after a few frames, not many. Reflections that reach far put every chunk in range in the structure, and on a card with 4 GB of memory
   * that is more than what is left after the world, so that a new page of memory failed and the game ended.
   * @param bytes The limit; 0 for what is automatic (an eighth of the biggest heap of device memory).
   */
  void setMemoryBudget(uint64_t bytes) { maxBytes = bytes > 0 ? bytes : automaticBytes; }

  /** @brief Get the limit in force, in bytes. */
  uint64_t getMemoryBudget() const { return maxBytes; }

private:
  /** @brief A page of GPU memory the structures live in, handed out in units. */
  struct Page {
    Page(Device const &device, vk::DeviceSize bytes);
    Buffer buffer;
    RangeAllocator units;
  };

  /** @brief A bottom level structure and where its memory is. */
  struct Blas {
    vk::raii::AccelerationStructureKHR handle = nullptr;
    vk::DeviceAddress address = 0;
    uint32_t page = 0;
    uint32_t firstUnit = 0;
    uint32_t unitCount = 0;
    uint32_t triangles = 0;
    uint64_t lastUsed = 0;
    // The mesh it is for (MeshRange::serial; zero for a model's).
    uint32_t serial = 0;
    // The addresses of what it was built from, for a shader that looks at the triangle a ray hits (see RtInstance in common.slang).
    vk::DeviceAddress vertices = 0;
    vk::DeviceAddress indices = 0;
    // 1: the vertices are the pool's 16-byte ones (positions in the mesh's units), 2: a model's.
    uint32_t kind = 1;
  };

  /** @brief What the shaders read of an instance (RtInstance in common.slang has the same): the addresses of the vertices and the indices of the mesh it is a copy of. */
  struct InstanceEntry {
    uint64_t vertices;
    uint64_t indices;
    uint32_t kind;
    float tint[3]; // a model's average color (what a ray that hits it shows); unused for a mesh of the pool
  };
  static_assert(sizeof(InstanceEntry) == 32);

  /** @brief A request for a structure to be built in this frame. */
  struct Build {
    Blas *blas;
    vk::AccelerationStructureBuildGeometryInfoKHR info;
    vk::AccelerationStructureGeometryKHR geometry;
    vk::AccelerationStructureBuildRangeInfoKHR range;
    vk::DeviceSize scratchSize;
    uint32_t place = 0xFFFFFFFFu; // where the structure is in `blases` (a mesh's)
  };

  /** @brief A structure whose compacted size was asked for (see compact()): which one it is, and that it is still the one for that mesh when the answer comes. */
  struct CompactRequest {
    uint32_t place;
    uint32_t serial;
  };

  /** @brief A compacted size that was read and is waiting to be made use of (see compact()). */
  struct CompactSize {
    uint32_t place;
    uint32_t serial;
    uint64_t bytes;
  };

  /** @brief What is drawn this frame that can be hit, before it is an instance. */
  struct Candidate {
    MeshRange mesh;
    Model const *model = nullptr;
    VkTransformMatrixKHR transform; // the instance's (row-major 3 by 4), with the range's scale folded in for a mesh
    float distance2;                // from the eye, squared (only the order matters)
    uint8_t mask = 0;
  };

  /**
   * @brief What the frame needs of a mesh's structure: one entry of the table that finds a structure by its mesh's serial. The table is open addressing in one array,
   * and holds what an instance is made of itself, so that the many meshes of a frame that already have a structure cost one memory access each (a node based map
   * cost two, and a sort of everything: every frame, most of the time of recording).
   */
  struct MeshSlot {
    uint32_t serial = 0; // 0: empty; ERASED: a structure that was dropped (the probe goes on past it)
    uint32_t kind = 1;
    vk::DeviceAddress address = 0;
    vk::DeviceAddress vertices = 0;
    vk::DeviceAddress indices = 0;
    uint32_t lastUsed = 0; // the frame number (its low 32 bits) the mesh was last asked for in
    uint32_t blas = 0;     // the place of the structure in `blases`
  };

  struct Slot {
    vk::raii::AccelerationStructureKHR topLevel = nullptr;
    Buffer topStorage;
    Buffer instances; // the instances (host written, read by the top level build)
    Buffer table;     // what a shader reads of them (host written)
    Buffer scratch;
    // The sizes the structures built in this slot's last frame come to when compacted (read back when the slot is used again).
    vk::raii::QueryPool compactQueries = nullptr;
    std::vector<CompactRequest> compactPending;
    // What the slot's top level structure was last built from: the list's version (see `listVersion`), how many of the instances were the list's, how many there were
    // in all, and a hash of the models' instances after the list's. Nothing needs doing to it when the frame has the same.
    bool built = false;
    uint64_t builtListVersion = 0;
    uint32_t builtPersistent = 0;
    uint32_t builtCount = 0;
    uint64_t builtModelHash = 0;
    // The same for what a refit may not change (see record()): which structure each of the models' instances names, with its mask and the rest of what is not a
    // transform. An instance that goes from none to one, or from one to another, is not a refit's to do (the whole structure is built then).
    uint64_t builtShapeHash = 0;
  };

  struct Retired {
    Blas blas;
    uint64_t frame;
  };

  Device const &device;
  MeshPool const &pool;
  uint32_t framesInFlight;
  std::vector<Slot> slots;
  std::vector<std::unique_ptr<Page>> pages;
  std::deque<Blas> blases;                // the meshes' structures (a deque: the builds point at them while the container grows)
  std::vector<uint32_t> freeBlases;       // places of `blases` that are free
  std::vector<MeshSlot> meshTable;        // by MeshRange::serial, open addressing (a power of two many slots)
  uint32_t meshLive = 0;                  // slots in use
  uint32_t meshUsed = 0;                  // slots in use or erased (what the probes pass)
  uint32_t sweepPosition = 0;             // where the walk that drops what is not used any more goes on
  std::unordered_map<Model const *, Blas> modelStructures;
  std::deque<Retired> retired;
  std::vector<Candidate> candidates;      // the meshes of the list (it is kept from frame to frame when asked: see beginFrame())
  // The list of meshes that are not drawn that the frame was given (see addItems()), and how it is to be read; what each range of it comes to in record().
  std::vector<RayItem> const *items = nullptr;
  uint8_t itemTracedMask = 0;
  bool itemsTraced = false;
  bool itemsCast = false;
  float itemCastReach2 = 0.0f;
  struct ItemRange {
    std::vector<VkAccelerationStructureInstanceKHR> instances;
    std::vector<InstanceEntry> entries;
    std::vector<float> distances;
    std::vector<uint32_t> places;
    std::vector<Candidate> missing; // the ones that have no structure yet
  };
  std::vector<ItemRange> itemRanges;
  ThreadPool *workers = nullptr;
  std::vector<Candidate> modelCandidates; // the models of this frame
  bool meshSetValid = false;              // `candidates` is a list that record() went through
  bool keeping = false;                   // this frame goes on with the list as it is
  bool meshSetBuilt = false;
  bool meshSetLacking = false;
  uint32_t persistentCount = 0;           // how many of the staged instances are the list's (the rest, after them, are this frame's models)
  float listReach2 = std::numeric_limits<float>::infinity(); // see getListReach2()
  glm::vec3 listEye{0.0f};
  uint64_t listVersion = 1;               // changes whenever the list's instances (or what their structures are) do
  bool noTopLevelSkip = std::getenv("GAME_NO_TLAS_SKIP") != nullptr; // builds the top level structure whole in every frame, to compare
  bool alwaysRefit = std::getenv("GAME_TLAS_REFIT") != nullptr;       // refits it in every frame in which the list is the same (to check the refit)
  bool noRefit = std::getenv("GAME_NO_TLAS_REFIT") != nullptr;        // never refits it (skips it when nothing changed, builds it whole otherwise)
  // Scratch, kept from one frame to the next so that nothing is allocated: the instances of the frame as they are made (and how far each is), the meshes that have
  // no structure yet (the candidate and its distance), and what is chosen to be built.
  std::vector<VkAccelerationStructureInstanceKHR> stagedInstances;
  std::vector<InstanceEntry> stagedEntries;
  std::vector<float> stagedDistances;
  std::vector<uint32_t> stagedPlaces; // where each staged instance's structure is in `blases` (NO_PLACE: a model's), to point them at a compacted copy
  std::vector<std::pair<float, uint32_t>> missing;
  // The compacted sizes read and not made use of yet, and the frame the oldest of them was read in.
  std::vector<CompactSize> compactSizes;
  uint64_t compactSizesFrom = 0;
  // What the structures alive hold, kept as they come and go rather than added up every frame.
  uint64_t liveTriangles = 0;
  uint64_t liveBytes = 0;
  std::vector<Build> builds;
  uint64_t frameNumber = 0;
  glm::vec3 eye{0.0f};
  uint32_t maxBuilds = 64;
  uint32_t maxBuildTriangles = 400000;
  uint32_t keepFrames = 120;
  uint64_t automaticBytes = 0;
  uint64_t maxBytes = 0;
  uint64_t rebuiltFrame = 0; // the last frame the list of meshes was made, or asked for again, in (see record())
  float buildBudgetMs = 2.0f;
  // How long the CPU took to record one structure's build in the last frames (an average, in milliseconds), to know what the builds already chosen will still cost.
  float recordMsPerBuild = 0.04f;
  // When record() started and how long making structures has taken in it, for the time limit.
  std::chrono::steady_clock::time_point recordStart;
  float makingMs = 0.0f;
  vk::DeviceSize topScratchSize = 0;
  RayTracingStats stats;

  static constexpr uint32_t ERASED = 0xFFFFFFFFu;
  static constexpr uint32_t NO_PLACE = 0xFFFFFFFFu;
  // How many structures a frame can ask the size of (the queries of a slot).
  static constexpr uint32_t COMPACT_QUERIES = 256;

  MeshSlot *findMesh(uint32_t serial);
  // Go through the frame's list of items: each one that has a structure becomes an instance (in the order of the list), each one that has none a candidate that waits.
  void stageItems(uint32_t now);
  void fillItemRange(ItemRange &out, std::size_t first, std::size_t last, uint32_t now);
  void runParallel(std::size_t count, std::function<void(std::size_t)> const &work);
  MeshSlot *makeStructureForMesh(MeshRange const &mesh, uint32_t &budgetBuilds, uint64_t &budgetTriangles);
  Blas *structureForModel(Model const &model);
  void insertMesh(MeshSlot const &slot);
  void rehashMeshes();
  void allocate(Blas &blas, vk::DeviceSize size);
  void release(Blas &blas);
  void dropOld(bool sweep);
  uint32_t compact(vk::raii::CommandBuffer const &commandBuffer, Slot &slot, bool apply);
  // Set by makeStructureForMesh() when the memory budget is what held a build back, and how much the build needed.
  bool buildBlockedByMemory = false;
  uint64_t buildNeededBytes = 0;
  /** @brief Appends an instance to the staged list, or, with `at`, writes it over the one that is there. */
  void stage(VkTransformMatrixKHR const &transform, uint8_t mask, float distance2, vk::DeviceAddress address, vk::DeviceAddress vertices, vk::DeviceAddress indices,
             uint32_t kind, glm::vec3 const &tint, uint32_t place, std::size_t at = static_cast<std::size_t>(-1));
};
