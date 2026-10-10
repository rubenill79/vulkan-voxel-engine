#include "Engine/GpuDraws.hpp"

#include <algorithm>
#include <cstring>
#include <iostream>
#include <iterator>
#include <stdexcept>

#include "Engine/Material.hpp"
#include "Engine/ReadFile.hpp"

namespace {

constexpr uint32_t GROUP_SIZE = 64;
constexpr uint32_t KEYS = 6 * GpuDraws::MAX_PAGES;
// The words of the counters buffer after the draw counts (cull.slang's STAT_* are KEYS + these).
constexpr uint32_t STAT_HIDDEN = 0;
constexpr uint32_t STAT_OCCLUDED = 1;
constexpr uint32_t STAT_SHADOW_OCCLUDED = 2;
constexpr uint32_t STAT_SEEN = 3;
constexpr uint32_t STAT_SHADOW_CASTERS = 4;
constexpr uint32_t STAT_MAIN_MESHES = 5;
constexpr uint32_t STAT_MAIN_TRIANGLES = 6;
constexpr uint32_t STAT_SHADOW_TRIANGLES = 7;
constexpr uint32_t STAT_MIRROR_TRIANGLES = 8;
constexpr uint32_t STAT_MIRROR_MESHES = 9;
constexpr uint32_t COUNTER_WORDS = KEYS + 16;
constexpr vk::DeviceSize COMMAND_SIZE = sizeof(vk::DrawIndexedIndirectCommand);
// What a pass draws at most from one entry (the six groups of faces in a row, the chosen ones next to each other joined).
constexpr uint32_t COMMANDS_PER_ENTRY = 3;
constexpr auto HOST_VISIBLE = vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
// What the CPU reads (the counters, the check's commands) is in cached memory: reading write-combined memory is a trip over the bus for every few bytes.
constexpr auto HOST_READBACK = HOST_VISIBLE | vk::MemoryPropertyFlagBits::eHostCached;

struct UpdateParams {
  uint32_t count;
  uint32_t first;
};

} // namespace

void GpuDraws::ensureBuffer(Device const &device, Buffer &buffer, uint32_t &capacity, uint32_t needed, vk::DeviceSize elementSize,
                            vk::BufferUsageFlags usage, vk::MemoryPropertyFlags properties) {
  if (needed <= capacity && buffer.getBuffer()) {
    return;
  }
  uint32_t const grown = std::max<uint32_t>({needed + needed / 4, capacity * 2, 256});
  buffer = Buffer(device, vk::DeviceSize{grown} * elementSize, usage, properties);
  capacity = grown;
}

GpuDraws::GpuDraws(Device const &device, std::filesystem::path const &shaderDirectory, MeshPool const &pool, uint32_t framesInFlight)
    : device(device), pool(pool) {
  supported = device.supportsDrawIndirectCount();
  if (!supported) {
    return;
  }
  createPipelines(shaderDirectory);

  // (Nine storage buffers in a set: the table, the grid, the commands, the counters, the instances, two pictures and two lists of updates.)
  vk::DescriptorPoolSize storage{.type = vk::DescriptorType::eStorageBuffer, .descriptorCount = 9 * framesInFlight};
  vk::DescriptorPoolSize uniform{.type = vk::DescriptorType::eUniformBuffer, .descriptorCount = framesInFlight};
  std::array<vk::DescriptorPoolSize, 2> sizes{storage, uniform};
  vk::DescriptorPoolCreateInfo poolInfo{.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
                                        .maxSets = framesInFlight,
                                        .poolSizeCount = static_cast<uint32_t>(sizes.size()),
                                        .pPoolSizes = sizes.data()};
  descriptorPool = vk::raii::DescriptorPool(device.getDevice(), poolInfo);
  std::vector<vk::DescriptorSetLayout> layouts(framesInFlight, *setLayout);
  vk::DescriptorSetAllocateInfo allocInfo{
      .descriptorPool = *descriptorPool, .descriptorSetCount = framesInFlight, .pSetLayouts = layouts.data()};
  std::vector<vk::raii::DescriptorSet> sets = device.getDevice().allocateDescriptorSets(allocInfo);

  drawables = Buffer(device, vk::DeviceSize{CAPACITY} * sizeof(GpuDrawable), vk::BufferUsageFlagBits::eStorageBuffer,
                     vk::MemoryPropertyFlagBits::eDeviceLocal);
  slotPage.assign(CAPACITY, 0);
  pendingOf.assign(CAPACITY, UINT32_MAX);
  for (uint32_t frame = 0; frame < framesInFlight; ++frame) {
    Slot slot;
    slot.set = std::move(sets[frame]);
    slot.params = Buffer(device, sizeof(GpuCullParams), vk::BufferUsageFlagBits::eUniformBuffer, HOST_VISIBLE);
    slot.params.map();
    slot.counters = Buffer(device, vk::DeviceSize{COUNTER_WORDS} * sizeof(uint32_t),
                           vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eIndirectBuffer |
                               vk::BufferUsageFlagBits::eTransferDst | vk::BufferUsageFlagBits::eTransferSrc,
                           vk::MemoryPropertyFlagBits::eDeviceLocal);
    slot.countsReadback = Buffer(device, vk::DeviceSize{COUNTER_WORDS} * sizeof(uint32_t), vk::BufferUsageFlagBits::eTransferDst, HOST_READBACK);
    slot.countsReadback.map();
    slots.push_back(std::move(slot));
  }
}

void GpuDraws::createPipelines(std::filesystem::path const &shaderDirectory) {
  std::array<vk::DescriptorSetLayoutBinding, 10> bindings{};
  for (uint32_t i = 0; i < bindings.size(); ++i) {
    bindings[i] = {.binding = i,
                   .descriptorType = i == 0 ? vk::DescriptorType::eUniformBuffer : vk::DescriptorType::eStorageBuffer,
                   .descriptorCount = 1,
                   .stageFlags = vk::ShaderStageFlagBits::eCompute};
  }
  vk::DescriptorSetLayoutCreateInfo layoutInfo{.bindingCount = static_cast<uint32_t>(bindings.size()), .pBindings = bindings.data()};
  setLayout = vk::raii::DescriptorSetLayout(device.getDevice(), layoutInfo);
  vk::PushConstantRange pushRange{.stageFlags = vk::ShaderStageFlagBits::eCompute, .offset = 0, .size = sizeof(UpdateParams)};
  vk::PipelineLayoutCreateInfo pipelineLayoutInfo{
      .setLayoutCount = 1, .pSetLayouts = &*setLayout, .pushConstantRangeCount = 1, .pPushConstantRanges = &pushRange};
  pipelineLayout = vk::raii::PipelineLayout(device.getDevice(), pipelineLayoutInfo);

  std::vector<char> code = readFile(shaderDirectory / "cull.spv");
  vk::ShaderModuleCreateInfo moduleInfo{.codeSize = code.size(), .pCode = reinterpret_cast<uint32_t const *>(code.data())};
  vk::raii::ShaderModule shaderModule(device.getDevice(), moduleInfo);
  auto make = [&](char const *entry) {
    vk::ComputePipelineCreateInfo info{
        .stage = {.stage = vk::ShaderStageFlagBits::eCompute, .module = *shaderModule, .pName = entry}, .layout = *pipelineLayout};
    return vk::raii::Pipeline(device.getDevice(), nullptr, info);
  };
  cullPipeline = make("cullMain");
  cellPipeline = make("cellUpdateMain");
  drawablePipeline = make("drawableUpdateMain");
}

bool GpuDraws::fits() const {
  return pool.getPageCount() <= MAX_PAGES;
}

uint32_t GpuDraws::add(GpuDrawable drawable) {
  if (!supported) {
    return NO_SLOT;
  }
  uint32_t slot;
  if (!freeSlots.empty()) {
    slot = freeSlots.back();
    freeSlots.pop_back();
  } else if (tableEnd < CAPACITY) {
    slot = tableEnd++;
  } else {
    return NO_SLOT;
  }
  drawable.flags |= GpuDrawable::VALID;
  slotPage[slot] = drawable.page;
  if (pageEntries.size() <= drawable.page) {
    pageEntries.resize(drawable.page + 1, 0);
  }
  ++pageEntries[drawable.page];
  ++used;
  // (A slot written twice before a frame is recorded is written once: the later one.)
  DrawableUpdate update{slot, {0, 0, 0}, drawable};
  if (pendingOf[slot] != UINT32_MAX) {
    pendingDrawables[pendingOf[slot]] = update;
  } else {
    pendingOf[slot] = static_cast<uint32_t>(pendingDrawables.size());
    pendingDrawables.push_back(update);
  }
  return slot;
}

void GpuDraws::remove(uint32_t slot) {
  if (!supported || slot >= tableEnd) {
    return;
  }
  --pageEntries[slotPage[slot]];
  --used;
  freeSlots.push_back(slot);
  DrawableUpdate update{slot, {0, 0, 0}, GpuDrawable{}};
  update.drawable.page = slotPage[slot];
  update.drawable.flags = 0; // not valid: the culling leaves it
  if (pendingOf[slot] != UINT32_MAX) {
    pendingDrawables[pendingOf[slot]] = update;
  } else {
    pendingOf[slot] = static_cast<uint32_t>(pendingDrawables.size());
    pendingDrawables.push_back(update);
  }
}

void GpuDraws::clear() {
  if (!supported) {
    return;
  }
  for (uint32_t slot = 0; slot < tableEnd; ++slot) {
    // (Free slots too: nothing is left valid.)
    DrawableUpdate update{slot, {0, 0, 0}, GpuDrawable{}};
    update.drawable.flags = 0;
    if (pendingOf[slot] != UINT32_MAX) {
      pendingDrawables[pendingOf[slot]] = update;
    } else {
      pendingOf[slot] = static_cast<uint32_t>(pendingDrawables.size());
      pendingDrawables.push_back(update);
    }
  }
  freeSlots.clear();
  std::ranges::fill(pageEntries, 0);
  tableEnd = 0;
  used = 0;
  // (The entries that were written stay in the GPU's table, invalid, until a slot is written again; nothing reads past tableEnd.)
}

GpuCullParams &GpuDraws::beginFrame() {
  frameActive = true;
  params = GpuCullParams{};
  for (auto &list : pendingExpected) {
    list.clear();
  }
  return params;
}

void GpuDraws::expect(std::size_t list, std::vector<std::array<uint32_t, 4>> const &commands) {
  pendingExpected[list].insert(pendingExpected[list].end(), commands.begin(), commands.end());
}

void GpuDraws::setPictures(OcclusionBuffer const *camera, OcclusionBuffer const *sun, Material const *material) {
  chunkMaterial = material;
  occlusionValues.clear();
  shadowValues.clear();
  if (camera) {
    std::span<float const> values = camera->getDistances();
    occlusionValues.assign(values.begin(), values.end());
  }
  if (sun) {
    std::span<float const> values = sun->getDistances();
    shadowValues.assign(values.begin(), values.end());
  }
}

void GpuDraws::setCells(std::vector<GpuCellUpdate> const &updates, bool reset, uint32_t dimension, uint32_t layers) {
  if (reset) {
    pendingCells.clear();
    cellsReset = true;
  }
  pendingCells.insert(pendingCells.end(), updates.begin(), updates.end());
  gridDimension = dimension;
  gridLayers = layers;
}

void GpuDraws::ensureCells(uint32_t cellCount) {
  if (cellCount <= cellCapacity && cells.getBuffer()) {
    return;
  }
  cells = Buffer(device, vk::DeviceSize{cellCount} * sizeof(glm::uvec4), vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eTransferDst,
                 vk::MemoryPropertyFlagBits::eDeviceLocal);
  cellCapacity = cellCount;
  cellsReset = true; // (new memory holds nothing: every cell is sent again, by the caller's next reset)
}

void GpuDraws::record(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame) {
  Slot &slot = slots[frame];
  frameActive = false;
  slot.recorded = false;
  uint32_t const pages = std::min(pool.getPageCount(), MAX_PAGES);
  pageEntries.resize(std::max<std::size_t>(pageEntries.size(), pages), 0);

  // Where each segment of the commands is: one for each pass and page, with room for what every entry of the page can make.
  uint32_t start = 0;
  for (uint32_t key = 0; key < KEYS; ++key) {
    uint32_t const page = key % MAX_PAGES;
    slot.keyStart[key] = start;
    if (page < pages) {
      start += pageEntries[page] * COMMANDS_PER_ENTRY;
    }
  }
  slot.keyStart[KEYS] = start;
  slot.pageCount = pages;
  for (uint32_t key = 0; key <= KEYS; ++key) {
    params.keyBase[key / 4][static_cast<int>(key % 4)] = slot.keyStart[key];
  }
  params.counts.x = tableEnd;

  ensureBuffer(device, slot.commands, slot.commandCapacity, start, COMMAND_SIZE,
               vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eIndirectBuffer | vk::BufferUsageFlagBits::eTransferSrc,
               vk::MemoryPropertyFlagBits::eDeviceLocal);
  ensureBuffer(device, slot.instances, slot.instanceCapacity, std::max(tableEnd, 1u), sizeof(glm::mat4),
               vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eVertexBuffer, vk::MemoryPropertyFlagBits::eDeviceLocal);

  // The grid's copy, and what changed in it.
  uint32_t const gridCells = gridDimension * gridDimension * (gridLayers + 1);
  if (gridCells > 0) {
    ensureCells(gridCells);
  }
  bool const reset = cellsReset;
  cellsReset = false;
  uint32_t cellCount = 0;
  if (!pendingCells.empty() && cells.getBuffer()) {
    // A cell that changed twice is written once, with its last state (the scratch list says where each cell's last change is; it is left empty).
    if (latestScratch.size() != cellCapacity) {
      latestScratch.assign(cellCapacity, UINT32_MAX);
    }
    for (uint32_t i = 0; i < pendingCells.size(); ++i) {
      if (pendingCells[i].index < cellCapacity) {
        latestScratch[pendingCells[i].index] = i;
      }
    }
    uint32_t unique = 0;
    for (uint32_t i = 0; i < pendingCells.size(); ++i) {
      if (pendingCells[i].index < cellCapacity && latestScratch[pendingCells[i].index] == i) {
        ++unique;
      }
    }
    ensureBuffer(device, slot.cellUpdates, slot.cellUpdateCapacity, unique, sizeof(GpuCellUpdate), vk::BufferUsageFlagBits::eStorageBuffer, HOST_VISIBLE);
    auto *out = static_cast<GpuCellUpdate *>(slot.cellUpdates.map());
    for (uint32_t i = 0; i < pendingCells.size(); ++i) {
      uint32_t const cell = pendingCells[i].index;
      if (cell < cellCapacity && latestScratch[cell] == i) {
        out[cellCount++] = pendingCells[i];
      }
    }
    for (GpuCellUpdate const &update : pendingCells) {
      if (update.index < cellCapacity) {
        latestScratch[update.index] = UINT32_MAX;
      }
    }
  }
  pendingCells.clear();

  uint32_t const drawableCount = static_cast<uint32_t>(pendingDrawables.size());
  if (drawableCount > 0) {
    ensureBuffer(device, slot.drawableUpdates, slot.drawableUpdateCapacity, drawableCount, sizeof(DrawableUpdate),
                 vk::BufferUsageFlagBits::eStorageBuffer, HOST_VISIBLE);
    std::memcpy(slot.drawableUpdates.map(), pendingDrawables.data(), pendingDrawables.size() * sizeof(DrawableUpdate));
    for (DrawableUpdate const &update : pendingDrawables) {
      pendingOf[update.slot] = UINT32_MAX;
    }
    pendingDrawables.clear();
  }
  // Buffers the shader is told about whether it uses them or not: they exist.
  ensureBuffer(device, slot.cellUpdates, slot.cellUpdateCapacity, 1, sizeof(GpuCellUpdate), vk::BufferUsageFlagBits::eStorageBuffer, HOST_VISIBLE);
  ensureBuffer(device, slot.drawableUpdates, slot.drawableUpdateCapacity, 1, sizeof(DrawableUpdate), vk::BufferUsageFlagBits::eStorageBuffer,
               HOST_VISIBLE);
  if (!cells.getBuffer()) {
    ensureCells(1);
  }

  // The pictures of nearer surfaces: what the frame's culling tests against.
  ensureBuffer(device, slot.occlusion, slot.occlusionCapacity, std::max<uint32_t>(1, static_cast<uint32_t>(occlusionValues.size())), sizeof(float),
               vk::BufferUsageFlagBits::eStorageBuffer, HOST_VISIBLE);
  if (!occlusionValues.empty()) {
    std::memcpy(slot.occlusion.map(), occlusionValues.data(), occlusionValues.size() * sizeof(float));
  }
  ensureBuffer(device, slot.shadowOcclusion, slot.shadowCapacity, std::max<uint32_t>(1, static_cast<uint32_t>(shadowValues.size())), sizeof(float),
               vk::BufferUsageFlagBits::eStorageBuffer, HOST_VISIBLE);
  if (!shadowValues.empty()) {
    std::memcpy(slot.shadowOcclusion.map(), shadowValues.data(), shadowValues.size() * sizeof(float));
  }

  std::memcpy(slot.params.map(), &params, sizeof(GpuCullParams));

  // This slot's last use is finished (its fence was waited on), so its descriptors can name the buffers as they are now.
  std::array<vk::DescriptorBufferInfo, 10> infos{{{slot.params.getBuffer(), 0, VK_WHOLE_SIZE},
                                                  {drawables.getBuffer(), 0, VK_WHOLE_SIZE},
                                                  {cells.getBuffer(), 0, VK_WHOLE_SIZE},
                                                  {slot.commands.getBuffer(), 0, VK_WHOLE_SIZE},
                                                  {slot.counters.getBuffer(), 0, VK_WHOLE_SIZE},
                                                  {slot.instances.getBuffer(), 0, VK_WHOLE_SIZE},
                                                  {slot.occlusion.getBuffer(), 0, VK_WHOLE_SIZE},
                                                  {slot.shadowOcclusion.getBuffer(), 0, VK_WHOLE_SIZE},
                                                  {slot.cellUpdates.getBuffer(), 0, VK_WHOLE_SIZE},
                                                  {slot.drawableUpdates.getBuffer(), 0, VK_WHOLE_SIZE}}};
  std::array<vk::WriteDescriptorSet, 10> writes{};
  for (uint32_t i = 0; i < writes.size(); ++i) {
    writes[i] = {.dstSet = *slot.set,
                 .dstBinding = i,
                 .dstArrayElement = 0,
                 .descriptorCount = 1,
                 .descriptorType = i == 0 ? vk::DescriptorType::eUniformBuffer : vk::DescriptorType::eStorageBuffer,
                 .pBufferInfo = &infos[i]};
  }
  device.getDevice().updateDescriptorSets(writes, {});

  // ---- the commands
  // The last frame's culling read the tables and this one's changes them; its counters are cleared.
  vk::MemoryBarrier2 before{.srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
                            .srcAccessMask = vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite,
                            .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader | vk::PipelineStageFlagBits2::eTransfer,
                            .dstAccessMask = vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite |
                                             vk::AccessFlagBits2::eTransferWrite};
  commandBuffer.pipelineBarrier2(vk::DependencyInfo{.memoryBarrierCount = 1, .pMemoryBarriers = &before});
  commandBuffer.fillBuffer(slot.counters.getBuffer(), 0, vk::DeviceSize{COUNTER_WORDS} * sizeof(uint32_t), 0);
  if (reset && cells.getBuffer()) {
    commandBuffer.fillBuffer(cells.getBuffer(), 0, vk::DeviceSize{cellCapacity} * sizeof(glm::uvec4), 0);
  }
  vk::MemoryBarrier2 cleared{.srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
                             .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                             .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader,
                             .dstAccessMask = vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite};
  commandBuffer.pipelineBarrier2(vk::DependencyInfo{.memoryBarrierCount = 1, .pMemoryBarriers = &cleared});

  commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *pipelineLayout, 0, *slot.set, nullptr);
  if (cellCount > 0) {
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, *cellPipeline);
    UpdateParams const cellParams{cellCount, 0};
    commandBuffer.pushConstants<UpdateParams>(*pipelineLayout, vk::ShaderStageFlagBits::eCompute, 0, cellParams);
    commandBuffer.dispatch((cellCount + GROUP_SIZE - 1) / GROUP_SIZE, 1, 1);
  }
  if (drawableCount > 0) {
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, *drawablePipeline);
    UpdateParams const drawableParams{drawableCount, 0};
    commandBuffer.pushConstants<UpdateParams>(*pipelineLayout, vk::ShaderStageFlagBits::eCompute, 0, drawableParams);
    commandBuffer.dispatch((drawableCount + GROUP_SIZE - 1) / GROUP_SIZE, 1, 1);
  }
  vk::MemoryBarrier2 updated{.srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
                             .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
                             .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader,
                             .dstAccessMask = vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite};
  commandBuffer.pipelineBarrier2(vk::DependencyInfo{.memoryBarrierCount = 1, .pMemoryBarriers = &updated});
  if (tableEnd > 0) {
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, *cullPipeline);
    commandBuffer.dispatch((tableEnd + GROUP_SIZE - 1) / GROUP_SIZE, 1, 1);
  }
  // The commands and the counts are read by the draws, the instances' matrices by their vertex inputs, and the counters by the copy below.
  vk::MemoryBarrier2 made{.srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
                          .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
                          .dstStageMask = vk::PipelineStageFlagBits2::eDrawIndirect | vk::PipelineStageFlagBits2::eVertexAttributeInput |
                                          vk::PipelineStageFlagBits2::eTransfer,
                          .dstAccessMask = vk::AccessFlagBits2::eIndirectCommandRead | vk::AccessFlagBits2::eVertexAttributeRead |
                                           vk::AccessFlagBits2::eTransferRead};
  commandBuffer.pipelineBarrier2(vk::DependencyInfo{.memoryBarrierCount = 1, .pMemoryBarriers = &made});

  // What was counted, and the commands themselves if a check asked for them, for the CPU to read when the frame is done.
  vk::BufferCopy countsCopy{.srcOffset = 0, .dstOffset = 0, .size = vk::DeviceSize{COUNTER_WORDS} * sizeof(uint32_t)};
  commandBuffer.copyBuffer(slot.counters.getBuffer(), slot.countsReadback.getBuffer(), countsCopy);
  slot.commandsCopied = false;
  if (readbackRequested && start > 0) {
    ensureBuffer(device, slot.commandsReadback, slot.commandsRead, start, COMMAND_SIZE, vk::BufferUsageFlagBits::eTransferDst, HOST_READBACK);
    vk::BufferCopy commandsCopy{.srcOffset = 0, .dstOffset = 0, .size = vk::DeviceSize{start} * COMMAND_SIZE};
    commandBuffer.copyBuffer(slot.commands.getBuffer(), slot.commandsReadback.getBuffer(), commandsCopy);
    slot.commandsCopied = true;
  }
  vk::MemoryBarrier2 toHost{.srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
                            .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                            .dstStageMask = vk::PipelineStageFlagBits2::eHost,
                            .dstAccessMask = vk::AccessFlagBits2::eHostRead};
  commandBuffer.pipelineBarrier2(vk::DependencyInfo{.memoryBarrierCount = 1, .pMemoryBarriers = &toHost});
  slot.recorded = true;
  if (readbackRequested) {
    slot.expected = std::move(pendingExpected);
    for (auto &list : pendingExpected) {
      list.clear();
    }
  } else {
    for (auto &list : slot.expected) {
      list.clear();
    }
  }
}

// Compares what the GPU made in a frame with what the CPU's decisions come to (the multisets of commands of each pass).
void GpuDraws::check(uint32_t frame) {
  Slot &slot = slots[frame];
  static constexpr char const *NAMES[PASS_LISTS] = {"main", "dissolving", "shadow", "reflection 0", "reflection 1", "reflection 2"};
  for (std::size_t list = 0; list < PASS_LISTS; ++list) {
    std::vector<std::array<uint32_t, 5>> made;
    readCommands(frame, list < 3 ? static_cast<Pass>(list) : Pass::Mirror0, list < 3 ? 0 : static_cast<uint32_t>(list - 3), made);
    std::vector<std::array<uint32_t, 4>> got;
    got.reserve(made.size());
    for (auto const &command : made) {
      got.push_back({command[0], command[1], command[2], command[3]});
    }
    std::vector<std::array<uint32_t, 4>> wanted = slot.expected[list];
    std::ranges::sort(got);
    std::ranges::sort(wanted);
    std::vector<std::array<uint32_t, 4>> missing;
    std::vector<std::array<uint32_t, 4>> extra;
    std::ranges::set_difference(wanted, got, std::back_inserter(missing));
    std::ranges::set_difference(got, wanted, std::back_inserter(extra));
    if (missing.empty() && extra.empty()) {
      continue;
    }
    if (checkReports++ < 40) {
      std::cerr << "GpuDraws check: " << NAMES[list] << ": the CPU decided " << wanted.size() << " commands, the GPU made " << got.size() << " ("
                << missing.size() << " missing, " << extra.size() << " extra)";
      for (std::size_t i = 0; i < std::min<std::size_t>(missing.size(), 2); ++i) {
        std::cerr << " [missing indices " << missing[i][0] << " first " << missing[i][1] << " page " << missing[i][3] << "]";
      }
      for (std::size_t i = 0; i < std::min<std::size_t>(extra.size(), 2); ++i) {
        std::cerr << " [extra indices " << extra[i][0] << " first " << extra[i][1] << " page " << extra[i][3] << "]";
      }
      std::cerr << std::endl;
    }
  }
}

uint32_t GpuDraws::recordDraws(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, Pass pass, uint32_t mirror) const {
  Slot const &slot = slots[frame];
  if (!slot.recorded || readbackRequested) {
    return 0;
  }
  uint32_t const base = (pass == Pass::Mirror0 ? 3 + mirror : static_cast<uint32_t>(pass)) * MAX_PAGES;
  uint32_t calls = 0;
  for (uint32_t page = 0; page < slot.pageCount; ++page) {
    uint32_t const key = base + page;
    uint32_t const capacity = slot.keyStart[key + 1] - slot.keyStart[key];
    if (capacity == 0) {
      continue;
    }
    std::array<vk::Buffer, 2> vertexBuffers = {pool.getVertexBuffer(page), slot.instances.getBuffer()};
    std::array<vk::DeviceSize, 2> offsets = {0, 0};
    commandBuffer.bindVertexBuffers(0, vertexBuffers, offsets);
    commandBuffer.bindIndexBuffer(pool.getIndexBuffer(page), 0, vk::IndexType::eUint32);
    commandBuffer.drawIndexedIndirectCount(slot.commands.getBuffer(), vk::DeviceSize{slot.keyStart[key]} * COMMAND_SIZE, slot.counters.getBuffer(),
                                           vk::DeviceSize{key} * sizeof(uint32_t), capacity, static_cast<uint32_t>(COMMAND_SIZE));
    ++calls;
  }
  return calls;
}

bool GpuDraws::readStats(uint32_t frame, GpuDrawStats &stats) {
  Slot &slot = slots[frame];
  if (!slot.recorded) {
    return false;
  }
  auto const *words = static_cast<uint32_t const *>(slot.countsReadback.map());
  stats = GpuDrawStats{};
  stats.hiddenChunks = words[KEYS + STAT_HIDDEN];
  stats.occludedChunks = words[KEYS + STAT_OCCLUDED];
  stats.shadowOccludedChunks = words[KEYS + STAT_SHADOW_OCCLUDED];
  stats.seenChunks = words[KEYS + STAT_SEEN];
  stats.shadowCasters = words[KEYS + STAT_SHADOW_CASTERS];
  stats.mainMeshes = words[KEYS + STAT_MAIN_MESHES];
  stats.mainTriangles = words[KEYS + STAT_MAIN_TRIANGLES];
  stats.shadowTriangles = words[KEYS + STAT_SHADOW_TRIANGLES];
  stats.mirrorTriangles = words[KEYS + STAT_MIRROR_TRIANGLES];
  stats.mirrorMeshes = words[KEYS + STAT_MIRROR_MESHES];
  for (uint32_t key = 0; key < KEYS; ++key) {
    uint32_t const capacity = slot.keyStart[key + 1] - slot.keyStart[key];
    stats.commands += std::min(words[key], capacity);
    if (words[key] > capacity) {
      stats.overflowed += words[key] - capacity;
    }
  }
  if (slot.commandsCopied) {
    check(frame);
  }
  return true;
}

bool GpuDraws::readCommands(uint32_t frame, Pass pass, uint32_t mirror, std::vector<std::array<uint32_t, 5>> &out) {
  Slot &slot = slots[frame];
  out.clear();
  if (!slot.recorded || !slot.commandsCopied) {
    return false;
  }
  auto const *words = static_cast<uint32_t const *>(slot.countsReadback.map());
  auto const *commands = static_cast<vk::DrawIndexedIndirectCommand const *>(slot.commandsReadback.map());
  uint32_t const base = (pass == Pass::Mirror0 ? 3 + mirror : static_cast<uint32_t>(pass)) * MAX_PAGES;
  for (uint32_t page = 0; page < slot.pageCount; ++page) {
    uint32_t const key = base + page;
    uint32_t const capacity = slot.keyStart[key + 1] - slot.keyStart[key];
    uint32_t const count = std::min(words[key], capacity);
    for (uint32_t i = 0; i < count; ++i) {
      vk::DrawIndexedIndirectCommand const &command = commands[slot.keyStart[key] + i];
      out.push_back({command.indexCount, command.firstIndex, static_cast<uint32_t>(command.vertexOffset), page, command.firstInstance});
    }
  }
  return true;
}
