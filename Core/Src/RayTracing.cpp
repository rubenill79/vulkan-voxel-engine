#include "Engine/RayTracing.hpp"

#include "Engine/ThreadPool.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <thread>
#include <unordered_set>

#include "Engine/ModelRenderer.hpp"

namespace {

// Acceleration structures are placed at multiples of this many bytes of their page, and a page is this big (a structure that is bigger gets a page of its own).
constexpr vk::DeviceSize UNIT = 256;
constexpr vk::DeviceSize PAGE_BYTES = vk::DeviceSize{64} * 1024 * 1024;

constexpr auto HOST_VISIBLE = vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;

// A matrix in the row-major 3 by 4 form that instances have.
VkTransformMatrixKHR toTransform(glm::mat4 const &m) {
  VkTransformMatrixKHR transform;
  for (int row = 0; row < 3; ++row) {
    for (int column = 0; column < 4; ++column) {
      transform.matrix[row][column] = m[column][row];
    }
  }
  return transform;
}

vk::DeviceSize alignUp(vk::DeviceSize value, vk::DeviceSize alignment) {
  return (value + alignment - 1) / alignment * alignment;
}

} // namespace

RayTracing::Page::Page(Device const &device, vk::DeviceSize bytes)
    : buffer(device, bytes, vk::BufferUsageFlagBits::eAccelerationStructureStorageKHR | vk::BufferUsageFlagBits::eShaderDeviceAddress,
             vk::MemoryPropertyFlagBits::eDeviceLocal),
      units(static_cast<uint32_t>(bytes / UNIT)) {}

RayTracing::RayTracing(Device const &device, MeshPool const &pool, uint32_t framesInFlight)
    : device(device), pool(pool), framesInFlight(framesInFlight), meshTable(1024) {
  // The top level structure is made for as many instances as there can be, once: the descriptor sets name it and never have to change.
  vk::AccelerationStructureGeometryInstancesDataKHR instancesData{.arrayOfPointers = vk::False};
  vk::AccelerationStructureGeometryKHR geometry{.geometryType = vk::GeometryTypeKHR::eInstances, .geometry = instancesData};
  // (Allowed to be updated in place: a frame in which only the models moved refits it, which costs a fraction of building it.)
  vk::AccelerationStructureBuildGeometryInfoKHR info{.type = vk::AccelerationStructureTypeKHR::eTopLevel,
                                                     .flags = vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastTrace | vk::BuildAccelerationStructureFlagBitsKHR::eAllowUpdate,
                                                     .mode = vk::BuildAccelerationStructureModeKHR::eBuild,
                                                     .geometryCount = 1,
                                                     .pGeometries = &geometry};
  vk::AccelerationStructureBuildSizesInfoKHR const sizes =
      device.getDevice().getAccelerationStructureBuildSizesKHR(vk::AccelerationStructureBuildTypeKHR::eDevice, info, MAX_INSTANCES);
  topScratchSize = alignUp(std::max(sizes.buildScratchSize, sizes.updateScratchSize), device.getAccelerationStructureScratchAlignment());

  // What the structures of meshes may take: an eighth of the biggest heap of the device's own memory (the world, the pictures and the pool have the rest).
  vk::PhysicalDeviceMemoryProperties const memory = device.getPhysicalDevice().getMemoryProperties();
  vk::DeviceSize heap = 0;
  for (uint32_t i = 0; i < memory.memoryHeapCount; ++i) {
    if (memory.memoryHeaps[i].flags & vk::MemoryHeapFlagBits::eDeviceLocal) {
      heap = std::max(heap, memory.memoryHeaps[i].size);
    }
  }
  automaticBytes = std::clamp<uint64_t>(heap / 8, uint64_t{256} << 20, uint64_t{3} << 30);
  maxBytes = automaticBytes;

  slots.resize(framesInFlight);
  for (Slot &slot : slots) {
    slot.topStorage = Buffer(device, alignUp(sizes.accelerationStructureSize, UNIT),
                             vk::BufferUsageFlagBits::eAccelerationStructureStorageKHR | vk::BufferUsageFlagBits::eShaderDeviceAddress,
                             vk::MemoryPropertyFlagBits::eDeviceLocal);
    slot.topLevel = vk::raii::AccelerationStructureKHR(device.getDevice(), vk::AccelerationStructureCreateInfoKHR{.buffer = slot.topStorage.getBuffer(),
                                                                                                                  .offset = 0,
                                                                                                                  .size = sizes.accelerationStructureSize,
                                                                                                                  .type = vk::AccelerationStructureTypeKHR::eTopLevel});
    slot.instances = Buffer(device, vk::DeviceSize{MAX_INSTANCES} * sizeof(VkAccelerationStructureInstanceKHR),
                            vk::BufferUsageFlagBits::eAccelerationStructureBuildInputReadOnlyKHR | vk::BufferUsageFlagBits::eShaderDeviceAddress,
                            HOST_VISIBLE);
    slot.table = Buffer(device, getInstanceTableSize(), vk::BufferUsageFlagBits::eStorageBuffer, HOST_VISIBLE);
    // (The table is read by shaders from the first frame the structure is traced: nothing in it is wrong before that, but it is not left as garbage.)
    std::memset(slot.table.map(), 0, static_cast<std::size_t>(getInstanceTableSize()));
    slot.scratch = Buffer(device, topScratchSize, vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress,
                          vk::MemoryPropertyFlagBits::eDeviceLocal);
    slot.compactQueries = vk::raii::QueryPool(device.getDevice(), vk::QueryPoolCreateInfo{.queryType = vk::QueryType::eAccelerationStructureCompactedSizeKHR,
                                                                                           .queryCount = COMPACT_QUERIES});
  }
}

void RayTracing::beginFrame(uint64_t number, glm::vec3 const &cameraPosition, bool keepMeshes) {
  frameNumber = number;
  eye = cameraPosition;
  keeping = keepMeshes && meshSetValid;
  meshSetLacking = keepMeshes && !meshSetValid;
  items = nullptr;
  if (!keeping) {
    candidates.clear();
    meshSetValid = false;
  }
  modelCandidates.clear();
}

void RayTracing::addMesh(MeshRange const &mesh, glm::mat4 const &model, uint8_t mask) {
  if (keeping || mesh.indexCount < 3 || mesh.vertexCount == 0 || mesh.serial == 0) {
    return; // (a frame that keeps the last frame's meshes is given none)
  }
  // (A chunk without a shadow mesh casts its shadows with its opaque faces, which reflections also look at: it is given for both, one after the other, and is one
  // instance.)
  if (!candidates.empty() && !candidates.back().model && candidates.back().mesh.serial == mesh.serial) {
    candidates.back().mask |= mask;
    return;
  }
  // The positions are read as snorm numbers (the 16-bit whole numbers, over 32767), so what the instance does to them is the draw's matrix
  // with the range's scale and that factor folded into its columns.
  float const factor = mesh.scale * 32767.0f;
  Candidate &candidate = candidates.emplace_back();
  candidate.mesh = mesh;
  candidate.model = nullptr;
  for (int row = 0; row < 3; ++row) {
    candidate.transform.matrix[row][0] = model[0][row] * factor;
    candidate.transform.matrix[row][1] = model[1][row] * factor;
    candidate.transform.matrix[row][2] = model[2][row] * factor;
    candidate.transform.matrix[row][3] = model[3][row];
  }
  glm::vec3 const offset = glm::vec3(model[3]) - eye;
  candidate.distance2 = glm::dot(offset, offset);
  candidate.mask = mask;
}

void RayTracing::addMeshAt(MeshRange const &mesh, glm::vec3 const &position, uint8_t mask) {
  if (keeping || mesh.indexCount < 3 || mesh.vertexCount == 0 || mesh.serial == 0) {
    return;
  }
  if (!candidates.empty() && !candidates.back().model && candidates.back().mesh.serial == mesh.serial) {
    candidates.back().mask |= mask;
    return;
  }
  // (As addMesh() makes it from a matrix that only moves: the range's scale and the factor of the snorm positions on the diagonal, the place in the last column.)
  float const factor = mesh.scale * 32767.0f;
  Candidate &candidate = candidates.emplace_back();
  candidate.mesh = mesh;
  candidate.model = nullptr;
  candidate.transform = VkTransformMatrixKHR{{{factor, 0.0f, 0.0f, position.x}, {0.0f, factor, 0.0f, position.y}, {0.0f, 0.0f, factor, position.z}}};
  glm::vec3 const offset = position - eye;
  candidate.distance2 = glm::dot(offset, offset);
  candidate.mask = mask;
}

void RayTracing::addItems(std::vector<RayItem> const &list, uint8_t tracedMask, bool traced, bool casts, float castReach2) {
  if (keeping) {
    return; // (a frame that keeps the last frame's meshes is given none)
  }
  items = &list;
  itemTracedMask = tracedMask;
  itemsTraced = traced;
  itemsCast = casts;
  itemCastReach2 = castReach2;
}

void RayTracing::runParallel(std::size_t count, std::function<void(std::size_t)> const &work) {
  if (!workers || count <= 1) {
    for (std::size_t i = 0; i < count; ++i) {
      work(i);
    }
    return;
  }
  // The ranges are taken one after another (an atomic counter hands them out) by the calling thread and by the workers that get to it; a worker that comes late finds none left.
  struct Job {
    std::function<void(std::size_t)> work;
    std::atomic<std::size_t> next{0};
    std::atomic<std::size_t> done{0};
    std::size_t count = 0;
  };
  auto job = std::make_shared<Job>();
  job->work = work;
  job->count = count;
  auto const take = [job] {
    for (;;) {
      std::size_t const i = job->next.fetch_add(1, std::memory_order_relaxed);
      if (i >= job->count) {
        return;
      }
      job->work(i);
      job->done.fetch_add(1, std::memory_order_release);
    }
  };
  std::size_t const helpers = std::min<std::size_t>(count - 1, workers->getThreadCount());
  for (std::size_t i = 0; i < helpers; ++i) {
    workers->submit(take, JobPriority::Immediate, "ray items");
  }
  take();
  while (job->done.load(std::memory_order_acquire) < count) {
    std::this_thread::yield();
  }
}

void RayTracing::fillItemRange(ItemRange &out, std::size_t first, std::size_t last, uint32_t now) {
  out.instances.clear();
  out.entries.clear();
  out.distances.clear();
  out.places.clear();
  out.missing.clear();
  uint32_t const tableMask = static_cast<uint32_t>(meshTable.size()) - 1;
  for (std::size_t i = first; i < last; ++i) {
    // (Ahead of the walk, the table's slot: it is a memory access for each mesh.)
    if (i + 12 < last) {
      __builtin_prefetch(&meshTable[((*items)[i + 12].mesh.serial * 2654435761u) & tableMask]);
    }
    RayItem const &item = (*items)[i];
    MeshRange const &mesh = item.mesh;
    if (mesh.indexCount < 3 || mesh.vertexCount == 0 || mesh.serial == 0) {
      continue;
    }
    // What each of the two things an item can be for makes of its mask (the one instance has both).
    uint8_t mask = 0;
    if ((item.flags & RAY_ITEM_TRACED) && itemsTraced) {
      mask = itemTracedMask;
    }
    if ((item.flags & RAY_ITEM_CASTS) && itemsCast) {
      glm::vec3 const away = item.position - eye;
      if (glm::dot(away, away) <= itemCastReach2) {
        mask = static_cast<uint8_t>(mask | RT_MASK_SHADOW);
      }
    }
    if (mask == 0) {
      continue;
    }
    // (As addMeshAt() makes it: the range's scale and the factor of the snorm positions on the diagonal, the place in the last column.)
    float const factor = mesh.scale * 32767.0f;
    VkTransformMatrixKHR const transform{{{factor, 0.0f, 0.0f, item.position.x}, {0.0f, factor, 0.0f, item.position.y}, {0.0f, 0.0f, factor, item.position.z}}};
    glm::vec3 const offset = item.position - eye;
    float const distance2 = glm::dot(offset, offset);
    if (MeshSlot *found = findMesh(mesh.serial)) {
      __atomic_store_n(&found->lastUsed, now, __ATOMIC_RELAXED); // (the same value from any thread that finds it)
      VkAccelerationStructureInstanceKHR &instance = out.instances.emplace_back();
      std::memset(&instance, 0, sizeof(instance));
      instance.transform = transform;
      instance.mask = mask;
      instance.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR | VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR;
      instance.accelerationStructureReference = found->address;
      out.entries.push_back(InstanceEntry{found->vertices, found->indices, found->kind, {0.0f, 0.0f, 0.0f}});
      out.distances.push_back(distance2);
      out.places.push_back(found->blas);
    } else {
      Candidate &candidate = out.missing.emplace_back();
      candidate.mesh = mesh;
      candidate.model = nullptr;
      candidate.transform = transform;
      candidate.distance2 = distance2;
      candidate.mask = mask;
    }
  }
}

void RayTracing::stageItems(uint32_t now) {
  constexpr std::size_t RANGE = 2048;
  std::size_t const total = items->size();
  std::size_t const rangeCount = (total + RANGE - 1) / RANGE;
  if (itemRanges.size() < rangeCount) {
    itemRanges.resize(rangeCount);
  }
  runParallel(rangeCount, [&](std::size_t range) {
    std::size_t const first = range * RANGE;
    fillItemRange(itemRanges[range], first, std::min(total, first + RANGE), now);
  });
  // Put together in the order of the list, the instances' own numbers (the custom index: the place in the table the shaders read) the places they come to.
  std::size_t const base = stagedInstances.size();
  std::vector<std::size_t> offsets(rangeCount + 1, 0);
  for (std::size_t range = 0; range < rangeCount; ++range) {
    offsets[range + 1] = offsets[range] + itemRanges[range].instances.size();
  }
  stagedInstances.resize(base + offsets[rangeCount]);
  stagedEntries.resize(base + offsets[rangeCount]);
  stagedDistances.resize(base + offsets[rangeCount]);
  stagedPlaces.resize(base + offsets[rangeCount]);
  runParallel(rangeCount, [&](std::size_t range) {
    ItemRange const &part = itemRanges[range];
    std::size_t const at = base + offsets[range];
    std::copy(part.instances.begin(), part.instances.end(), stagedInstances.begin() + static_cast<std::ptrdiff_t>(at));
    std::copy(part.entries.begin(), part.entries.end(), stagedEntries.begin() + static_cast<std::ptrdiff_t>(at));
    std::copy(part.distances.begin(), part.distances.end(), stagedDistances.begin() + static_cast<std::ptrdiff_t>(at));
    std::copy(part.places.begin(), part.places.end(), stagedPlaces.begin() + static_cast<std::ptrdiff_t>(at));
    for (std::size_t k = 0; k < part.instances.size(); ++k) {
      stagedInstances[at + k].instanceCustomIndex = static_cast<uint32_t>(at + k);
    }
  });
  std::size_t waitingCount = 0;
  for (std::size_t range = 0; range < rangeCount; ++range) {
    for (Candidate const &waiting : itemRanges[range].missing) {
      missing.emplace_back(waiting.distance2, static_cast<uint32_t>(candidates.size()));
      candidates.push_back(waiting);
      ++waitingCount;
    }
  }

  // GAME_CHECK_RT_STAGE=1: the list gone through again on this thread the way it was before it was spread over the workers (each item given to the list as one or two meshes,
  // one after the other, the second of the same mesh joining the first), and what it comes to compared with what was made.
  static bool const check = std::getenv("GAME_CHECK_RT_STAGE") != nullptr;
  if (check) {
    struct Reference {
      MeshRange mesh;
      glm::vec3 position;
      uint8_t mask;
    };
    std::vector<Reference> reference;
    auto add = [&](MeshRange const &mesh, glm::vec3 const &position, uint8_t mask) {
      if (mesh.indexCount < 3 || mesh.vertexCount == 0 || mesh.serial == 0) {
        return;
      }
      if (!reference.empty() && reference.back().mesh.serial == mesh.serial) {
        reference.back().mask = static_cast<uint8_t>(reference.back().mask | mask);
        return;
      }
      reference.push_back({mesh, position, mask});
    };
    for (RayItem const &item : *items) {
      if ((item.flags & RAY_ITEM_TRACED) && itemsTraced) {
        add(item.mesh, item.position, itemTracedMask);
      }
      if ((item.flags & RAY_ITEM_CASTS) && itemsCast) {
        glm::vec3 const away = item.position - eye;
        if (glm::dot(away, away) <= itemCastReach2) {
          add(item.mesh, item.position, RT_MASK_SHADOW);
        }
      }
    }
    std::size_t at = base;
    std::size_t waiting = 0;
    std::size_t different = 0;
    for (Reference const &wanted : reference) {
      MeshSlot const *found = findMesh(wanted.mesh.serial);
      if (!found) {
        ++waiting;
        continue;
      }
      if (at >= stagedInstances.size()) {
        ++different;
        break;
      }
      VkAccelerationStructureInstanceKHR const &made = stagedInstances[at];
      glm::vec3 const offset = wanted.position - eye;
      bool const same = made.mask == wanted.mask && made.accelerationStructureReference == found->address && made.instanceCustomIndex == at &&
                        made.transform.matrix[0][3] == wanted.position.x && made.transform.matrix[1][3] == wanted.position.y &&
                        made.transform.matrix[2][3] == wanted.position.z && made.transform.matrix[0][0] == wanted.mesh.scale * 32767.0f &&
                        stagedDistances[at] == glm::dot(offset, offset) && stagedEntries[at].vertices == found->vertices && stagedPlaces[at] == found->blas;
      different += same ? 0 : 1;
      ++at;
    }
    if (at != stagedInstances.size() || waiting != waitingCount || different != 0) {
      std::fprintf(stderr, "RT stage check: %zu items, %zu instances made, %zu expected, %zu waiting made, %zu expected, %zu differ\n", items->size(),
                   stagedInstances.size() - base, at - base, waitingCount, waiting, different);
    } else {
      static uint32_t calls = 0;
      if (++calls % 60 == 1) {
        std::fprintf(stderr, "RT stage check: %zu items, %zu instances and %zu waiting, as the list gone through by one thread gives\n", items->size(),
                     stagedInstances.size() - base, waitingCount);
      }
    }
  }
}

void RayTracing::addModel(Model const &model, glm::mat4 const &transform, uint8_t mask) {
  if (model.getTriangleCount() == 0) {
    return;
  }
  Candidate &candidate = modelCandidates.emplace_back();
  candidate.mesh = MeshRange{};
  candidate.model = &model;
  candidate.transform = toTransform(transform);
  glm::vec3 const offset = glm::vec3(transform[3]) - eye;
  candidate.distance2 = glm::dot(offset, offset);
  candidate.mask = mask;
}

void RayTracing::allocate(Blas &blas, vk::DeviceSize size) {
  blas.unitCount = static_cast<uint32_t>((size + UNIT - 1) / UNIT);
  std::optional<uint32_t> first;
  for (uint32_t page = 0; page < pages.size() && !first; ++page) {
    first = pages[page]->units.allocate(blas.unitCount);
    blas.page = page;
  }
  if (!first) {
    pages.push_back(std::make_unique<Page>(device, std::max(PAGE_BYTES, vk::DeviceSize{blas.unitCount} * UNIT)));
    blas.page = static_cast<uint32_t>(pages.size() - 1);
    first = pages.back()->units.allocate(blas.unitCount);
  }
  blas.firstUnit = *first;
  blas.handle = vk::raii::AccelerationStructureKHR(device.getDevice(), vk::AccelerationStructureCreateInfoKHR{.buffer = pages[blas.page]->buffer.getBuffer(),
                                                                                                              .offset = vk::DeviceSize{blas.firstUnit} * UNIT,
                                                                                                              .size = size,
                                                                                                              .type = vk::AccelerationStructureTypeKHR::eBottomLevel});
  blas.address = device.getDevice().getAccelerationStructureAddressKHR(vk::AccelerationStructureDeviceAddressInfoKHR{.accelerationStructure = *blas.handle});
}

void RayTracing::release(Blas &blas) {
  blas.handle = nullptr;
  pages[blas.page]->units.free(blas.firstUnit, blas.unitCount);
}

RayTracing::MeshSlot *RayTracing::findMesh(uint32_t serial) {
  uint32_t const mask = static_cast<uint32_t>(meshTable.size()) - 1;
  for (uint32_t i = (serial * 2654435761u) & mask;; i = (i + 1) & mask) {
    MeshSlot &slot = meshTable[i];
    if (slot.serial == serial) {
      return &slot;
    }
    if (slot.serial == 0) {
      return nullptr;
    }
  }
}

void RayTracing::insertMesh(MeshSlot const &slot) {
  // (At most half of the slots are in use or erased, so that a probe ends soon.)
  if ((meshUsed + 1) * 2 > meshTable.size()) {
    rehashMeshes();
  }
  uint32_t const mask = static_cast<uint32_t>(meshTable.size()) - 1;
  uint32_t i = (slot.serial * 2654435761u) & mask;
  while (meshTable[i].serial != 0 && meshTable[i].serial != ERASED) {
    i = (i + 1) & mask;
  }
  if (meshTable[i].serial == 0) {
    ++meshUsed;
  }
  meshTable[i] = slot;
  ++meshLive;
}

void RayTracing::rehashMeshes() {
  // Made again without the erased slots, and twice as big when more than a quarter of it is alive.
  std::size_t capacity = meshTable.size();
  while (static_cast<std::size_t>(meshLive + 1) * 4 > capacity) {
    capacity *= 2;
  }
  std::vector<MeshSlot> old(capacity);
  old.swap(meshTable);
  uint32_t const mask = static_cast<uint32_t>(capacity) - 1;
  for (MeshSlot const &slot : old) {
    if (slot.serial == 0 || slot.serial == ERASED) {
      continue;
    }
    uint32_t i = (slot.serial * 2654435761u) & mask;
    while (meshTable[i].serial != 0) {
      i = (i + 1) & mask;
    }
    meshTable[i] = slot;
  }
  meshUsed = meshLive;
  sweepPosition = 0;
}

RayTracing::MeshSlot *RayTracing::makeStructureForMesh(MeshRange const &mesh, uint32_t &budgetBuilds, uint64_t &budgetTriangles) {
  uint32_t const triangles = mesh.indexCount / 3;
  buildBlockedByMemory = false;
  if (budgetBuilds == 0 || budgetTriangles < triangles) {
    return nullptr; // (a mesh that is bigger than the budget is built when it is first in line, which the nearest first order makes sure of)
  }
  if (liveBytes >= maxBytes) {
    buildBlockedByMemory = true;
    buildNeededBytes = UNIT;
    return nullptr;
  }
  auto const makeStart = std::chrono::steady_clock::now();
  if (buildBudgetMs > 0.0f && !builds.empty()) {
    // The time making structures has taken so far in the frame, and what recording the builds that are chosen already (and this one) will take: past the
    // limit, the rest waits. (Only the making counts: going through the candidates is not what the limit is for, and a frame with many of them must still
    // build.)
    if (makingMs + static_cast<float>(builds.size() + 1) * recordMsPerBuild > buildBudgetMs) {
      return nullptr;
    }
  }
  Blas blas;
  blas.vertices = pool.getVertexAddress(mesh.page) + vk::DeviceSize{static_cast<uint32_t>(mesh.vertexOffset)} * sizeof(Vertex);
  blas.indices = pool.getIndexAddress(mesh.page) + vk::DeviceSize{mesh.firstIndex} * sizeof(uint32_t);
  blas.triangles = triangles;
  blas.lastUsed = static_cast<uint64_t>(frameNumber);
  blas.kind = 1;
  blas.serial = mesh.serial;

  vk::AccelerationStructureGeometryTrianglesDataKHR triangleData{.vertexFormat = vk::Format::eR16G16B16A16Snorm,
                                                                 .vertexData = blas.vertices,
                                                                 .vertexStride = sizeof(Vertex),
                                                                 .maxVertex = mesh.vertexCount - 1,
                                                                 .indexType = vk::IndexType::eUint32,
                                                                 .indexData = blas.indices};
  Build build;
  build.geometry = vk::AccelerationStructureGeometryKHR{.geometryType = vk::GeometryTypeKHR::eTriangles,
                                                        .geometry = triangleData,
                                                        .flags = vk::GeometryFlagBitsKHR::eOpaque};
  // (Built so that it can be compacted: the size a build is given is the most it can come to, which is about twice what it is; see compact().)
  build.info = vk::AccelerationStructureBuildGeometryInfoKHR{.type = vk::AccelerationStructureTypeKHR::eBottomLevel,
                                                             .flags = vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastTrace |
                                                                      vk::BuildAccelerationStructureFlagBitsKHR::eAllowCompaction,
                                                             .mode = vk::BuildAccelerationStructureModeKHR::eBuild,
                                                             .geometryCount = 1,
                                                             .pGeometries = &build.geometry};
  build.range = vk::AccelerationStructureBuildRangeInfoKHR{.primitiveCount = triangles};
  vk::AccelerationStructureBuildSizesInfoKHR const sizes =
      device.getDevice().getAccelerationStructureBuildSizesKHR(vk::AccelerationStructureBuildTypeKHR::eDevice, build.info, triangles);
  build.scratchSize = alignUp(sizes.buildScratchSize, device.getAccelerationStructureScratchAlignment());
  if (liveBytes + alignUp(sizes.accelerationStructureSize, UNIT) > maxBytes) {
    buildBlockedByMemory = true;
    buildNeededBytes = alignUp(sizes.accelerationStructureSize, UNIT);
    return nullptr; // (the limit of memory)
  }

  allocate(blas, sizes.accelerationStructureSize);
  liveTriangles += blas.triangles;
  liveBytes += uint64_t{blas.unitCount} * UNIT;
  uint32_t place;
  if (!freeBlases.empty()) {
    place = freeBlases.back();
    freeBlases.pop_back();
    blases[place] = std::move(blas);
  } else {
    place = static_cast<uint32_t>(blases.size());
    blases.push_back(std::move(blas));
  }
  build.blas = &blases[place];
  build.place = place;
  builds.push_back(build);
  --budgetBuilds;
  budgetTriangles -= triangles;
  insertMesh(MeshSlot{mesh.serial, 1, build.blas->address, build.blas->vertices, build.blas->indices, static_cast<uint32_t>(frameNumber), place});
  makingMs += std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - makeStart).count();
  return findMesh(mesh.serial);
}

RayTracing::Blas *RayTracing::structureForModel(Model const &model) {
  auto found = modelStructures.find(&model);
  if (found != modelStructures.end()) {
    found->second.lastUsed = frameNumber;
    return &found->second;
  }
  // A model is built whatever the budget is (there are few of them, and they are built once).
  Blas blas;
  blas.vertices = model.getVertexAddress();
  blas.indices = model.getIndexAddress();
  blas.triangles = model.getTriangleCount();
  blas.lastUsed = frameNumber;
  blas.kind = 2;

  vk::AccelerationStructureGeometryTrianglesDataKHR triangleData{.vertexFormat = vk::Format::eR32G32B32Sfloat,
                                                                 .vertexData = blas.vertices,
                                                                 .vertexStride = model.getVertexStride(),
                                                                 .maxVertex = model.getVertexCount() - 1,
                                                                 .indexType = vk::IndexType::eUint32,
                                                                 .indexData = blas.indices};
  Build build;
  build.geometry = vk::AccelerationStructureGeometryKHR{.geometryType = vk::GeometryTypeKHR::eTriangles,
                                                        .geometry = triangleData,
                                                        .flags = vk::GeometryFlagBitsKHR::eOpaque};
  build.info = vk::AccelerationStructureBuildGeometryInfoKHR{.type = vk::AccelerationStructureTypeKHR::eBottomLevel,
                                                             .flags = vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastTrace,
                                                             .mode = vk::BuildAccelerationStructureModeKHR::eBuild,
                                                             .geometryCount = 1,
                                                             .pGeometries = &build.geometry};
  build.range = vk::AccelerationStructureBuildRangeInfoKHR{.primitiveCount = blas.triangles};
  vk::AccelerationStructureBuildSizesInfoKHR const sizes =
      device.getDevice().getAccelerationStructureBuildSizesKHR(vk::AccelerationStructureBuildTypeKHR::eDevice, build.info, blas.triangles);
  build.scratchSize = alignUp(sizes.buildScratchSize, device.getAccelerationStructureScratchAlignment());

  allocate(blas, sizes.accelerationStructureSize);
  liveTriangles += blas.triangles;
  liveBytes += uint64_t{blas.unitCount} * UNIT;
  auto [entry, inserted] = modelStructures.emplace(&model, std::move(blas));
  build.blas = &entry->second;
  builds.push_back(build);
  return build.blas;
}

void RayTracing::dropOld(bool sweep) {
  // What was dropped a few frames ago can be freed: no frame in flight uses it any more.
  while (!retired.empty() && retired.front().frame + framesInFlight + 1 <= frameNumber) {
    release(retired.front().blas);
    retired.pop_front();
  }
  // (While the list of meshes is kept from the last frame nothing asks for the structures: they are not looked at, or they would all be dropped.)
  if (!sweep) {
    return;
  }
  // (The table is looked through an eighth of it a frame, so that what is kept for a hundred frames is dropped a few frames late, and no frame pays for all of it.)
  uint32_t const size = static_cast<uint32_t>(meshTable.size());
  uint32_t const count = std::max<uint32_t>(size / 8, 1);
  uint32_t const now = static_cast<uint32_t>(frameNumber);
  // (Near the limit of memory what is not asked for is let go of soon: what is wanted instead is waiting.)
  uint32_t const keep = liveBytes + liveBytes / 8 > maxBytes ? std::min<uint32_t>(keepFrames, 8) : keepFrames;
  for (uint32_t n = 0; n < count; ++n) {
    MeshSlot &slot = meshTable[sweepPosition];
    sweepPosition = (sweepPosition + 1) % size;
    if (slot.serial == 0 || slot.serial == ERASED || now - slot.lastUsed <= keep) {
      continue;
    }
    Blas &blas = blases[slot.blas];
    liveTriangles -= blas.triangles;
    liveBytes -= uint64_t{blas.unitCount} * UNIT;
    retired.push_back({std::move(blas), frameNumber});
    freeBlases.push_back(slot.blas);
    slot.serial = ERASED;
    --meshLive;
  }
}

void RayTracing::stage(VkTransformMatrixKHR const &transform, uint8_t mask, float distance2, vk::DeviceAddress address, vk::DeviceAddress vertices,
                       vk::DeviceAddress indices, uint32_t kind, glm::vec3 const &tint, uint32_t place, std::size_t at) {
  bool const replace = at < stagedInstances.size();
  VkAccelerationStructureInstanceKHR &instance = replace ? stagedInstances[at] : stagedInstances.emplace_back();
  std::memset(&instance, 0, sizeof(instance));
  instance.transform = transform;
  instance.instanceCustomIndex = static_cast<uint32_t>(replace ? at : stagedInstances.size() - 1);
  instance.mask = mask;
  instance.instanceShaderBindingTableRecordOffset = 0;
  // A surface is hit from either side (a shadow ray starts outside the surface that casts it, but a thin model has no inside), and every triangle counts: nothing
  // is see-through here, so no ray has to ask whether it hit anything (see the shaders).
  instance.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR | VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR;
  instance.accelerationStructureReference = address;
  if (replace) {
    stagedEntries[at] = InstanceEntry{vertices, indices, kind, {tint.r, tint.g, tint.b}};
    stagedDistances[at] = distance2;
    stagedPlaces[at] = place;
    return;
  }
  stagedEntries.push_back(InstanceEntry{vertices, indices, kind, {tint.r, tint.g, tint.b}});
  stagedDistances.push_back(distance2);
  stagedPlaces.push_back(place);
}

uint32_t RayTracing::compact(vk::raii::CommandBuffer const &commandBuffer, Slot &slot, bool apply) {
  // The sizes of the structures this slot's last frame built (its fence was waited on, so they are there) are read, and each one that comes to fewer units than it holds
  // is copied into a place of its own of that size, and the instances that name it are pointed at the copy. The old one is let go of after the frames that may still use it.
  // The copies are made when the list of instances is made again anyway (`apply`), or after a little while: pointing the instances at them changes the top level
  // structure, which then has to be built whole, and in a moving camera's frames that was every frame.
  uint32_t swapped = 0;
  if (!slot.compactPending.empty()) {
    uint32_t const asked = static_cast<uint32_t>(slot.compactPending.size());
    auto [result, sizes] = slot.compactQueries.getResults<uint64_t>(0, asked, asked * sizeof(uint64_t), sizeof(uint64_t), vk::QueryResultFlagBits::e64);
    if (result == vk::Result::eSuccess) {
      if (compactSizes.empty()) {
        compactSizesFrom = frameNumber;
      }
      for (uint32_t i = 0; i < asked; ++i) {
        if (sizes[i] != 0) {
          compactSizes.push_back({slot.compactPending[i].place, slot.compactPending[i].serial, sizes[i]});
        }
      }
    }
    slot.compactPending.clear();
  }
  if (compactSizes.empty()) {
    return 0;
  }
  constexpr uint64_t WAIT_FRAMES = 30;
  static bool const immediate = std::getenv("GAME_NO_COMPACT_DEFER") != nullptr; // (to compare: the copies are made at once)
  bool const tight = liveBytes + liveBytes / 8 > maxBytes;
  if (!apply && !tight && !immediate && frameNumber - compactSizesFrom < WAIT_FRAMES) {
    return 0;
  }
  {
    // (What was built in the frames before is read by the copies.)
    vk::MemoryBarrier2 builtBefore{.srcStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
                                   .srcAccessMask = vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
                                   .dstStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
                                   .dstAccessMask = vk::AccessFlagBits2::eAccelerationStructureReadKHR};
    commandBuffer.pipelineBarrier2(vk::DependencyInfo{.memoryBarrierCount = 1, .pMemoryBarriers = &builtBefore});
    for (CompactSize const &request : compactSizes) {
      MeshSlot *held = findMesh(request.serial);
      if (!held || held->blas != request.place) {
        continue; // (dropped since)
      }
      Blas &old = blases[request.place];
      if ((request.bytes + UNIT - 1) / UNIT >= old.unitCount) {
        continue;
      }
      Blas small;
      small.triangles = old.triangles;
      small.lastUsed = old.lastUsed;
      small.serial = old.serial;
      small.vertices = old.vertices;
      small.indices = old.indices;
      small.kind = old.kind;
      allocate(small, request.bytes);
      commandBuffer.copyAccelerationStructureKHR(vk::CopyAccelerationStructureInfoKHR{.src = *old.handle,
                                                                                    .dst = *small.handle,
                                                                                    .mode = vk::CopyAccelerationStructureModeKHR::eCompact});
      liveBytes += uint64_t{small.unitCount} * UNIT;
      liveBytes -= uint64_t{old.unitCount} * UNIT;
      held->address = small.address;
      retired.push_back({std::move(old), frameNumber});
      old = std::move(small);
      ++swapped;
    }
  }
  compactSizes.clear();
  return swapped;
}

// A mesh that waits for a structure takes the place (or the memory) of one that is in the list only when it is clearly nearer than it: by a chunk, or a tenth of the distance.
// (A ring of meshes at nearly the same distance, as the sea's chunks are, held the memory's edge: the nearest waiting one was always a little nearer than the farthest
// held one, so every frame built one and let go of another, 3 or 4 builds a frame for ever for no change in the picture.)
static bool clearlyNearer(float distance2, float than2) {
  float const than = std::sqrt(than2);
  return std::sqrt(distance2) + std::max(16.0f, 0.1f * than) < than;
}

void RayTracing::record(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame) {
  Slot &slot = slots[frame];
  recordStart = std::chrono::steady_clock::now();
  makingMs = 0.0f;
  dropOld(false);
  // (Each frame's queries are reset before they are written; the sizes of the last use of the slot are read first.)
  uint32_t const compacted = compact(commandBuffer, slot, !keeping);
  commandBuffer.resetQueryPool(*slot.compactQueries, 0, COMPACT_QUERIES);

  builds.clear();
  stats.waiting = 0;
  stats.cut = 0;
  stats.swapped = 0;
  stats.dropped = 0;
  uint32_t budgetBuilds = maxBuilds;
  uint64_t budgetTriangles = maxBuildTriangles;
  // The top level structure's room is shared with the models of the frame, which have places of their own at the end.
  std::size_t const limit = MAX_INSTANCES > modelCandidates.size() ? MAX_INSTANCES - modelCandidates.size() : 0;
  bool listChanged = !keeping; // (whether the list's instances are not what the slots' top level structures were last built from)
  if (keeping) {
    // The list of meshes is the last frame's: its instances are still there, and what waits for a structure goes on being built.
    // (If what waits is held up by the memory limit, the list is made again now and then: that is a frame that lets go of the structures nothing asks for.)
    if (!missing.empty() && liveBytes + liveBytes / 8 > maxBytes && frameNumber - rebuiltFrame > 60) {
      meshSetLacking = true; // (it is told to the world as a list that is not there: the next frame gives the meshes again)
      rebuiltFrame = frameNumber;
    }
    stagedInstances.resize(persistentCount);
    stagedEntries.resize(persistentCount);
    stagedDistances.resize(persistentCount);
    stagedPlaces.resize(persistentCount);
    if (compacted > 0) {
      // (Some of the structures were copied small: the instances of the list point at the copies.)
      for (uint32_t i = 0; i < persistentCount; ++i) {
        if (stagedPlaces[i] != NO_PLACE) {
          stagedInstances[i].accelerationStructureReference = blases[stagedPlaces[i]].address;
        }
      }
      listChanged = true;
    }
    meshSetBuilt = false;
  } else {
    stagedInstances.clear();
    stagedEntries.clear();
    stagedDistances.clear();
    stagedPlaces.clear();
    missing.clear();
    meshSetBuilt = true;
    meshSetValid = true;
    rebuiltFrame = frameNumber;

    // Every mesh that has a structure becomes an instance; the ones that have not are kept to be built, nearest first (a sort of only those: most frames have
    // few). The table is read ahead of the walk, which is a memory access for each mesh: that is all the work of a frame in which nothing is new.
    constexpr std::size_t AHEAD = 12;
    uint32_t const now = static_cast<uint32_t>(frameNumber);
    uint32_t const tableMask = static_cast<uint32_t>(meshTable.size()) - 1;
    std::size_t const total = candidates.size();
    for (std::size_t i = 0; i < total; ++i) {
      if (i + AHEAD < total) {
        __builtin_prefetch(&meshTable[(candidates[i + AHEAD].mesh.serial * 2654435761u) & tableMask]);
      }
      Candidate const &candidate = candidates[i];
      if (MeshSlot *found = findMesh(candidate.mesh.serial)) {
        found->lastUsed = now;
        stage(candidate.transform, candidate.mask, candidate.distance2, found->address, found->vertices, found->indices, found->kind, glm::vec3(0.0f), found->blas);
      } else {
        missing.emplace_back(candidate.distance2, static_cast<uint32_t>(i));
      }
    }
    if (items && !items->empty()) {
      stageItems(now);
    }
    // What has not been asked for in a while is dropped now, after the ones that are in the list were marked as asked for: a list that was kept for a hundred frames or more
    // (the camera still) had its structures marked in the frame that made it, and the walk that looks at an eighth of the table, run before the list was gone through,
    // dropped an eighth of what the list holds in the first frame after, which then took all the frames its builds are spread over to be made again (thousands of
    // structures: a part of the shadows and reflections left out, and the builds' CPU time, for a second or two after the camera moved).
    dropOld(true);
  }

  std::size_t const sizeBeforeBuilds = stagedInstances.size();

  // The nearest of the ones without a structure are built, as many as the budget allows; the rest wait for the next frames. (The budget goes by the nearest first
  // because that is what the picture shows. A few times the number of builds are looked at: some of them are left out by the budget of triangles.)
  if (!missing.empty()) {
    std::size_t const looked = std::min<std::size_t>(missing.size(), std::size_t{maxBuilds} * 4);
    auto const nearer = [](std::pair<float, uint32_t> const &a, std::pair<float, uint32_t> const &b) { return a.first < b.first; };
    if (looked < missing.size()) {
      std::nth_element(missing.begin(), missing.begin() + static_cast<std::ptrdiff_t>(looked), missing.end(), nearer);
    }
    std::sort(missing.begin(), missing.begin() + static_cast<std::ptrdiff_t>(looked), nearer);
    // A full list (the top level structure's limit) holds the nearest meshes: one that waits for a structure and is nearer than the farthest instance takes that one's
    // place. (Without it the list was closed to a new mesh for as long as the farther ones held it: a chunk that changed near the eye, a platform built on the sea, had no
    // shadow and no reflection until the eye moved far enough for some of the others to go out of reach.)
    constexpr std::size_t NO_SPOT = static_cast<std::size_t>(-1);
    std::vector<uint32_t> farthest; // the staged instances' indices, the farthest first (made when the list is full, or the memory is, and a mesh waits)
    std::size_t farthestNext = 0;
    bool farthestMade = false;
    std::size_t const meshInstances = stagedInstances.size();
    float farthestDistance2 = -1.0f; // (the farthest instance of a mesh that was in the list: if a waiting mesh is not nearer than it, the list stays as it is)
    bool farthestKnown = false;
    auto const knowFarthest = [&] {
      if (!farthestKnown) {
        farthestKnown = true;
        for (std::size_t k = 0; k < meshInstances; ++k) {
          farthestDistance2 = std::max(farthestDistance2, stagedDistances[k]);
        }
      }
    };
    std::vector<std::size_t> freeSpots; // instances that were made inactive to let go of their structures: the places of the next ones
    auto const makeFarthest = [&] {
      if (farthestMade) {
        return;
      }
      farthestMade = true;
      std::size_t const count = std::min<std::size_t>(std::size_t{maxBuilds} * 2, meshInstances);
      farthest.resize(meshInstances);
      for (std::size_t k = 0; k < meshInstances; ++k) {
        farthest[k] = static_cast<uint32_t>(k);
      }
      auto const farther = [&](uint32_t a, uint32_t b) { return stagedDistances[a] > stagedDistances[b]; };
      std::partial_sort(farthest.begin(), farthest.begin() + static_cast<std::ptrdiff_t>(count), farthest.end(), farther);
      farthest.resize(count);
    };
    auto const spotFor = [&](float distance2) -> std::size_t {
      if (!freeSpots.empty()) {
        std::size_t const spot = freeSpots.back();
        freeSpots.pop_back();
        return spot;
      }
      if (stagedInstances.size() < limit) {
        return stagedInstances.size(); // (at the end)
      }
      makeFarthest();
      if (farthestNext < farthest.size() && clearlyNearer(distance2, stagedDistances[farthest[farthestNext]])) {
        return farthest[farthestNext++];
      }
      return NO_SPOT;
    };
    // The memory budget is full and a mesh that is nearer than some that hold it waits: the structures that nothing in the list uses are let go of first (the meshes that
    // were cut, or are not asked for any more), then the farthest instances', which are made inactive (and every other instance that names the same structure). What is
    // let go of is freed after the frames that may still trace it, like a dropped one. (Without it, with the memory full, a chunk that changed near the eye waited for a
    // structure for as long as the far ones, which are asked for in every list, held the budget.)
    std::vector<uint8_t> inList; // by place: whether the list (or a build of this frame) holds the structure
    std::size_t unusedScan = 0;
    bool inListMade = false;
    auto const letGo = [&](std::size_t place) {
      Blas &blas = blases[place];
      MeshSlot *held = findMesh(blas.serial);
      if (!held || held->blas != place) {
        return;
      }
      liveTriangles -= blas.triangles;
      liveBytes -= uint64_t{blas.unitCount} * UNIT;
      retired.push_back({std::move(blas), frameNumber});
      freeBlases.push_back(static_cast<uint32_t>(place));
      held->serial = ERASED;
      --meshLive;
    };
    auto const makeRoom = [&](float distance2) -> bool {
      if (!inListMade) {
        inListMade = true;
        inList.assign(blases.size(), 0);
        for (std::size_t k = 0; k < stagedInstances.size(); ++k) {
          if (stagedPlaces[k] != NO_PLACE) {
            inList[stagedPlaces[k]] = 1;
          }
        }
        for (Build const &made : builds) {
          if (made.place != NO_PLACE) {
            inList[made.place] = 1;
          }
        }
      }
      while (liveBytes + buildNeededBytes > maxBytes && unusedScan < meshTable.size()) {
        MeshSlot const &slot = meshTable[unusedScan++];
        if (slot.serial == 0 || slot.serial == ERASED || (slot.blas < inList.size() && inList[slot.blas])) {
          continue;
        }
        letGo(slot.blas);
        ++stats.dropped;
      }
      if (liveBytes + buildNeededBytes <= maxBytes) {
        return true;
      }
      knowFarthest();
      if (!clearlyNearer(distance2, farthestDistance2)) {
        return false; // (nothing that is held is worth less than this one: the memory stays as it is, and the farthest are not sorted for it)
      }
      makeFarthest();
      constexpr std::size_t MOST_PER_MESH = 16;
      std::vector<uint32_t> let;
      std::size_t taken = 0;
      while (liveBytes + buildNeededBytes > maxBytes && farthestNext < farthest.size() && taken < MOST_PER_MESH &&
             clearlyNearer(distance2, stagedDistances[farthest[farthestNext]])) {
        std::size_t const index = farthest[farthestNext++];
        uint32_t const place = stagedPlaces[index];
        if (place == NO_PLACE || !inList[place]) {
          continue;
        }
        letGo(place);
        inList[place] = 0;
        let.push_back(place);
        ++taken;
        ++stats.dropped;
      }
      if (!let.empty()) {
        // (Every instance of the list that names one of them is made inactive: a spare has no structure, as the models' padding has.)
        std::vector<uint8_t> dead(blases.size(), 0);
        for (uint32_t place : let) {
          dead[place] = 1;
        }
        for (std::size_t k = 0; k < meshInstances; ++k) {
          uint32_t const place = stagedPlaces[k];
          if (place == NO_PLACE || !dead[place]) {
            continue;
          }
          VkAccelerationStructureInstanceKHR &instance = stagedInstances[k];
          std::memset(&instance, 0, sizeof(instance));
          instance.transform.matrix[0][0] = instance.transform.matrix[1][1] = instance.transform.matrix[2][2] = 1.0f;
          instance.instanceCustomIndex = static_cast<uint32_t>(k);
          stagedEntries[k] = InstanceEntry{};
          stagedDistances[k] = 0.0f;
          stagedPlaces[k] = NO_PLACE;
          freeSpots.push_back(k);
        }
      }
      return liveBytes + buildNeededBytes <= maxBytes;
    };
    std::size_t waiting = 0; // the ones looked at that stay in the list, which are kept at its front
    // With the memory full and nothing held worth less than what waits, every candidate asked the driver for its size just to be told there was no room (a few
    // microseconds each, hundreds of them in every frame, for as long as it lasted): after a few in a row that found none, the rest of the frame's do not try.
    constexpr int MOST_BLOCKED = 8;
    int blocked = 0;
    for (std::size_t i = 0; i < looked; ++i) {
      Candidate const &candidate = candidates[missing[i].second];
      if (stagedInstances.size() >= limit) {
        knowFarthest();
      }
      bool const roomFor = stagedInstances.size() < limit || !freeSpots.empty() || clearlyNearer(candidate.distance2, farthestDistance2);
      // (A mesh that was added twice, not one after the other, is here twice: the second finds what the first built.)
      MeshSlot *made = findMesh(candidate.mesh.serial);
      if (!made && roomFor && blocked < MOST_BLOCKED) {
        made = makeStructureForMesh(candidate.mesh, budgetBuilds, budgetTriangles);
        for (int attempt = 0; !made && buildBlockedByMemory && attempt < 3; ++attempt) {
          if (!makeRoom(candidate.distance2)) {
            break;
          }
          made = makeStructureForMesh(candidate.mesh, budgetBuilds, budgetTriangles);
        }
        blocked = made ? 0 : (buildBlockedByMemory ? blocked + 1 : blocked);
      }
      if (made && inListMade) {
        // (What was made after the list of places in use was: it is in use, whether it gets a place in the list or not, since it is in this frame's builds.)
        if (made->blas >= inList.size()) {
          inList.resize(blases.size(), 0);
        }
        inList[made->blas] = 1;
      }
      std::size_t const spot = made && roomFor ? spotFor(candidate.distance2) : NO_SPOT;
      if (spot != NO_SPOT) {
        stage(candidate.transform, candidate.mask, candidate.distance2, made->address, made->vertices, made->indices, made->kind, glm::vec3(0.0f), made->blas, spot);
        if (spot < sizeBeforeBuilds) {
          ++stats.swapped;
        }
      } else {
        missing[waiting++] = missing[i];
      }
    }
    missing.erase(missing.begin() + static_cast<std::ptrdiff_t>(waiting), missing.begin() + static_cast<std::ptrdiff_t>(looked));
  }

  if (stagedInstances.size() != sizeBeforeBuilds || stats.swapped > 0 || stats.dropped > 0) {
    listChanged = true; // (structures were made for meshes that did not have one: they are instances now)
  }

  // More than the top level structure holds (with the models): the farthest are left out, and what waits for a structure is not wanted any more.
  if (!keeping) {
    listReach2 = std::numeric_limits<float>::infinity();
    listEye = eye;
  }
  if (stagedInstances.size() > limit) {
    listChanged = true;
    stats.cut = static_cast<uint32_t>(stagedInstances.size() - limit);
    std::vector<float> sorted(stagedDistances);
    std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(limit), sorted.end());
    float const cutoff = sorted[limit];
    listReach2 = cutoff; // (a mesh at this distance or less may be in the list: it is what a chunk's change is compared with, see World::setMeshes())
    std::size_t kept = 0;
    std::size_t const staged = stagedInstances.size();
    // Everything nearer than the cutoff is kept; of the ones at exactly the cutoff (the several meshes of a chunk are as far as each other) only as many as fill the list,
    // in the list's order. (The count of the nearer ones has to be known first: taking the ties as they came filled the list before the last of the nearer ones, which
    // were then left out: a chunk next to the eye that was built this frame has its instance near the end of the list, or in the place of a far one.)
    std::size_t nearer = 0;
    for (std::size_t i = 0; i < staged; ++i) {
      nearer += stagedDistances[i] < cutoff ? 1 : 0;
    }
    std::size_t ties = limit > nearer ? limit - nearer : 0;
    for (std::size_t i = 0; i < staged; ++i) {
      bool const tie = stagedDistances[i] == cutoff && ties > 0;
      if (stagedDistances[i] < cutoff || tie) {
        ties -= tie ? 1 : 0;
        stagedInstances[kept] = stagedInstances[i];
        stagedInstances[kept].instanceCustomIndex = static_cast<uint32_t>(kept);
        stagedEntries[kept] = stagedEntries[i];
        stagedDistances[kept] = stagedDistances[i];
        stagedPlaces[kept] = stagedPlaces[i];
        ++kept;
      }
    }
    stagedInstances.resize(kept);
    stagedEntries.resize(kept);
    stagedDistances.resize(kept);
    stagedPlaces.resize(kept);
  }
  if (stagedInstances.size() >= limit && !missing.empty()) {
    // The list is full: what waits for a structure is wanted only if it is nearer than the farthest instance (it takes that one's place when it is built).
    float farthestNow = -1.0f;
    for (std::size_t k = 0; k < stagedInstances.size(); ++k) {
      farthestNow = std::max(farthestNow, stagedDistances[k]);
    }
    std::size_t kept = 0;
    for (std::size_t k = 0; k < missing.size(); ++k) {
      if (clearlyNearer(missing[k].first, farthestNow)) {
        missing[kept++] = missing[k];
      }
    }
    missing.erase(missing.begin() + static_cast<std::ptrdiff_t>(kept), missing.end());
  }
  stats.waiting = static_cast<uint32_t>(missing.size());
  persistentCount = static_cast<uint32_t>(stagedInstances.size());
  if (listChanged) {
    ++listVersion;
  }

  // GAME_CHECK_RT_LIST=1: now and then the list that the top level structure is made from (the instances of the meshes, kept from frame to frame while the list is) is
  // compared with what the table of structures and the candidates say: an instance must name the structure its mesh has now, and every candidate that has a structure
  // and is nearer than the list's cut must be an instance.
  // (=2: in every frame, and only a frame that has something near that the structure lacks says so)
  static int const checkList = std::getenv("GAME_CHECK_RT_LIST") ? std::atoi(std::getenv("GAME_CHECK_RT_LIST")) : 0;
  if (checkList > 0 && (checkList >= 2 || frameNumber % 30 == 0)) {
    std::unordered_set<uint32_t> instanced;
    std::size_t stale = 0;
    std::size_t inactive = 0;
    for (uint32_t i = 0; i < persistentCount; ++i) {
      uint32_t const place = stagedPlaces[i];
      if (place == NO_PLACE) {
        ++inactive;
        continue;
      }
      Blas const &blas = blases[place];
      MeshSlot const *held = findMesh(blas.serial);
      if (!held || held->blas != place || held->address != stagedInstances[i].accelerationStructureReference || blas.address != stagedInstances[i].accelerationStructureReference) {
        ++stale;
      }
      instanced.insert(blas.serial);
    }
    std::size_t lost = 0;
    std::size_t lostNear = 0;
    std::size_t unbuilt = 0;
    std::size_t unbuiltNear = 0;
    for (Candidate const &candidate : candidates) {
      bool const inside = candidate.distance2 < listReach2;
      bool const near = candidate.distance2 < 100.0f * 100.0f;
      if (!findMesh(candidate.mesh.serial)) {
        unbuilt += inside ? 1 : 0;
        unbuiltNear += near ? 1 : 0;
      } else if (!instanced.count(candidate.mesh.serial)) {
        lost += inside ? 1 : 0;
        lostNear += near ? 1 : 0;
        if (near && checkList >= 2) {
          MeshSlot const *held = findMesh(candidate.mesh.serial);
          std::fprintf(stderr, "  lost near: serial %u at %.1f blocks, mask %u, structure at place %u (last used %u, now %llu), position %.0f %.0f %.0f, in missing: %d\n",
                       candidate.mesh.serial, static_cast<double>(std::sqrt(candidate.distance2)), static_cast<unsigned>(candidate.mask), held->blas, held->lastUsed,
                       static_cast<unsigned long long>(frameNumber), static_cast<double>(candidate.transform.matrix[0][3]), static_cast<double>(candidate.transform.matrix[1][3]),
                       static_cast<double>(candidate.transform.matrix[2][3]),
                       static_cast<int>(std::any_of(missing.begin(), missing.end(), [&](std::pair<float, uint32_t> const &m) { return candidates[m.second].mesh.serial == candidate.mesh.serial; })));
        }
      }
    }
    if (checkList < 2 || stale > 0 || lostNear > 0 || unbuiltNear > 0) {
      std::fprintf(stderr, "RT list check (frame %llu, %s): %u instances, %zu stale, %zu inactive; candidates %zu: %zu inside the cut lost (%zu within 100 blocks), %zu inside without a structure (%zu within 100); %.0f of %.0f MB%s, waiting %zu, built %zu\n",
                   static_cast<unsigned long long>(frameNumber), keeping ? "kept" : "made", persistentCount, stale, inactive, candidates.size(), lost, lostNear, unbuilt, unbuiltNear,
                   static_cast<double>(liveBytes) / 1.0e6, static_cast<double>(maxBytes) / 1.0e6, liveBytes + liveBytes / 8 > maxBytes ? " (tight)" : "", missing.size(), builds.size());
    }
  }

  // The models of the frame go after the list of meshes (the structures of models are made as they are asked for: there are few of them).
  for (Candidate const &candidate : modelCandidates) {
    if (stagedInstances.size() >= MAX_INSTANCES) {
      break;
    }
    Blas *blas = structureForModel(*candidate.model);
    stage(candidate.transform, candidate.mask, candidate.distance2, blas->address, blas->vertices, blas->indices, blas->kind, candidate.model->getAverageColor(),
          NO_PLACE);
  }
  uint32_t const activeCount = static_cast<uint32_t>(stagedInstances.size());
  // Inactive instances (no structure) after the models, up to a multiple of a few: the structure can only be refitted with the same number of instances, and the
  // models are the items on the belts, which come and go. Without them every item that left a belt made the structure be built whole.
  constexpr uint32_t MODEL_SLOTS = 32;
  if (activeCount > persistentCount) {
    while ((stagedInstances.size() - persistentCount) % MODEL_SLOTS != 0 && stagedInstances.size() < MAX_INSTANCES) {
      VkAccelerationStructureInstanceKHR &spare = stagedInstances.emplace_back();
      std::memset(&spare, 0, sizeof(spare));
      spare.transform.matrix[0][0] = spare.transform.matrix[1][1] = spare.transform.matrix[2][2] = 1.0f;
      spare.instanceCustomIndex = static_cast<uint32_t>(stagedInstances.size() - 1);
      stagedEntries.push_back(InstanceEntry{});
      stagedDistances.push_back(0.0f);
      stagedPlaces.push_back(NO_PLACE);
    }
  }
  uint32_t const count = static_cast<uint32_t>(stagedInstances.size());
  // What the slot's top level structure has to be given: nothing, if it was built from these very instances (the list as it was, and the same models in the same places:
  // rebuilding it was a fifth of the GPU's frame with the rays far-reaching); only the models' part, as a refit, if the list is the same and the models only moved;
  // everything otherwise.
  uint64_t modelHash = 1469598103934665603ull;
  uint64_t shapeHash = 1469598103934665603ull;
  constexpr std::size_t TRANSFORM_WORDS = sizeof(VkTransformMatrixKHR) / sizeof(uint64_t);
  for (uint32_t i = persistentCount; i < count; ++i) {
    auto const *words = reinterpret_cast<uint64_t const *>(&stagedInstances[i]);
    for (std::size_t w = 0; w < sizeof(VkAccelerationStructureInstanceKHR) / sizeof(uint64_t); ++w) {
      modelHash = (modelHash ^ words[w]) * 1099511628211ull;
      if (w >= TRANSFORM_WORDS) {
        shapeHash = (shapeHash ^ words[w]) * 1099511628211ull; // (the custom index and mask, the flags, and the structure it names)
      }
    }
    auto const *entry = reinterpret_cast<uint64_t const *>(&stagedEntries[i]);
    for (std::size_t w = 0; w < sizeof(InstanceEntry) / sizeof(uint64_t); ++w) {
      modelHash = (modelHash ^ entry[w]) * 1099511628211ull;
    }
  }
  bool const sameList = slot.built && slot.builtListVersion == listVersion && slot.builtPersistent == persistentCount && slot.builtCount == count;
  uint32_t action = 2; // built whole
  if (sameList && slot.builtModelHash == modelHash && !noTopLevelSkip && !alwaysRefit) {
    action = 0;
  } else if (sameList && (persistentCount < count || alwaysRefit) && !noTopLevelSkip && !noRefit && slot.builtShapeHash == shapeHash) {
    // (A refit moves what is there. An item that came or went is an instance that went from none to a structure, or back, or to another one: the structure is built
    // whole then. The device was lost now and then, 7 seconds into the factory demo, with a read of address 0 in the shader that shades what a ray hit: an instance
    // that the refit left active after its entry in the table was cleared would do that.)
    action = 1;
  }
  // (The instances were made in the CPU's own memory and are copied whole: they live in memory the CPU only writes, which a read is very slow from, and the fields
  // that share a word (the custom index and the mask) would be written by reading it first.)
  if (count > 0 && action != 0) {
    uint32_t const from = action == 1 ? persistentCount : 0;
    std::memcpy(static_cast<char *>(slot.instances.map()) + std::size_t{from} * sizeof(VkAccelerationStructureInstanceKHR), stagedInstances.data() + from,
                std::size_t{count - from} * sizeof(VkAccelerationStructureInstanceKHR));
    std::memcpy(static_cast<char *>(slot.table.map()) + std::size_t{from} * sizeof(InstanceEntry), stagedEntries.data() + from, std::size_t{count - from} * sizeof(InstanceEntry));
  }
  stats.topLevelAction = action;
  stats.listBuilt = keeping ? 0 : 1;
  if (action != 0) {
    slot.built = true;
    slot.builtListVersion = listVersion;
    slot.builtPersistent = persistentCount;
    slot.builtCount = count;
    slot.builtModelHash = modelHash;
    slot.builtShapeHash = shapeHash;
  }

  stats.instances = activeCount;
  stats.built = static_cast<uint32_t>(builds.size());
  stats.geometries = meshLive + static_cast<uint32_t>(modelStructures.size());
  stats.triangles = liveTriangles;
  stats.bytes = liveBytes;

  // The scratch memory of the builds (each in a place of its own, so that they run side by side) and of the top level one, after them.
  vk::DeviceSize scratchNeeded = topScratchSize;
  for (Build const &build : builds) {
    scratchNeeded += build.scratchSize;
  }
  if (slot.scratch.getSize() < scratchNeeded) {
    // (The frame slot's last use is finished: its fence was waited on.)
    slot.scratch = Buffer(device, std::max(scratchNeeded, slot.scratch.getSize() * 2),
                          vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress, vk::MemoryPropertyFlagBits::eDeviceLocal);
  }
  vk::DeviceAddress const scratchBase = alignUp(slot.scratch.getAddress(), device.getAccelerationStructureScratchAlignment());

  // What the pool copied in this frame (the meshes' vertices and indices) is read by the builds.
  vk::MemoryBarrier2 uploads{.srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
                             .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                             .dstStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
                             .dstAccessMask = vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eAccelerationStructureReadKHR};
  commandBuffer.pipelineBarrier2(vk::DependencyInfo{.memoryBarrierCount = 1, .pMemoryBarriers = &uploads});

  if (!builds.empty()) {
    std::vector<vk::AccelerationStructureBuildGeometryInfoKHR> infos;
    std::vector<vk::AccelerationStructureBuildRangeInfoKHR const *> ranges;
    infos.reserve(builds.size());
    ranges.reserve(builds.size());
    vk::DeviceAddress scratch = scratchBase;
    for (Build &build : builds) {
      build.info.pGeometries = &build.geometry;
      build.info.dstAccelerationStructure = *build.blas->handle;
      build.info.scratchData = vk::DeviceOrHostAddressKHR(scratch);
      scratch += build.scratchSize;
      infos.push_back(build.info);
      ranges.push_back(&build.range);
    }
    auto const buildsStart = std::chrono::steady_clock::now();
    commandBuffer.buildAccelerationStructuresKHR(infos, ranges);
    float const recordingMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - buildsStart).count();
    makingMs += recordingMs;
    // (An average of the last frames, to guess what the builds of the next one will cost.)
    recordMsPerBuild = 0.8f * recordMsPerBuild + 0.2f * recordingMs / static_cast<float>(builds.size());
  }

  // The top level structure reads the bottom level ones that were just built.
  vk::MemoryBarrier2 bottomDone{.srcStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
                                .srcAccessMask = vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
                                .dstStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
                                .dstAccessMask = vk::AccessFlagBits2::eAccelerationStructureReadKHR};
  commandBuffer.pipelineBarrier2(vk::DependencyInfo{.memoryBarrierCount = 1, .pMemoryBarriers = &bottomDone});

  // What the structures built now come to when compacted is asked for (a mesh's: the models are few), and read when this slot is used again.
  {
    std::vector<vk::AccelerationStructureKHR> measured;
    for (Build const &build : builds) {
      if (build.place != NO_PLACE && measured.size() < COMPACT_QUERIES) {
        measured.push_back(*build.blas->handle);
        slot.compactPending.push_back({build.place, build.blas->serial});
      }
    }
    if (!measured.empty()) {
      commandBuffer.writeAccelerationStructuresPropertiesKHR(measured, vk::QueryType::eAccelerationStructureCompactedSizeKHR, *slot.compactQueries, 0);
    }
  }

  if (action != 0) {
    vk::AccelerationStructureGeometryInstancesDataKHR instancesData{.arrayOfPointers = vk::False, .data = slot.instances.getAddress()};
    vk::AccelerationStructureGeometryKHR geometry{.geometryType = vk::GeometryTypeKHR::eInstances, .geometry = instancesData};
    vk::AccelerationStructureBuildGeometryInfoKHR topInfo{.type = vk::AccelerationStructureTypeKHR::eTopLevel,
                                                          .flags = vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastTrace | vk::BuildAccelerationStructureFlagBitsKHR::eAllowUpdate,
                                                          .mode = action == 1 ? vk::BuildAccelerationStructureModeKHR::eUpdate : vk::BuildAccelerationStructureModeKHR::eBuild,
                                                          .srcAccelerationStructure = action == 1 ? *slot.topLevel : vk::AccelerationStructureKHR{},
                                                          .dstAccelerationStructure = *slot.topLevel,
                                                          .geometryCount = 1,
                                                          .pGeometries = &geometry,
                                                          .scratchData = scratchBase + (scratchNeeded - topScratchSize)};
    vk::AccelerationStructureBuildRangeInfoKHR const topRange{.primitiveCount = count};
    vk::AccelerationStructureBuildRangeInfoKHR const *topRanges = &topRange;
    commandBuffer.buildAccelerationStructuresKHR(topInfo, topRanges);

    // The scene's fragment shaders and the compute pass that works out the shafts of light trace against it next.
    vk::MemoryBarrier2 topDone{.srcStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
                               .srcAccessMask = vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
                               .dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader,
                               .dstAccessMask = vk::AccessFlagBits2::eAccelerationStructureReadKHR};
    commandBuffer.pipelineBarrier2(vk::DependencyInfo{.memoryBarrierCount = 1, .pMemoryBarriers = &topDone});
  }
  stats.cpuMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - recordStart).count();
  stats.buildCpuMs = makingMs;
}
