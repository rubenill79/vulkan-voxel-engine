#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include <vulkan/vulkan_raii.hpp>

/**
 * @file
 * What a pass does to a resource, as a name from a closed table, and the barrier that follows from two uses in a row
 * (Docs/adr/011-render-graph.md, sections A and C). No GPU and no Vulkan object: only the flags and layouts the barriers are made of, so
 * every row of the table and every pair of uses is a line of a pure test.
 */
namespace rhi::graph {

/** @brief What a pass is made of; a usage that the kind cannot do is refused when the graph is compiled. `External` may use anything. */
enum class PassKind : std::uint8_t { Raster, Compute, Transfer, External };

/**
 * @brief The ways a pass uses an image or a memory. The table behind it (`scopeOf`) is exact: the stages and accesses of that use alone,
 * where `rhi::scopeOf` (Barriers.hpp) names one conservative set for a whole layout. Adding a row is a line in `Usage.cpp` and one in the
 * tests; the order of the names is not an interface.
 */
enum class Usage : std::uint8_t {
  /** An attachment that is overwritten (cleared, or not read first). */
  ColorWrite,
  /** An attachment that is read and written (blending, or a load of what was there). */
  ColorBlend,
  /** A depth attachment that is tested and written. */
  DepthWrite,
  /** A depth attachment that is only tested (the read-only layout, so that the same image can also be sampled). */
  DepthRead,
  SampledFragment,
  SampledCompute,
  /** A storage image or a storage memory, from a compute shader. */
  StorageRead,
  StorageWrite,
  StorageReadWrite,
  TransferSrc,
  TransferDst,
  VertexRead,
  IndexRead,
  IndirectRead,
  UniformRead,
  /** A shader that reads through a buffer device address: vertex pulling and the draw data. */
  AddressRead,
  /**
   * What a draw from a mesh pool does: the vertices are pulled by address and the indices are read as an index buffer. It is exactly
   * `AddressRead` and `IndexRead` together, so that a pool a raster pass declares both of can idle in one state that names both.
   */
  GeometryRead,
  /** The host reads it after the GPU (a read-back buffer); only as the state a memory is left in. */
  HostRead,
  /** The state of a swapchain image after the last pass: only as the state an image is left in. */
  Present,
  Count,
};

inline constexpr std::size_t usageCount = static_cast<std::size_t>(Usage::Count);

/** @brief Whether a use waits for the earlier ones of a resource, and what it leaves behind: the fields a barrier is made of. */
struct Scope {
  vk::PipelineStageFlags2 stage{};
  vk::AccessFlags2 access{};
  /** The layout an image must be in; `eUndefined` for a memory (which has none). */
  vk::ImageLayout layout = vk::ImageLayout::eUndefined;
  /** Writes something that a later use has to wait for (and make visible). */
  bool writes = false;

  friend bool operator==(Scope const &, Scope const &) noexcept = default;
};

/** @brief A row of the table, with what the graph also asks of a usage. */
struct UsageInfo {
  std::string_view name;
  Scope scope;
  bool onImage = false;
  bool onMemory = false;
  /** The usage flag an image needs for it (none for a memory). */
  vk::ImageUsageFlags imageUsage{};
  /** The kinds of pass that may declare it, bit `1 << PassKind`; `External` is always allowed. */
  std::uint8_t passKinds = 0;
  /** Only valid as the state a resource starts or ends in, not as something a pass declares. */
  bool stateOnly = false;
};

/** @brief The row of `usage`. */
UsageInfo const &info(Usage usage) noexcept;

inline Scope scopeOf(Usage usage) noexcept { return info(usage).scope; }
inline std::string_view nameOf(Usage usage) noexcept { return info(usage).name; }

/** @brief Whether `kind` may declare `usage` (`External` may declare any). */
bool allowedIn(PassKind kind, Usage usage) noexcept;

/** @brief The scope of two uses of one resource in one pass: the stages and accesses of both, the layout they agree on, a write if either writes. */
Scope merge(Scope const &a, Scope const &b) noexcept;

/** @brief Whether two uses of one resource in one pass can be made at once: their layouts are the same (or one has none, a memory's). */
bool compatible(Scope const &a, Scope const &b) noexcept;

/** @brief One barrier on one resource. For a memory the layouts are `eUndefined`, and they are equal when an image keeps its layout. */
struct Barrier {
  vk::PipelineStageFlags2 srcStage{};
  vk::AccessFlags2 srcAccess{};
  vk::PipelineStageFlags2 dstStage{};
  vk::AccessFlags2 dstAccess{};
  vk::ImageLayout oldLayout = vk::ImageLayout::eUndefined;
  vk::ImageLayout newLayout = vk::ImageLayout::eUndefined;

  bool changesLayout() const noexcept { return oldLayout != newLayout; }

  friend bool operator==(Barrier const &, Barrier const &) noexcept = default;
};

/**
 * @brief What is known of one resource while the passes are walked in order: its last write, the stages that read since, the stages the
 * last write has been made visible to, and an image's layout.
 */
struct ResourceState {
  /** The last write that a later use must wait for and make visible (access empty: none outstanding). */
  vk::PipelineStageFlags2 writeStage{};
  vk::AccessFlags2 writeAccess{};
  /** The stages that have read it since that write (or since the start: a use that has to be waited for by the next write). */
  vk::PipelineStageFlags2 readStages{};
  /** What the last barrier made the write visible to. */
  vk::PipelineStageFlags2 visibleStage{};
  vk::AccessFlags2 visibleAccess{};
  vk::ImageLayout layout = vk::ImageLayout::eUndefined;

  /** @brief The state a resource is handed over in: left by `last` (nothing outstanding and an undefined image when there is none). */
  static ResourceState startingAt(std::optional<Usage> last) noexcept;
};

/**
 * @brief Make `use` the next thing that happens to a resource and say which barrier, if any, it needs before it.
 *
 * - A read in the layout the image is in, after a write that a barrier has already made visible to its stage and access, or with no
 *   write outstanding: nothing. Two reads in a row never need a barrier.
 * - A read after a write: a memory dependency from the write to the read. Its destination also names what an earlier barrier made the
 *   write visible to, so that "visible" is always the scope of one barrier and never stages and accesses taken from two.
 * - A write, or a transition, after reads: an execution dependency only from them, with no source access (a read leaves nothing to make
 *   visible); after a write too: that write is made visible as well.
 * - A layout transition is a write of its own, made at the barrier's destination: a later use in another stage waits for it (source
 *   access `eMemoryWrite`), and until then only the stages and accesses the barrier named can see the image.
 * - The first use of an image whose contents are undefined needs its transition and waits for nothing. (That is this function's rule, of two
 *   usages: an image that is acquired, the swapchain's, is also made available by a semaphore, and `Graph::compile` gives the first barrier of
 *   an import with no contents the stage of its first use as its source, which is what orders the transition after the submit's wait.)
 */
std::optional<Barrier> advance(ResourceState &state, Scope const &use, bool isImage) noexcept;

/** @brief The barrier between a resource left by `previous` and `next`: `advance` from `startingAt(previous)`. For a test to read field by field. */
std::optional<Barrier> barrierBetween(std::optional<Usage> previous, Usage next, bool isImage) noexcept;

} // namespace rhi::graph
