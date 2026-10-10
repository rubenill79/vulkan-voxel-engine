#include "Engine/RayTracing.hpp"

#include <algorithm>
#include <cstring>

#include "Engine/ModelRenderer.hpp"

namespace {

// Acceleration structures are placed at multiples of this many bytes of their page, and a page is this big (a structure that is bigger gets a page of its own).
constexpr vk::DeviceSize UNIT = 256;
constexpr vk::DeviceSize PAGE_BYTES = vk::DeviceSize{64} * 1024 * 1024;

// What the shaders read of an instance (RtInstance in common.slang has the same): the addresses of the vertices and the indices of the mesh it is a copy of.
struct InstanceEntry {
  uint64_t vertices;
  uint64_t indices;
  uint32_t kind;
  float tint[3]; // a model's average color (what a ray that hits it shows); unused for a mesh of the pool
};
static_assert(sizeof(InstanceEntry) == 32);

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
    : device(device), pool(pool), framesInFlight(framesInFlight) {
  // The top level structure is made for as many instances as there can be, once: the descriptor sets name it and never have to change.
  vk::AccelerationStructureGeometryInstancesDataKHR instancesData{.arrayOfPointers = vk::False};
  vk::AccelerationStructureGeometryKHR geometry{.geometryType = vk::GeometryTypeKHR::eInstances, .geometry = instancesData};
  vk::AccelerationStructureBuildGeometryInfoKHR info{.type = vk::AccelerationStructureTypeKHR::eTopLevel,
                                                     .flags = vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastTrace,
                                                     .mode = vk::BuildAccelerationStructureModeKHR::eBuild,
                                                     .geometryCount = 1,
                                                     .pGeometries = &geometry};
  vk::AccelerationStructureBuildSizesInfoKHR const sizes =
      device.getDevice().getAccelerationStructureBuildSizesKHR(vk::AccelerationStructureBuildTypeKHR::eDevice, info, MAX_INSTANCES);
  topScratchSize = alignUp(sizes.buildScratchSize, device.getAccelerationStructureScratchAlignment());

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
  }
}

void RayTracing::beginFrame(uint64_t number, glm::vec3 const &cameraPosition) {
  frameNumber = number;
  eye = cameraPosition;
  candidates.clear();
}

void RayTracing::addMesh(MeshRange const &mesh, glm::mat4 const &model, uint8_t mask) {
  if (mesh.indexCount < 3 || mesh.vertexCount == 0 || mesh.serial == 0) {
    return;
  }
  // (A chunk without a shadow mesh casts its shadows with its opaque faces, which reflections also look at: it is given for both, one after the other, and is one
  // instance.)
  if (!candidates.empty() && !candidates.back().model && candidates.back().mesh.serial == mesh.serial) {
    candidates.back().mask |= mask;
    return;
  }
  // The positions are read as snorm numbers (the 16-bit whole numbers, over 32767), so what the instance does to them is the draw's matrix
  // with the range's scale and that factor folded into its columns.
  glm::mat4 transform = model;
  for (int column = 0; column < 3; ++column) {
    transform[column] *= mesh.scale * 32767.0f;
  }
  candidates.push_back({mesh, nullptr, transform, glm::distance(eye, glm::vec3(model[3])), mask});
}

void RayTracing::addModel(Model const &model, glm::mat4 const &transform, uint8_t mask) {
  if (model.getTriangleCount() == 0) {
    return;
  }
  candidates.push_back({{}, &model, transform, glm::distance(eye, glm::vec3(transform[3])), mask});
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

RayTracing::Blas *RayTracing::structureForMesh(MeshRange const &mesh, uint32_t &budgetBuilds, uint64_t &budgetTriangles) {
  auto found = meshStructures.find(mesh.serial);
  if (found != meshStructures.end()) {
    found->second.lastUsed = frameNumber;
    return &found->second;
  }
  uint32_t const triangles = mesh.indexCount / 3;
  if (budgetBuilds == 0 || budgetTriangles < triangles) {
    return nullptr; // (a mesh that is bigger than the budget is built when it is first in line, which the nearest first order makes sure of)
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
  blas.lastUsed = frameNumber;
  blas.kind = 1;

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
  build.info = vk::AccelerationStructureBuildGeometryInfoKHR{.type = vk::AccelerationStructureTypeKHR::eBottomLevel,
                                                             .flags = vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastTrace,
                                                             .mode = vk::BuildAccelerationStructureModeKHR::eBuild,
                                                             .geometryCount = 1,
                                                             .pGeometries = &build.geometry};
  build.range = vk::AccelerationStructureBuildRangeInfoKHR{.primitiveCount = triangles};
  vk::AccelerationStructureBuildSizesInfoKHR const sizes =
      device.getDevice().getAccelerationStructureBuildSizesKHR(vk::AccelerationStructureBuildTypeKHR::eDevice, build.info, triangles);
  build.scratchSize = alignUp(sizes.buildScratchSize, device.getAccelerationStructureScratchAlignment());

  allocate(blas, sizes.accelerationStructureSize);
  liveTriangles += blas.triangles;
  liveBytes += uint64_t{blas.unitCount} * UNIT;
  auto [entry, inserted] = meshStructures.emplace(mesh.serial, std::move(blas));
  build.blas = &entry->second;
  builds.push_back(build);
  --budgetBuilds;
  budgetTriangles -= triangles;
  makingMs += std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - makeStart).count();
  return build.blas;
}

RayTracing::Blas *RayTracing::structureForModel(Model const &model, uint32_t &, uint64_t &) {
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

void RayTracing::dropOld() {
  // What was dropped a few frames ago can be freed: no frame in flight uses it any more.
  while (!retired.empty() && retired.front().frame + framesInFlight + 1 <= frameNumber) {
    release(retired.front().blas);
    retired.pop_front();
  }
  // (Looking at every structure is a walk through a big table: every few frames is soon enough for what is kept for a hundred.)
  if (frameNumber % 8 != 0) {
    return;
  }
  for (auto it = meshStructures.begin(); it != meshStructures.end();) {
    if (frameNumber - it->second.lastUsed > keepFrames) {
      liveTriangles -= it->second.triangles;
      liveBytes -= uint64_t{it->second.unitCount} * UNIT;
      retired.push_back({std::move(it->second), frameNumber});
      it = meshStructures.erase(it);
    } else {
      ++it;
    }
  }
}

void RayTracing::record(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame) {
  Slot &slot = slots[frame];
  recordStart = std::chrono::steady_clock::now();
  makingMs = 0.0f;
  dropOld();

  // The nearest first: they are what the picture shows, and what the budget of builds goes to. (Sorted by distances copied next to the candidates' places: the
  // candidates themselves are big.)
  order.clear();
  for (uint32_t i = 0; i < candidates.size(); ++i) {
    order.emplace_back(candidates[i].distance, i);
  }
  std::ranges::sort(order, [](std::pair<float, uint32_t> const &a, std::pair<float, uint32_t> const &b) { return a.first < b.first; });
  if (order.size() > MAX_INSTANCES) {
    order.resize(MAX_INSTANCES);
  }

  builds.clear();
  stats.waiting = 0;
  uint32_t budgetBuilds = maxBuilds;
  uint64_t budgetTriangles = maxBuildTriangles;
  auto *instances = static_cast<VkAccelerationStructureInstanceKHR *>(slot.instances.map());
  auto *table = static_cast<InstanceEntry *>(slot.table.map());
  uint32_t count = 0;
  for (auto const &[distance, place] : order) {
    Candidate const &candidate = candidates[place];
    Blas *blas = candidate.model ? structureForModel(*candidate.model, budgetBuilds, budgetTriangles)
                                 : structureForMesh(candidate.mesh, budgetBuilds, budgetTriangles);
    if (!blas) {
      ++stats.waiting;
      continue;
    }
    // (Made on the stack and copied whole: the instances live in memory the CPU only writes, which a read is very slow from, and the fields that share a word (the
    // custom index and the mask) would be written by reading it first.)
    VkAccelerationStructureInstanceKHR instance{};
    instance.transform = toTransform(candidate.transform);
    instance.instanceCustomIndex = count;
    instance.mask = candidate.mask;
    instance.instanceShaderBindingTableRecordOffset = 0;
    // A surface is hit from either side (a shadow ray starts outside the surface that casts it, but a thin model has no inside), and every triangle counts: nothing
    // is see-through here, so no ray has to ask whether it hit anything (see the shaders).
    instance.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR | VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR;
    instance.accelerationStructureReference = blas->address;
    std::memcpy(&instances[count], &instance, sizeof(instance));
    glm::vec3 const tint = candidate.model ? candidate.model->getAverageColor() : glm::vec3(0.0f);
    InstanceEntry const entry{blas->vertices, blas->indices, blas->kind, {tint.r, tint.g, tint.b}};
    std::memcpy(&table[count], &entry, sizeof(entry));
    ++count;
  }

  stats.instances = count;
  stats.built = static_cast<uint32_t>(builds.size());
  stats.geometries = static_cast<uint32_t>(meshStructures.size() + modelStructures.size());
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

  vk::AccelerationStructureGeometryInstancesDataKHR instancesData{.arrayOfPointers = vk::False, .data = slot.instances.getAddress()};
  vk::AccelerationStructureGeometryKHR geometry{.geometryType = vk::GeometryTypeKHR::eInstances, .geometry = instancesData};
  vk::AccelerationStructureBuildGeometryInfoKHR topInfo{.type = vk::AccelerationStructureTypeKHR::eTopLevel,
                                                        .flags = vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastTrace,
                                                        .mode = vk::BuildAccelerationStructureModeKHR::eBuild,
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
  stats.cpuMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - recordStart).count();
  stats.buildCpuMs = makingMs;
}
