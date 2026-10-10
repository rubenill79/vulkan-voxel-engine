#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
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

/** @brief The bits of an instance's mask (what a ray's mask is tested against): the shadow rays see the shadow casters, the reflection rays the surfaces they show. */
constexpr uint8_t RT_MASK_SHADOW = 0x01;
constexpr uint8_t RT_MASK_REFLECTION = 0x02;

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
   */
  void beginFrame(uint64_t frameNumber, glm::vec3 const &eye);

  /**
   * @brief Say that a mesh of the pool is to be hit by rays in this frame.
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
    // The addresses of what it was built from, for a shader that looks at the triangle a ray hits (see RtInstance in common.slang).
    vk::DeviceAddress vertices = 0;
    vk::DeviceAddress indices = 0;
    // 1: the vertices are the pool's 16-byte ones (positions in the mesh's units), 2: a model's.
    uint32_t kind = 1;
  };

  /** @brief A request for a structure to be built in this frame. */
  struct Build {
    Blas *blas;
    vk::AccelerationStructureBuildGeometryInfoKHR info;
    vk::AccelerationStructureGeometryKHR geometry;
    vk::AccelerationStructureBuildRangeInfoKHR range;
    vk::DeviceSize scratchSize;
  };

  /** @brief What is drawn this frame that can be hit, before it is an instance. */
  struct Candidate {
    MeshRange mesh;
    Model const *model = nullptr;
    glm::mat4 transform;
    float distance;
    uint8_t mask = 0;
  };

  struct Slot {
    vk::raii::AccelerationStructureKHR topLevel = nullptr;
    Buffer topStorage;
    Buffer instances; // the instances (host written, read by the top level build)
    Buffer table;     // what a shader reads of them (host written)
    Buffer scratch;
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
  std::unordered_map<uint32_t, Blas> meshStructures;           // by MeshRange::serial
  std::unordered_map<Model const *, Blas> modelStructures;
  std::deque<Retired> retired;
  std::vector<Candidate> candidates;
  std::vector<std::pair<float, uint32_t>> order; // scratch: the candidates' distances and places, sorted (the candidates are big, and far apart in memory)
  // What the structures alive hold, kept as they come and go rather than added up every frame.
  uint64_t liveTriangles = 0;
  uint64_t liveBytes = 0;
  std::vector<Build> builds;
  uint64_t frameNumber = 0;
  glm::vec3 eye{0.0f};
  uint32_t maxBuilds = 64;
  uint32_t maxBuildTriangles = 400000;
  uint32_t keepFrames = 120;
  float buildBudgetMs = 2.0f;
  // How long the CPU took to record one structure's build in the last frames (an average, in milliseconds), to know what the builds already chosen will still cost.
  float recordMsPerBuild = 0.04f;
  // When record() started and how long making structures has taken in it, for the time limit.
  std::chrono::steady_clock::time_point recordStart;
  float makingMs = 0.0f;
  vk::DeviceSize topScratchSize = 0;
  RayTracingStats stats;

  Blas *structureForMesh(MeshRange const &mesh, uint32_t &budgetBuilds, uint64_t &budgetTriangles);
  Blas *structureForModel(Model const &model, uint32_t &budgetBuilds, uint64_t &budgetTriangles);
  void allocate(Blas &blas, vk::DeviceSize size);
  void release(Blas &blas);
  void dropOld();
};
