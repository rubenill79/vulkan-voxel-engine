#include "Graph/Usage.hpp"

#include <array>

namespace rhi::graph {

namespace {

using Access = vk::AccessFlagBits2;
using Stage = vk::PipelineStageFlagBits2;
using Layout = vk::ImageLayout;

constexpr std::uint8_t raster = 1u << static_cast<unsigned>(PassKind::Raster);
constexpr std::uint8_t compute = 1u << static_cast<unsigned>(PassKind::Compute);
constexpr std::uint8_t transfer = 1u << static_cast<unsigned>(PassKind::Transfer);

/** The accesses that change memory: the only ones a barrier's source names (a read leaves nothing to make available). */
constexpr vk::AccessFlags2 writeMask = Access::eShaderWrite | Access::eShaderStorageWrite | Access::eColorAttachmentWrite |
                                       Access::eDepthStencilAttachmentWrite | Access::eTransferWrite | Access::eHostWrite | Access::eMemoryWrite;

constexpr vk::PipelineStageFlags2 shaders = Stage::eVertexShader | Stage::eFragmentShader | Stage::eComputeShader;
constexpr vk::PipelineStageFlags2 depthTests = Stage::eEarlyFragmentTests | Stage::eLateFragmentTests;

struct Row {
  Usage usage;
  UsageInfo info;
};

// One row for each `Usage`, in the order of the enum (checked below).
constexpr std::array<Row, usageCount> table{{
    {Usage::ColorWrite,
     {"ColorWrite", {Stage::eColorAttachmentOutput, Access::eColorAttachmentWrite, Layout::eColorAttachmentOptimal, true}, true, false,
      vk::ImageUsageFlagBits::eColorAttachment, raster}},
    {Usage::ColorBlend,
     {"ColorBlend", {Stage::eColorAttachmentOutput, Access::eColorAttachmentRead | Access::eColorAttachmentWrite, Layout::eColorAttachmentOptimal, true},
      true, false, vk::ImageUsageFlagBits::eColorAttachment, raster}},
    {Usage::DepthWrite,
     {"DepthWrite", {depthTests, Access::eDepthStencilAttachmentRead | Access::eDepthStencilAttachmentWrite, Layout::eDepthStencilAttachmentOptimal, true},
      true, false, vk::ImageUsageFlagBits::eDepthStencilAttachment, raster}},
    {Usage::DepthRead,
     {"DepthRead", {depthTests, Access::eDepthStencilAttachmentRead, Layout::eDepthStencilReadOnlyOptimal, false}, true, false,
      vk::ImageUsageFlagBits::eDepthStencilAttachment, raster}},
    {Usage::SampledFragment,
     {"SampledFragment", {Stage::eFragmentShader, Access::eShaderSampledRead, Layout::eShaderReadOnlyOptimal, false}, true, false,
      vk::ImageUsageFlagBits::eSampled, raster}},
    {Usage::SampledCompute,
     {"SampledCompute", {Stage::eComputeShader, Access::eShaderSampledRead, Layout::eShaderReadOnlyOptimal, false}, true, false,
      vk::ImageUsageFlagBits::eSampled, compute}},
    {Usage::StorageRead,
     {"StorageRead", {Stage::eComputeShader, Access::eShaderStorageRead, Layout::eGeneral, false}, true, true, vk::ImageUsageFlagBits::eStorage, compute}},
    {Usage::StorageWrite,
     {"StorageWrite", {Stage::eComputeShader, Access::eShaderStorageWrite, Layout::eGeneral, true}, true, true, vk::ImageUsageFlagBits::eStorage, compute}},
    {Usage::StorageReadWrite,
     {"StorageReadWrite", {Stage::eComputeShader, Access::eShaderStorageRead | Access::eShaderStorageWrite, Layout::eGeneral, true}, true, true,
      vk::ImageUsageFlagBits::eStorage, compute}},
    {Usage::TransferSrc,
     {"TransferSrc", {Stage::eAllTransfer, Access::eTransferRead, Layout::eTransferSrcOptimal, false}, true, true, vk::ImageUsageFlagBits::eTransferSrc,
      transfer}},
    {Usage::TransferDst,
     {"TransferDst", {Stage::eAllTransfer, Access::eTransferWrite, Layout::eTransferDstOptimal, true}, true, true, vk::ImageUsageFlagBits::eTransferDst,
      transfer}},
    {Usage::VertexRead,
     {"VertexRead", {Stage::eVertexAttributeInput, Access::eVertexAttributeRead, Layout::eUndefined, false}, false, true, {}, raster}},
    {Usage::IndexRead, {"IndexRead", {Stage::eIndexInput, Access::eIndexRead, Layout::eUndefined, false}, false, true, {}, raster}},
    {Usage::IndirectRead,
     {"IndirectRead", {Stage::eDrawIndirect, Access::eIndirectCommandRead, Layout::eUndefined, false}, false, true, {},
      static_cast<std::uint8_t>(raster | compute)}},
    {Usage::UniformRead,
     {"UniformRead", {shaders, Access::eUniformRead, Layout::eUndefined, false}, false, true, {}, static_cast<std::uint8_t>(raster | compute)}},
    {Usage::AddressRead,
     {"AddressRead", {shaders, Access::eShaderStorageRead, Layout::eUndefined, false}, false, true, {}, static_cast<std::uint8_t>(raster | compute)}},
    {Usage::GeometryRead,
     {"GeometryRead", {shaders | Stage::eIndexInput, Access::eShaderStorageRead | Access::eIndexRead, Layout::eUndefined, false}, false, true, {}, raster}},
    {Usage::HostRead,
     {"HostRead", {Stage::eHost, Access::eHostRead, Layout::eUndefined, false}, false, true, {}, 0, true}},
    {Usage::Present, {"Present", {Stage::eNone, Access::eNone, Layout::ePresentSrcKHR, false}, true, false, {}, 0, true}},
}};

constexpr bool tableInOrder() {
  for (std::size_t i = 0; i < table.size(); ++i) {
    if (static_cast<std::size_t>(table[i].usage) != i) {
      return false;
    }
  }
  return true;
}
static_assert(tableInOrder(), "the usage table must have one row for each Usage, in the order of the enum");

bool contains(vk::PipelineStageFlags2 whole, vk::PipelineStageFlags2 part) noexcept { return (whole & part) == part; }
bool contains(vk::AccessFlags2 whole, vk::AccessFlags2 part) noexcept { return (whole & part) == part; }

} // namespace

UsageInfo const &info(Usage usage) noexcept { return table[static_cast<std::size_t>(usage)].info; }

bool allowedIn(PassKind kind, Usage usage) noexcept {
  UsageInfo const &row = info(usage);
  if (row.stateOnly) {
    return false;
  }
  return kind == PassKind::External || (row.passKinds & (1u << static_cast<unsigned>(kind))) != 0;
}

namespace {

bool isDepthReadAndSample(Layout a, Layout b) noexcept {
  return (a == Layout::eDepthStencilReadOnlyOptimal && b == Layout::eShaderReadOnlyOptimal) ||
         (a == Layout::eShaderReadOnlyOptimal && b == Layout::eDepthStencilReadOnlyOptimal);
}

} // namespace

Scope merge(Scope const &a, Scope const &b) noexcept {
  Scope result;
  result.stage = a.stage | b.stage;
  result.access = a.access | b.access;
  if (a.layout == Layout::eUndefined) {
    result.layout = b.layout;
  } else if (isDepthReadAndSample(a.layout, b.layout)) {
    result.layout = Layout::eDepthStencilReadOnlyOptimal; // the one layout that serves the depth test and a sampler at once
  } else {
    result.layout = a.layout;
  }
  result.writes = a.writes || b.writes;
  return result;
}

bool compatible(Scope const &a, Scope const &b) noexcept {
  return a.layout == b.layout || a.layout == Layout::eUndefined || b.layout == Layout::eUndefined || isDepthReadAndSample(a.layout, b.layout);
}

ResourceState ResourceState::startingAt(std::optional<Usage> last) noexcept {
  ResourceState state;
  if (!last) {
    return state;
  }
  Scope const scope = scopeOf(*last);
  state.layout = scope.layout;
  if (scope.writes) {
    state.writeStage = scope.stage;
    state.writeAccess = scope.access & writeMask;
  } else {
    state.readStages = scope.stage;
  }
  return state;
}

std::optional<Barrier> advance(ResourceState &state, Scope const &use, bool isImage) noexcept {
  bool const layoutChange = isImage && use.layout != state.layout;
  bool const outstanding = state.writeAccess != vk::AccessFlags2{};
  bool const alreadyVisible = contains(state.visibleStage, use.stage) && contains(state.visibleAccess, use.access);
  vk::ImageLayout const oldLayout = isImage ? state.layout : vk::ImageLayout::eUndefined;
  vk::ImageLayout const newLayout = isImage ? use.layout : vk::ImageLayout::eUndefined;
  std::optional<Barrier> made;

  if (use.writes || layoutChange) {
    // Everything that came before has to be over: the reads (an execution dependency, there is nothing of theirs to make visible) and the
    // last write (which is also made visible). A transition out of an undefined layout, first of all, waits for nothing.
    vk::PipelineStageFlags2 const before = state.writeStage | state.readStages;
    if (before != vk::PipelineStageFlags2{} || layoutChange) {
      made = Barrier{.srcStage = before,
                     .srcAccess = state.writeAccess,
                     .dstStage = use.stage,
                     .dstAccess = use.access,
                     .oldLayout = oldLayout,
                     .newLayout = newLayout};
    }
  } else if (outstanding && !alreadyVisible) {
    // The destination also names what an earlier barrier made the write visible to: "visible" is then one barrier's scope, never the
    // stages of one barrier crossed with the accesses of another (which no barrier promised).
    made = Barrier{.srcStage = state.writeStage,
                   .srcAccess = state.writeAccess,
                   .dstStage = use.stage | state.visibleStage,
                   .dstAccess = use.access | state.visibleAccess,
                   .oldLayout = oldLayout,
                   .newLayout = newLayout};
  }

  if (use.writes) {
    state.writeStage = use.stage;
    state.writeAccess = use.access & writeMask;
    state.readStages = {};
    state.visibleStage = {};
    state.visibleAccess = {};
  } else if (layoutChange) {
    // The transition is a write of its own, made at the barrier's destination: a later use in another stage waits for it, and only what
    // the barrier names can see the image until then. `eMemoryWrite` is a source access every stage may carry.
    state.writeStage = use.stage;
    state.writeAccess = vk::AccessFlagBits2::eMemoryWrite;
    state.readStages = {};
    state.visibleStage = use.stage;
    state.visibleAccess = use.access;
  } else {
    state.readStages |= use.stage;
    if (made) {
      state.visibleStage = made->dstStage;
      state.visibleAccess = made->dstAccess;
    }
  }
  if (isImage) {
    state.layout = use.layout;
  }
  return made;
}

std::optional<Barrier> barrierBetween(std::optional<Usage> previous, Usage next, bool isImage) noexcept {
  ResourceState state = ResourceState::startingAt(previous);
  return advance(state, scopeOf(next), isImage);
}

} // namespace rhi::graph
