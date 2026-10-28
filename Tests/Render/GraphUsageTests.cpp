#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "Graph/Usage.hpp"
#include "GraphSyncModel.hpp"
#include "Math/Random.hpp"

using namespace rhi::graph;
using Access = vk::AccessFlagBits2;
using Stage = vk::PipelineStageFlagBits2;
using Layout = vk::ImageLayout;
using graphtest::findHazard;
using graphtest::modelWriteBits;
using graphtest::Step;

namespace {

Usage const everyUsage[] = {Usage::ColorWrite,    Usage::ColorBlend,  Usage::DepthWrite, Usage::DepthRead,        Usage::SampledFragment,
                            Usage::SampledCompute, Usage::StorageRead, Usage::StorageWrite, Usage::StorageReadWrite, Usage::TransferSrc,
                            Usage::TransferDst,   Usage::VertexRead,  Usage::IndexRead,   Usage::IndirectRead,      Usage::UniformRead,
                            Usage::AddressRead,   Usage::GeometryRead, Usage::HostRead,  Usage::Present};
static_assert(std::size(everyUsage) == usageCount, "a Usage was added: the tests list every one");

} // namespace

// ---------------------------------------------------------------------------------------------------------------------------------
// The table
// ---------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("every_usage_has_a_row_with_its_own_name") {
  std::set<std::string_view> names;
  for (Usage const usage : everyUsage) {
    UsageInfo const &row = info(usage);
    CHECK_FALSE(row.name.empty());
    CHECK(names.insert(row.name).second);
    CHECK(nameOf(usage) == row.name);
    CHECK(scopeOf(usage) == row.scope);
  }
  CHECK(names.size() == usageCount);
  CHECK(nameOf(Usage::ColorWrite) == "ColorWrite");
  CHECK(nameOf(Usage::AddressRead) == "AddressRead");
  CHECK(nameOf(Usage::Present) == "Present");
}

TEST_CASE("each_row_of_the_table_says_what_the_use_does_to_the_resource") {
  struct Expect {
    Usage usage;
    vk::PipelineStageFlags2 stage;
    vk::AccessFlags2 access;
    Layout layout;
    bool writes;
    bool onImage;
    bool onMemory;
  };
  constexpr vk::PipelineStageFlags2 shaders = Stage::eVertexShader | Stage::eFragmentShader | Stage::eComputeShader;
  constexpr vk::PipelineStageFlags2 depthTests = Stage::eEarlyFragmentTests | Stage::eLateFragmentTests;
  std::array<Expect, usageCount> const rows{{
      {Usage::ColorWrite, Stage::eColorAttachmentOutput, Access::eColorAttachmentWrite, Layout::eColorAttachmentOptimal, true, true, false},
      {Usage::ColorBlend, Stage::eColorAttachmentOutput, Access::eColorAttachmentRead | Access::eColorAttachmentWrite, Layout::eColorAttachmentOptimal,
       true, true, false},
      {Usage::DepthWrite, depthTests, Access::eDepthStencilAttachmentRead | Access::eDepthStencilAttachmentWrite, Layout::eDepthStencilAttachmentOptimal,
       true, true, false},
      {Usage::DepthRead, depthTests, Access::eDepthStencilAttachmentRead, Layout::eDepthStencilReadOnlyOptimal, false, true, false},
      {Usage::SampledFragment, Stage::eFragmentShader, Access::eShaderSampledRead, Layout::eShaderReadOnlyOptimal, false, true, false},
      {Usage::SampledCompute, Stage::eComputeShader, Access::eShaderSampledRead, Layout::eShaderReadOnlyOptimal, false, true, false},
      {Usage::StorageRead, Stage::eComputeShader, Access::eShaderStorageRead, Layout::eGeneral, false, true, true},
      {Usage::StorageWrite, Stage::eComputeShader, Access::eShaderStorageWrite, Layout::eGeneral, true, true, true},
      {Usage::StorageReadWrite, Stage::eComputeShader, Access::eShaderStorageRead | Access::eShaderStorageWrite, Layout::eGeneral, true, true, true},
      {Usage::TransferSrc, Stage::eAllTransfer, Access::eTransferRead, Layout::eTransferSrcOptimal, false, true, true},
      {Usage::TransferDst, Stage::eAllTransfer, Access::eTransferWrite, Layout::eTransferDstOptimal, true, true, true},
      {Usage::VertexRead, Stage::eVertexAttributeInput, Access::eVertexAttributeRead, Layout::eUndefined, false, false, true},
      {Usage::IndexRead, Stage::eIndexInput, Access::eIndexRead, Layout::eUndefined, false, false, true},
      {Usage::IndirectRead, Stage::eDrawIndirect, Access::eIndirectCommandRead, Layout::eUndefined, false, false, true},
      {Usage::UniformRead, shaders, Access::eUniformRead, Layout::eUndefined, false, false, true},
      {Usage::AddressRead, shaders, Access::eShaderStorageRead, Layout::eUndefined, false, false, true},
      {Usage::GeometryRead, shaders | Stage::eIndexInput, Access::eShaderStorageRead | Access::eIndexRead, Layout::eUndefined, false, false, true},
      {Usage::HostRead, Stage::eHost, Access::eHostRead, Layout::eUndefined, false, false, true},
      {Usage::Present, Stage::eNone, Access::eNone, Layout::ePresentSrcKHR, false, true, false},
  }};
  for (Expect const &row : rows) {
    CAPTURE(nameOf(row.usage));
    UsageInfo const &actual = info(row.usage);
    CHECK(actual.scope.stage == row.stage);
    CHECK(actual.scope.access == row.access);
    CHECK(actual.scope.layout == row.layout);
    CHECK(actual.scope.writes == row.writes);
    CHECK(actual.onImage == row.onImage);
    CHECK(actual.onMemory == row.onMemory);
    // What the row says about itself agrees with what it is made of.
    CHECK(actual.scope.writes == ((actual.scope.access & modelWriteBits) != vk::AccessFlags2{}));
    CHECK((actual.scope.layout == Layout::eUndefined) == !actual.onImage);
    CHECK((actual.imageUsage != vk::ImageUsageFlags{}) == (actual.onImage && row.usage != Usage::Present));
  }
}

TEST_CASE("geometry_read_is_address_read_and_index_read_together_so_a_pool_can_idle_in_both") {
  CHECK(scopeOf(Usage::GeometryRead) == merge(scopeOf(Usage::AddressRead), scopeOf(Usage::IndexRead)));
  // A write that waits for a pool's idle reads waits for the index fetch too, which `AddressRead` alone would leave out.
  std::optional<Barrier> const upload = barrierBetween(Usage::GeometryRead, Usage::TransferDst, false);
  REQUIRE(upload);
  CHECK((upload->srcStage & Stage::eIndexInput) == Stage::eIndexInput);
  std::optional<Barrier> const narrow = barrierBetween(Usage::AddressRead, Usage::TransferDst, false);
  REQUIRE(narrow);
  CHECK((narrow->srcStage & Stage::eIndexInput) == vk::PipelineStageFlags2{});
}

TEST_CASE("an_image_usage_names_the_flag_the_image_needs_for_it") {
  CHECK(info(Usage::ColorWrite).imageUsage == vk::ImageUsageFlagBits::eColorAttachment);
  CHECK(info(Usage::ColorBlend).imageUsage == vk::ImageUsageFlagBits::eColorAttachment);
  CHECK(info(Usage::DepthWrite).imageUsage == vk::ImageUsageFlagBits::eDepthStencilAttachment);
  CHECK(info(Usage::DepthRead).imageUsage == vk::ImageUsageFlagBits::eDepthStencilAttachment);
  CHECK(info(Usage::SampledFragment).imageUsage == vk::ImageUsageFlagBits::eSampled);
  CHECK(info(Usage::SampledCompute).imageUsage == vk::ImageUsageFlagBits::eSampled);
  CHECK(info(Usage::StorageRead).imageUsage == vk::ImageUsageFlagBits::eStorage);
  CHECK(info(Usage::StorageWrite).imageUsage == vk::ImageUsageFlagBits::eStorage);
  CHECK(info(Usage::StorageReadWrite).imageUsage == vk::ImageUsageFlagBits::eStorage);
  CHECK(info(Usage::TransferSrc).imageUsage == vk::ImageUsageFlagBits::eTransferSrc);
  CHECK(info(Usage::TransferDst).imageUsage == vk::ImageUsageFlagBits::eTransferDst);
  CHECK(info(Usage::VertexRead).imageUsage == vk::ImageUsageFlags{});
  CHECK(info(Usage::Present).imageUsage == vk::ImageUsageFlags{});
}

TEST_CASE("a_pass_declares_only_the_usages_its_kind_can_do_and_an_external_pass_any_but_the_states") {
  struct Expect {
    Usage usage;
    bool raster;
    bool compute;
    bool transfer;
    bool external;
  };
  std::array<Expect, usageCount> const rows{{
      {Usage::ColorWrite, true, false, false, true},
      {Usage::ColorBlend, true, false, false, true},
      {Usage::DepthWrite, true, false, false, true},
      {Usage::DepthRead, true, false, false, true},
      {Usage::SampledFragment, true, false, false, true},
      {Usage::SampledCompute, false, true, false, true},
      {Usage::StorageRead, false, true, false, true},
      {Usage::StorageWrite, false, true, false, true},
      {Usage::StorageReadWrite, false, true, false, true},
      {Usage::TransferSrc, false, false, true, true},
      {Usage::TransferDst, false, false, true, true},
      {Usage::VertexRead, true, false, false, true},
      {Usage::IndexRead, true, false, false, true},
      {Usage::IndirectRead, true, true, false, true},
      {Usage::UniformRead, true, true, false, true},
      {Usage::AddressRead, true, true, false, true},
      {Usage::GeometryRead, true, false, false, true},
      // The two states a resource is left in are never something a pass does.
      {Usage::HostRead, false, false, false, false},
      {Usage::Present, false, false, false, false},
  }};
  for (Expect const &row : rows) {
    CAPTURE(nameOf(row.usage));
    CHECK(allowedIn(PassKind::Raster, row.usage) == row.raster);
    CHECK(allowedIn(PassKind::Compute, row.usage) == row.compute);
    CHECK(allowedIn(PassKind::Transfer, row.usage) == row.transfer);
    CHECK(allowedIn(PassKind::External, row.usage) == row.external);
    CHECK(info(row.usage).stateOnly == !row.external);
  }
}

// ---------------------------------------------------------------------------------------------------------------------------------
// merge and compatible
// ---------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("two_uses_in_one_pass_merge_into_the_stages_and_accesses_of_both") {
  Scope const frag = scopeOf(Usage::SampledFragment);
  Scope const depth = scopeOf(Usage::DepthWrite);
  Scope const merged = merge(depth, frag);
  CHECK(merged.stage == (depth.stage | frag.stage));
  CHECK(merged.access == (depth.access | frag.access));
  CHECK(merged.writes);
  CHECK(merge(frag, frag) == frag);
  // A memory's uses have no layout: the merge keeps the one that has.
  Scope const none = scopeOf(Usage::UniformRead);
  CHECK(merge(none, frag).layout == Layout::eShaderReadOnlyOptimal);
  CHECK(merge(frag, none).layout == Layout::eShaderReadOnlyOptimal);
  CHECK_FALSE(merge(none, scopeOf(Usage::VertexRead)).writes);
}

TEST_CASE("the_depth_test_and_a_sampler_share_the_read_only_depth_layout_and_no_other_pair_of_layouts_is_one") {
  Scope const depthRead = scopeOf(Usage::DepthRead);
  Scope const sampled = scopeOf(Usage::SampledFragment);
  CHECK(compatible(depthRead, sampled));
  CHECK(compatible(sampled, depthRead));
  CHECK(merge(depthRead, sampled).layout == Layout::eDepthStencilReadOnlyOptimal);
  CHECK(merge(sampled, depthRead).layout == Layout::eDepthStencilReadOnlyOptimal);
  // Writing the depth is not compatible with sampling it, and nothing else shares a layout with a different one.
  CHECK_FALSE(compatible(scopeOf(Usage::DepthWrite), sampled));
  CHECK_FALSE(compatible(scopeOf(Usage::ColorWrite), sampled));
  CHECK_FALSE(compatible(scopeOf(Usage::TransferSrc), scopeOf(Usage::TransferDst)));
  CHECK_FALSE(compatible(scopeOf(Usage::StorageRead), sampled));
  CHECK(compatible(scopeOf(Usage::StorageRead), scopeOf(Usage::StorageWrite)));
  CHECK(compatible(sampled, scopeOf(Usage::SampledCompute)));
  // A memory has no layout and goes with anything.
  CHECK(compatible(scopeOf(Usage::UniformRead), sampled));
  CHECK(compatible(sampled, scopeOf(Usage::UniformRead)));
}

// ---------------------------------------------------------------------------------------------------------------------------------
// The barrier between two uses
// ---------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("the_first_use_of_an_image_with_no_contents_is_a_transition_that_waits_for_nothing") {
  std::optional<Barrier> const barrier = barrierBetween(std::nullopt, Usage::ColorWrite, true);
  REQUIRE(barrier);
  CHECK(barrier->srcStage == vk::PipelineStageFlags2{});
  CHECK(barrier->srcAccess == vk::AccessFlags2{});
  CHECK(barrier->dstStage == Stage::eColorAttachmentOutput);
  CHECK(barrier->dstAccess == Access::eColorAttachmentWrite);
  CHECK(barrier->oldLayout == Layout::eUndefined);
  CHECK(barrier->newLayout == Layout::eColorAttachmentOptimal);
  CHECK(barrier->changesLayout());

  std::optional<Barrier> const read = barrierBetween(std::nullopt, Usage::SampledFragment, true);
  REQUIRE(read);
  CHECK(read->srcStage == vk::PipelineStageFlags2{});
  CHECK(read->newLayout == Layout::eShaderReadOnlyOptimal);
}

TEST_CASE("the_first_use_of_a_memory_needs_no_barrier_whatever_it_is") {
  for (Usage const usage : everyUsage) {
    if (!info(usage).onMemory || info(usage).stateOnly) {
      continue;
    }
    CAPTURE(nameOf(usage));
    CHECK_FALSE(barrierBetween(std::nullopt, usage, false));
  }
}

TEST_CASE("a_read_after_a_write_waits_for_the_write_and_makes_it_visible_to_the_read") {
  std::optional<Barrier> const barrier = barrierBetween(Usage::ColorWrite, Usage::SampledFragment, true);
  REQUIRE(barrier);
  CHECK(barrier->srcStage == Stage::eColorAttachmentOutput);
  CHECK(barrier->srcAccess == Access::eColorAttachmentWrite);
  CHECK(barrier->dstStage == Stage::eFragmentShader);
  CHECK(barrier->dstAccess == Access::eShaderSampledRead);
  CHECK(barrier->oldLayout == Layout::eColorAttachmentOptimal);
  CHECK(barrier->newLayout == Layout::eShaderReadOnlyOptimal);

  // The source access is the write alone: the read half of a blending or a depth attachment leaves nothing to make visible.
  std::optional<Barrier> const depth = barrierBetween(Usage::DepthWrite, Usage::SampledFragment, true);
  REQUIRE(depth);
  CHECK(depth->srcStage == (Stage::eEarlyFragmentTests | Stage::eLateFragmentTests));
  CHECK(depth->srcAccess == Access::eDepthStencilAttachmentWrite);

  // A memory: a barrier with no layouts at all.
  std::optional<Barrier> const upload = barrierBetween(Usage::TransferDst, Usage::AddressRead, false);
  REQUIRE(upload);
  CHECK(upload->srcStage == Stage::eAllTransfer);
  CHECK(upload->srcAccess == Access::eTransferWrite);
  CHECK(upload->dstStage == (Stage::eVertexShader | Stage::eFragmentShader | Stage::eComputeShader));
  CHECK(upload->dstAccess == Access::eShaderStorageRead);
  CHECK(upload->oldLayout == Layout::eUndefined);
  CHECK(upload->newLayout == Layout::eUndefined);
  CHECK_FALSE(upload->changesLayout());
}

TEST_CASE("a_read_after_a_read_in_the_same_layout_needs_no_barrier_for_any_pair") {
  for (Usage const first : everyUsage) {
    for (Usage const second : everyUsage) {
      for (bool const isImage : {true, false}) {
        UsageInfo const &a = info(first);
        UsageInfo const &b = info(second);
        if (a.stateOnly || b.stateOnly || a.scope.writes || b.scope.writes) {
          continue;
        }
        if (isImage ? !(a.onImage && b.onImage && a.scope.layout == b.scope.layout) : !(a.onMemory && b.onMemory)) {
          continue;
        }
        CAPTURE(nameOf(first));
        CAPTURE(nameOf(second));
        CHECK_FALSE(barrierBetween(first, second, isImage));
      }
    }
  }
}

TEST_CASE("a_write_after_a_read_is_an_execution_dependency_with_nothing_to_make_visible") {
  std::optional<Barrier> const memory = barrierBetween(Usage::StorageRead, Usage::StorageWrite, false);
  REQUIRE(memory);
  CHECK(memory->srcStage == Stage::eComputeShader);
  CHECK(memory->srcAccess == vk::AccessFlags2{});
  CHECK(memory->dstStage == Stage::eComputeShader);
  CHECK(memory->dstAccess == Access::eShaderStorageWrite);

  // With the transition an image needs to be drawn into again.
  std::optional<Barrier> const image = barrierBetween(Usage::SampledFragment, Usage::ColorWrite, true);
  REQUIRE(image);
  CHECK(image->srcStage == Stage::eFragmentShader);
  CHECK(image->srcAccess == vk::AccessFlags2{});
  CHECK(image->dstStage == Stage::eColorAttachmentOutput);
  CHECK(image->oldLayout == Layout::eShaderReadOnlyOptimal);
  CHECK(image->newLayout == Layout::eColorAttachmentOptimal);
}

TEST_CASE("a_write_after_a_write_waits_for_the_first_and_makes_it_visible") {
  std::optional<Barrier> const memory = barrierBetween(Usage::StorageWrite, Usage::StorageWrite, false);
  REQUIRE(memory);
  CHECK(memory->srcStage == Stage::eComputeShader);
  CHECK(memory->srcAccess == Access::eShaderStorageWrite);
  CHECK(memory->dstStage == Stage::eComputeShader);
  CHECK(memory->dstAccess == Access::eShaderStorageWrite);

  std::optional<Barrier> const blend = barrierBetween(Usage::ColorWrite, Usage::ColorBlend, true);
  REQUIRE(blend);
  CHECK(blend->srcAccess == Access::eColorAttachmentWrite);
  CHECK(blend->dstAccess == (Access::eColorAttachmentRead | Access::eColorAttachmentWrite));
  CHECK_FALSE(blend->changesLayout());
}

TEST_CASE("a_layout_change_between_two_reads_is_a_barrier_that_waits_for_the_reads_only") {
  std::optional<Barrier> const barrier = barrierBetween(Usage::SampledFragment, Usage::TransferSrc, true);
  REQUIRE(barrier);
  CHECK(barrier->srcStage == Stage::eFragmentShader);
  CHECK(barrier->srcAccess == vk::AccessFlags2{});
  CHECK(barrier->dstStage == Stage::eAllTransfer);
  CHECK(barrier->dstAccess == Access::eTransferRead);
  CHECK(barrier->oldLayout == Layout::eShaderReadOnlyOptimal);
  CHECK(barrier->newLayout == Layout::eTransferSrcOptimal);

  // The depth attachment made read-only, to be sampled next: one transition, then reads.
  std::optional<Barrier> const depth = barrierBetween(Usage::DepthWrite, Usage::DepthRead, true);
  REQUIRE(depth);
  CHECK(depth->srcAccess == Access::eDepthStencilAttachmentWrite);
  CHECK(depth->dstAccess == Access::eDepthStencilAttachmentRead);
  CHECK(depth->oldLayout == Layout::eDepthStencilAttachmentOptimal);
  CHECK(depth->newLayout == Layout::eDepthStencilReadOnlyOptimal);
}

TEST_CASE("handing_a_swapchain_image_over_is_a_transition_with_no_destination_and_coming_back_has_no_source") {
  std::optional<Barrier> const toPresent = barrierBetween(Usage::ColorWrite, Usage::Present, true);
  REQUIRE(toPresent);
  CHECK(toPresent->srcStage == Stage::eColorAttachmentOutput);
  CHECK(toPresent->srcAccess == Access::eColorAttachmentWrite);
  CHECK(toPresent->dstStage == vk::PipelineStageFlags2{});
  CHECK(toPresent->dstAccess == vk::AccessFlags2{});
  CHECK(toPresent->oldLayout == Layout::eColorAttachmentOptimal);
  CHECK(toPresent->newLayout == Layout::ePresentSrcKHR);

  // The semaphore of the acquire did the waiting.
  std::optional<Barrier> const back = barrierBetween(Usage::Present, Usage::ColorWrite, true);
  REQUIRE(back);
  CHECK(back->srcStage == vk::PipelineStageFlags2{});
  CHECK(back->srcAccess == vk::AccessFlags2{});
  CHECK(back->oldLayout == Layout::ePresentSrcKHR);
  CHECK(back->newLayout == Layout::eColorAttachmentOptimal);
}

TEST_CASE("a_later_reader_in_another_stage_waits_for_the_write_again_and_one_in_a_stage_already_covered_does_not") {
  ResourceState state = ResourceState::startingAt(Usage::StorageWrite);
  Scope const indirect = scopeOf(Usage::IndirectRead);
  Scope const uniform = scopeOf(Usage::UniformRead);

  std::optional<Barrier> const first = advance(state, indirect, false);
  REQUIRE(first);
  CHECK(first->srcStage == Stage::eComputeShader);
  CHECK(first->srcAccess == Access::eShaderStorageWrite);
  CHECK(first->dstStage == Stage::eDrawIndirect);
  CHECK(first->dstAccess == Access::eIndirectCommandRead);

  CHECK_FALSE(advance(state, indirect, false)); // the same read again: covered

  // A different read is a barrier of its own, from the write again, and it names what the first made visible too.
  std::optional<Barrier> const second = advance(state, uniform, false);
  REQUIRE(second);
  CHECK(second->srcStage == Stage::eComputeShader);
  CHECK(second->srcAccess == Access::eShaderStorageWrite);
  CHECK(second->dstStage == (uniform.stage | indirect.stage));
  CHECK(second->dstAccess == (uniform.access | indirect.access));

  // Both are covered now, in any order.
  CHECK_FALSE(advance(state, indirect, false));
  CHECK_FALSE(advance(state, uniform, false));

  // The next write waits for the write and for every read that came after it.
  std::optional<Barrier> const write = advance(state, scopeOf(Usage::StorageWrite), false);
  REQUIRE(write);
  CHECK(write->srcStage == (Stage::eComputeShader | Stage::eDrawIndirect | uniform.stage));
  CHECK(write->srcAccess == Access::eShaderStorageWrite);
  // And nothing is visible any more: the next read needs its barrier again.
  CHECK(advance(state, indirect, false));
}

TEST_CASE("what_one_barrier_made_visible_is_never_the_stages_of_one_crossed_with_the_accesses_of_another") {
  // Two reads of a written memory, one in the fragment stage and one in the compute stage, each with its own access. A third read in the
  // compute stage with the first's access is covered only because the second barrier named both (its destination is the union): the two
  // barriers alone promised the pairs (fragment, sampled) and (compute, storage), not (compute, sampled).
  Scope const write{Stage::eComputeShader, Access::eShaderStorageWrite, Layout::eUndefined, true};
  Scope const fragSampled{Stage::eFragmentShader, Access::eShaderSampledRead, Layout::eUndefined, false};
  Scope const computeStorage{Stage::eComputeShader, Access::eShaderStorageRead, Layout::eUndefined, false};
  Scope const computeSampled{Stage::eComputeShader, Access::eShaderSampledRead, Layout::eUndefined, false};
  Scope const fragStorage{Stage::eFragmentShader, Access::eShaderStorageRead, Layout::eUndefined, false};

  ResourceState state;
  CHECK_FALSE(advance(state, write, false));
  REQUIRE(advance(state, fragSampled, false));
  std::optional<Barrier> const second = advance(state, computeStorage, false);
  REQUIRE(second);
  CHECK(second->dstStage == (Stage::eFragmentShader | Stage::eComputeShader));
  CHECK(second->dstAccess == (Access::eShaderSampledRead | Access::eShaderStorageRead));
  CHECK_FALSE(advance(state, computeSampled, false));
  CHECK_FALSE(advance(state, fragStorage, false));

  // Without the second read's barrier naming the first's scope, the same question has the other answer: a third read with a new stage
  // *and* a new access is a barrier whatever came before.
  Scope const vertexUniform{Stage::eVertexShader, Access::eUniformRead, Layout::eUndefined, false};
  CHECK(advance(state, vertexUniform, false));
}

TEST_CASE("a_layout_transition_is_a_write_that_a_later_reader_in_another_stage_has_to_wait_for") {
  ResourceState state = ResourceState::startingAt(Usage::ColorWrite);
  std::optional<Barrier> const transition = advance(state, scopeOf(Usage::SampledFragment), true);
  REQUIRE(transition);
  CHECK(transition->changesLayout());
  // The same stage and access again: the transition has been made visible to it.
  CHECK_FALSE(advance(state, scopeOf(Usage::SampledFragment), true));
  // Another stage in the same layout: the transition was made at the fragment stage, so this read waits for that stage.
  std::optional<Barrier> const compute = advance(state, scopeOf(Usage::SampledCompute), true);
  REQUIRE(compute);
  CHECK(compute->srcStage == Stage::eFragmentShader);
  CHECK(compute->srcAccess == Access::eMemoryWrite);
  CHECK(compute->dstStage == (Stage::eComputeShader | Stage::eFragmentShader));
  CHECK(compute->dstAccess == Access::eShaderSampledRead);
  CHECK_FALSE(compute->changesLayout());
  CHECK_FALSE(advance(state, scopeOf(Usage::SampledCompute), true));
  CHECK_FALSE(advance(state, scopeOf(Usage::SampledFragment), true));
}

TEST_CASE("an_image_keeps_its_layout_across_reads_and_only_a_change_of_layout_is_a_transition") {
  ResourceState state = ResourceState::startingAt(std::nullopt);
  CHECK(state.layout == Layout::eUndefined);
  advance(state, scopeOf(Usage::TransferDst), true);
  CHECK(state.layout == Layout::eTransferDstOptimal);
  std::optional<Barrier> const sampled = advance(state, scopeOf(Usage::SampledFragment), true);
  REQUIRE(sampled);
  CHECK(sampled->oldLayout == Layout::eTransferDstOptimal);
  CHECK(sampled->newLayout == Layout::eShaderReadOnlyOptimal);
  CHECK(state.layout == Layout::eShaderReadOnlyOptimal);
  // A memory never takes one.
  ResourceState memory;
  advance(memory, scopeOf(Usage::TransferDst), false);
  CHECK(memory.layout == Layout::eUndefined);
}

TEST_CASE("a_resource_handed_over_in_a_state_starts_with_what_that_state_leaves_outstanding") {
  ResourceState const written = ResourceState::startingAt(Usage::ColorWrite);
  CHECK(written.layout == Layout::eColorAttachmentOptimal);
  CHECK(written.writeStage == Stage::eColorAttachmentOutput);
  CHECK(written.writeAccess == Access::eColorAttachmentWrite);
  CHECK(written.readStages == vk::PipelineStageFlags2{});

  ResourceState const read = ResourceState::startingAt(Usage::SampledFragment);
  CHECK(read.layout == Layout::eShaderReadOnlyOptimal);
  CHECK(read.writeAccess == vk::AccessFlags2{});
  CHECK(read.readStages == Stage::eFragmentShader);

  ResourceState const nothing = ResourceState::startingAt(std::nullopt);
  CHECK(nothing.layout == Layout::eUndefined);
  CHECK(nothing.writeStage == vk::PipelineStageFlags2{});
  CHECK(nothing.readStages == vk::PipelineStageFlags2{});

  // Depth: the write half of the access, not the read half, is what is outstanding.
  CHECK(ResourceState::startingAt(Usage::DepthWrite).writeAccess == Access::eDepthStencilAttachmentWrite);
}

// ---------------------------------------------------------------------------------------------------------------------------------
// A model of the hardware's rules, written apart from `advance`, that every barrier it makes is held against
// ---------------------------------------------------------------------------------------------------------------------------------

namespace {

struct Run {
  std::optional<Scope> handedOver;
  bool isImage = false;
  std::vector<Step> steps;
};

Run runOf(std::optional<Scope> handedOver, bool isImage, std::vector<Scope> const &uses) {
  Run run;
  run.handedOver = handedOver;
  run.isImage = isImage;
  ResourceState state;
  if (handedOver) {
    // The same state `ResourceState::startingAt` makes, built from a scope so that a made-up one can start a run.
    state.layout = handedOver->layout;
    if (handedOver->writes) {
      state.writeStage = handedOver->stage;
      state.writeAccess = handedOver->access & modelWriteBits;
    } else {
      state.readStages = handedOver->stage;
    }
  }
  for (Scope const &use : uses) {
    run.steps.push_back(Step{use, advance(state, use, isImage)});
  }
  return run;
}

std::vector<Usage> usagesOf(bool isImage) {
  std::vector<Usage> result;
  for (Usage const usage : everyUsage) {
    UsageInfo const &row = info(usage);
    if (!row.stateOnly && (isImage ? row.onImage : row.onMemory)) {
      result.push_back(usage);
    }
  }
  return result;
}

/**
 * Made-up scopes: stages and accesses crossed as the table never does, so that a rule about how a barrier's two masks combine is tried.
 * Half of them come from a small alphabet (two stages, two reads, one write, two layouts), where a read that crosses the stage of one
 * earlier read with the access of another is common; the rest from a wide one.
 */
Scope madeUpScope(math::Stream &random, bool isImage) {
  static constexpr std::array<vk::PipelineStageFlags2, 6> stages{
      vk::PipelineStageFlags2{Stage::eVertexShader}, vk::PipelineStageFlags2{Stage::eFragmentShader}, vk::PipelineStageFlags2{Stage::eComputeShader},
      Stage::eVertexShader | Stage::eFragmentShader, vk::PipelineStageFlags2{Stage::eAllTransfer},
      vk::PipelineStageFlags2{Stage::eColorAttachmentOutput}};
  static constexpr std::array<vk::AccessFlags2, 4> reads{vk::AccessFlags2{Access::eShaderSampledRead}, vk::AccessFlags2{Access::eShaderStorageRead},
                                                         vk::AccessFlags2{Access::eUniformRead}, vk::AccessFlags2{Access::eTransferRead}};
  static constexpr std::array<vk::AccessFlags2, 3> writes{vk::AccessFlags2{Access::eShaderStorageWrite}, vk::AccessFlags2{Access::eTransferWrite},
                                                          vk::AccessFlags2{Access::eColorAttachmentWrite}};
  static constexpr std::array<Layout, 4> layouts{Layout::eGeneral, Layout::eShaderReadOnlyOptimal, Layout::eTransferSrcOptimal,
                                                 Layout::eColorAttachmentOptimal};
  Scope scope;
  if (random.below(2u) == 0) {
    scope.stage = stages[1 + random.below(2u)]; // fragment or compute
    scope.access = reads[random.below(2u)];     // sampled or storage
    if (random.below(6u) == 0) {
      scope.access |= writes[0];
      scope.writes = true;
    }
    scope.layout = isImage ? layouts[random.below(2u)] : Layout::eUndefined;
    return scope;
  }
  scope.stage = stages[random.below(static_cast<std::uint32_t>(stages.size()))];
  scope.access = reads[random.below(static_cast<std::uint32_t>(reads.size()))];
  if (random.below(3u) == 0) {
    scope.access |= writes[random.below(static_cast<std::uint32_t>(writes.size()))];
    scope.writes = true;
  }
  scope.layout = isImage ? layouts[random.below(static_cast<std::uint32_t>(layouts.size()))] : Layout::eUndefined;
  return scope;
}

} // namespace

TEST_CASE("the_model_accepts_what_the_hardware_needs_and_refuses_a_missing_barrier") {
  // A write then a read with the barrier: fine. Without it: not.
  Scope const write = scopeOf(Usage::StorageWrite);
  Scope const read = scopeOf(Usage::AddressRead);
  Run run = runOf(std::nullopt, false, {write, read});
  REQUIRE(run.steps[1].barrier);
  CHECK_FALSE(findHazard(run.handedOver, run.isImage, run.steps));
  run.steps[1].barrier.reset();
  CHECK(findHazard(run.handedOver, run.isImage, run.steps));

  // A barrier that does not cover the write's stage is not a barrier from it.
  run = runOf(std::nullopt, false, {write, read});
  run.steps[1].barrier->srcStage = Stage::eFragmentShader;
  CHECK(findHazard(run.handedOver, run.isImage, run.steps));
  // Nor one that does not make the write available.
  run = runOf(std::nullopt, false, {write, read});
  run.steps[1].barrier->srcAccess = vk::AccessFlags2{};
  CHECK(findHazard(run.handedOver, run.isImage, run.steps));
  // Nor one that does not reach the reader's stage or access.
  run = runOf(std::nullopt, false, {write, read});
  run.steps[1].barrier->dstAccess = Access::eUniformRead;
  CHECK(findHazard(run.handedOver, run.isImage, run.steps));
  run = runOf(std::nullopt, false, {write, read});
  run.steps[1].barrier->dstStage = Stage::eVertexShader;
  CHECK(findHazard(run.handedOver, run.isImage, run.steps));

  // A write after a read needs the execution dependency alone.
  run = runOf(std::nullopt, false, {write, read, write});
  CHECK_FALSE(findHazard(run.handedOver, run.isImage, run.steps));
  run.steps[2].barrier.reset();
  CHECK(findHazard(run.handedOver, run.isImage, run.steps));

  // An image in the wrong layout, with or without a barrier that says otherwise.
  run = runOf(std::nullopt, true, {scopeOf(Usage::TransferDst), scopeOf(Usage::SampledFragment)});
  CHECK_FALSE(findHazard(run.handedOver, run.isImage, run.steps));
  run.steps[1].barrier->oldLayout = Layout::eGeneral;
  CHECK(findHazard(run.handedOver, run.isImage, run.steps));
  run = runOf(std::nullopt, true, {scopeOf(Usage::TransferDst), scopeOf(Usage::SampledFragment)});
  run.steps[1].barrier->newLayout = Layout::eGeneral;
  CHECK(findHazard(run.handedOver, run.isImage, run.steps));
}

TEST_CASE("the_barriers_made_for_random_runs_of_the_table_leave_no_hazard_for_an_image_or_a_memory") {
  math::Stream random(0x5EED0001, 1);
  std::uint64_t barriers = 0;
  std::uint64_t transitions = 0;
  for (int round = 0; round < 6000; ++round) {
    bool const isImage = random.below(2u) == 0;
    std::vector<Usage> const choices = usagesOf(isImage);
    std::optional<Scope> handedOver;
    if (random.below(4u) != 0) {
      // Left by one of the table's rows, or by the state a resource ends in.
      std::uint32_t const pick = random.below(static_cast<std::uint32_t>(choices.size() + 1));
      handedOver = pick == choices.size() ? scopeOf(isImage ? Usage::Present : Usage::HostRead) : scopeOf(choices[pick]);
    }
    std::vector<Scope> uses;
    std::uint32_t const length = 1 + random.below(10u);
    for (std::uint32_t i = 0; i < length; ++i) {
      uses.push_back(scopeOf(choices[random.below(static_cast<std::uint32_t>(choices.size()))]));
    }
    Run const run = runOf(handedOver, isImage, uses);
    std::optional<std::string> const hazard = findHazard(run.handedOver, run.isImage, run.steps);
    CHECK_MESSAGE(!hazard, (hazard ? *hazard : std::string{}), " in round ", round);
    for (Step const &step : run.steps) {
      barriers += step.barrier.has_value();
      transitions += step.barrier && step.barrier->changesLayout();
    }
  }
  // The runs are not trivial: most uses carry a barrier and a good many are transitions.
  CHECK(barriers > 8000);
  CHECK(transitions > 2000);
}

TEST_CASE("the_barriers_made_for_random_made_up_scopes_leave_no_hazard") {
  math::Stream random(0x5EED0002, 2);
  for (int round = 0; round < 12000; ++round) {
    bool const isImage = random.below(2u) == 0;
    std::optional<Scope> handedOver;
    if (random.below(3u) != 0) {
      handedOver = madeUpScope(random, isImage);
    }
    std::vector<Scope> uses;
    std::uint32_t const length = 1 + random.below(10u);
    for (std::uint32_t i = 0; i < length; ++i) {
      uses.push_back(madeUpScope(random, isImage));
    }
    Run const run = runOf(handedOver, isImage, uses);
    std::optional<std::string> const hazard = findHazard(run.handedOver, run.isImage, run.steps);
    CHECK_MESSAGE(!hazard, (hazard ? *hazard : std::string{}), " in round ", round);
  }
}

TEST_CASE("taking_any_one_barrier_out_of_a_random_run_is_a_hazard_the_model_sees") {
  // The control of the two tests above: a model that never complains would pass them. Every barrier `advance` makes is there for a reason,
  // so a run without one of them must be refused.
  math::Stream random(0x5EED0003, 3);
  std::uint64_t removed = 0;
  std::uint64_t seen = 0;
  for (int round = 0; round < 4000; ++round) {
    bool const isImage = random.below(2u) == 0;
    std::vector<Usage> const choices = usagesOf(isImage);
    std::vector<Scope> uses;
    std::uint32_t const length = 2 + random.below(8u);
    for (std::uint32_t i = 0; i < length; ++i) {
      uses.push_back(random.below(3u) == 0 ? madeUpScope(random, isImage) : scopeOf(choices[random.below(static_cast<std::uint32_t>(choices.size()))]));
    }
    Run run = runOf(std::nullopt, isImage, uses);
    REQUIRE_FALSE(findHazard(run.handedOver, run.isImage, run.steps));
    std::vector<std::size_t> with;
    for (std::size_t i = 0; i < run.steps.size(); ++i) {
      if (run.steps[i].barrier) {
        with.push_back(i);
      }
    }
    if (with.empty()) {
      continue;
    }
    std::size_t const victim = with[random.below(static_cast<std::uint32_t>(with.size()))];
    run.steps[victim].barrier.reset();
    ++removed;
    if (findHazard(run.handedOver, run.isImage, run.steps)) {
      ++seen;
    }
  }
  CHECK(removed > 3000);
  CHECK(seen == removed);
}
