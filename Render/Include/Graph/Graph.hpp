#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

#include "Graph/Usage.hpp"

/**
 * @file
 * The render graph's declaration and its compile (Docs/adr/011-render-graph.md, sections A to C and G): passes say what they read and
 * write, in the order they are added, and `compile()` turns that into a `Plan`: which passes run, how long each transient lives, the
 * barriers before each pass, the operations of each attachment, and what went wrong. **Nothing here touches a GPU**: a `Plan` is plain
 * data that the tests read field by field and that the executor (`Execute.hpp`) records.
 *
 * The model is `jobs::TaskGraph`'s: the order of addition is the reference, and a pass that touches what it did not declare is a bug the
 * graph cannot see (the synchronization validation layer, in the GPU tests, can).
 */
namespace rhi::graph {

class PassContext; // Execute.hpp: what a pass records with

inline constexpr std::uint32_t invalidIndex = ~std::uint32_t{0};

/** @brief A transient or imported image of the graph. */
struct ImageId {
  std::uint32_t index = invalidIndex;
  bool valid() const noexcept { return index != invalidIndex; }
  friend bool operator==(ImageId const &, ImageId const &) noexcept = default;
};

/** @brief A logical memory of the graph: one key for everything reached through the same addresses (a mesh pool of 64 pages is one). */
struct MemoryId {
  std::uint32_t index = invalidIndex;
  bool valid() const noexcept { return index != invalidIndex; }
  friend bool operator==(MemoryId const &, MemoryId const &) noexcept = default;
};

enum class ResourceKind : std::uint8_t { Image, Memory };
enum class Origin : std::uint8_t { Transient, Imported };
enum class AttachmentLoad : std::uint8_t { DontCare, Clear, Load };

/** @brief What a transient image is made of: the same description in the next frame is the same image. */
struct ImageDesc {
  vk::Format format = vk::Format::eUndefined;
  vk::Extent2D extent{};
  vk::SampleCountFlagBits samples = vk::SampleCountFlagBits::e1;

  friend bool operator==(ImageDesc const &, ImageDesc const &) noexcept = default;
};

/** @brief Whether `format` has a depth aspect (a depth attachment) and not a colour one. */
bool isDepthFormat(vk::Format format) noexcept;
/** @brief The aspects a view of `format` has: depth (and stencil, where the format has it) or colour. */
vk::ImageAspectFlags aspectOf(vk::Format format) noexcept;
/** @brief The bytes an image of this description takes, one mip and one layer (its memory is the driver's to say: this is the report's figure). */
std::uint64_t bytesOf(ImageDesc const &desc) noexcept;

/** @brief An image somebody else owns: what it is, the handles, the state it is in when the graph starts and the one it must be left in. */
struct ImageImport {
  ImageDesc desc;
  vk::Image image{};
  vk::ImageView view{};
  /**
   * The last use the owner left it in; none is an image with no contents (the swapchain's, from the acquire). **Such an image is made available by
   * something outside the graph**, and the submit must wait for it at `PlannedResource::firstStage`: the plan gives the image's first barrier that
   * stage as its source, which is what orders the transition after the wait (a source of none is not a dependency on the semaphore).
   */
  std::optional<Usage> startsIn;
  /** The state it must be left in (`Usage::Present` for the swapchain image); none is "whatever it ends in". */
  std::optional<Usage> endsIn;
  /** What the owner made it with; when it is not empty, a usage that needs a flag it lacks is refused at compile. */
  vk::ImageUsageFlags usage{};
};

/** @brief A logical memory somebody else owns, in the use it idles in. */
struct MemoryImport {
  std::uint64_t bytes = 0;
  std::optional<Usage> startsIn;
  std::optional<Usage> endsIn;
};

/** @brief What an attachment does with what is in the image when the pass begins. */
struct AttachmentOp {
  AttachmentLoad load = AttachmentLoad::DontCare;
  std::array<float, 4> color{};
  float depth = 0.0f;
  std::uint32_t stencil = 0;

  /** @brief The pass overwrites every pixel: nothing is read, and nothing is cleared. */
  static AttachmentOp dontCare() noexcept { return {}; }
  /** @brief Keep what is there (a pass that draws on top of an earlier one). */
  static AttachmentOp keep() noexcept { return AttachmentOp{.load = AttachmentLoad::Load}; }
  static AttachmentOp clearColor(float r, float g, float b, float a) noexcept {
    return AttachmentOp{.load = AttachmentLoad::Clear, .color = {r, g, b, a}};
  }
  static AttachmentOp clearDepth(float depth, std::uint32_t stencil = 0) noexcept {
    return AttachmentOp{.load = AttachmentLoad::Clear, .depth = depth, .stencil = stencil};
  }
};

using RecordFunction = std::move_only_function<void(PassContext &)>;

class Graph;

/** @brief What a pass's setup says about it: its usages, its attachments and whether it must run whatever reads it. */
class PassBuilder {
public:
  /** @brief Draw into `image`: `ColorWrite` for `dontCare` and `clearColor`, `ColorBlend` (a read too) for `keep`. */
  void colorOutput(ImageId image, AttachmentOp op = AttachmentOp::dontCare());
  /** @brief Depth-test and write `image`. The test reads, so the contents must be defined: `clearDepth` or `keep`, never `dontCare`. */
  void depthOutput(ImageId image, AttachmentOp op);
  /** @brief Depth-test `image` without writing it (a read-only depth attachment; it can be sampled in the same pass). */
  void depthTest(ImageId image);
  /** @brief Sample `image` from the pass's own shader stage: fragment for a raster pass, compute for a compute pass. */
  void sampled(ImageId image);
  void readImage(ImageId image, Usage usage);
  void writeImage(ImageId image, Usage usage);
  void readMemory(MemoryId memory, Usage usage);
  void writeMemory(MemoryId memory, Usage usage);
  /** @brief The pass has an effect the graph cannot see (an upload): it runs even when nothing reads what it writes. */
  void keep();

private:
  friend class Graph;
  PassBuilder(Graph &graph, std::uint32_t pass) noexcept : graph_(graph), pass_(pass) {}

  Graph &graph_;
  std::uint32_t pass_;
};

/** @brief One declared use, as the plan lists it. */
struct PlannedUse {
  std::uint32_t resource = invalidIndex;
  Usage usage = Usage::ColorWrite;
};

/** @brief One barrier on one resource, with the use it follows and the use it precedes. */
struct PlannedBarrier {
  std::uint32_t resource = invalidIndex;
  ResourceKind kind = ResourceKind::Image;
  /** The last use of the resource before this one (as the previous pass or the import left it); none for a first use. */
  std::optional<Usage> from;
  /** The use this barrier precedes; when a pass declares several on one resource, the first. */
  Usage to = Usage::ColorWrite;
  Barrier barrier;
};

/** @brief An attachment as the executor begins the rendering with it. */
struct PlannedAttachment {
  ImageId image;
  AttachmentOp op;
  /** Whether the pass keeps what it drew: a later pass reads the image, or it is an import that must be left with contents. */
  bool store = false;
  /** A read-only depth attachment: loaded, never stored. */
  bool readOnly = false;
};

struct PlannedPass {
  std::string name;
  PassKind kind = PassKind::Raster;
  bool kept = false;
  /** No output reaches it: it does not record, its barriers are not made, and a transient only it used is not made. */
  bool culled = false;
  std::vector<PlannedUse> uses;
  /** What is recorded in one `vkCmdPipelineBarrier2` before the pass, in the order of the pass's own resources. */
  std::vector<PlannedBarrier> barriers;
  std::vector<PlannedAttachment> colors;
  std::optional<PlannedAttachment> depth;
  /** The extent of the attachments of a raster pass (they must agree). */
  vk::Extent2D renderArea{};
};

struct PlannedResource {
  std::string name;
  ResourceKind kind = ResourceKind::Image;
  Origin origin = Origin::Transient;
  ImageDesc desc;
  std::uint64_t bytes = 0;
  /** The first and last live pass that uses it, as indices into `Plan::passes`; -1 when no live pass does. */
  int firstPass = -1;
  int lastPass = -1;
  /** The usage flags an image needs for the live passes that use it (a transient is made with exactly these). */
  vk::ImageUsageFlags usage{};
  /** The stages of its first live use: for the swapchain image, the stage the submit's wait on the acquire must name. */
  vk::PipelineStageFlags2 firstStage{};
  std::optional<Usage> startsIn;
  std::optional<Usage> endsIn;
  vk::Image image{};
  vk::ImageView view{};

  /** @brief A transient with a live use is made for the frame. */
  bool live() const noexcept { return firstPass >= 0; }
};

/** @brief What `compile()` made: the whole of the graph's decisions as plain data. */
struct Plan {
  std::vector<PlannedPass> passes;
  std::vector<PlannedResource> resources;
  /** After the last pass: an import's transition into the state it must be left in. */
  std::vector<PlannedBarrier> finalBarriers;
  /** The sum of the transient images' sizes, the most that are alive at one pass, and the difference: what aliasing could give back. */
  std::uint64_t transientBytes = 0;
  std::uint64_t peakBytes = 0;
  std::uint64_t aliasableBytes = 0;
  std::uint32_t barrierCount = 0;
  std::uint32_t culledPasses = 0;
  /** What is wrong with the declarations; the compile fails an `ENGINE_CHECK` when there is any. Each says the pass and the resource. */
  std::vector<std::string> problems;
  /** What is suspect and not wrong: a transient written and never read. */
  std::vector<std::string> warnings;

  bool ok() const noexcept { return problems.empty(); }
};

/**
 * @brief The graph of one frame: add resources and passes, `compile()`, then record (`Execute.hpp`). A graph is made again every frame
 * (the setups are cheap and are what lets a pass be present or not, and a size follow a cvar); `clear()` keeps the vectors' capacity.
 */
class Graph {
public:
  /** @brief A transient image: made for the frame by the executor's pool, or not at all when no live pass uses it. */
  ImageId createImage(std::string name, ImageDesc const &desc);
  ImageId importImage(std::string name, ImageImport const &import);
  MemoryId importMemory(std::string name, MemoryImport const &import);

  /**
   * @brief Add a pass. `setup` runs now, with a `PassBuilder`, and returns the function that records the pass (called with a
   * `PassContext` when the graph is executed); a pass declares nothing when it records and records nothing in setup.
   */
  template <class Setup>
  void addPass(std::string name, PassKind kind, Setup &&setup) {
    PassBuilder builder(*this, beginPass(std::move(name), kind));
    RecordFunction record = setup(builder);
    endPass(std::move(record));
  }

  /**
   * @brief Cull, find the lifetimes, derive the barriers and the attachment operations and check the declarations. Done once for a graph:
   * a second call gives the same plan. A declaration that is wrong is an `ENGINE_CHECK` (the plan still comes back, with `problems`, when a
   * test's handler returns).
   */
  Plan const &compile();

  /** @brief The plan of the last `compile()` (empty before it). */
  Plan const &plan() const noexcept { return plan_; }
  /** @brief Whether `plan()` is of the graph as it is now: nothing was added or cleared since the last `compile()`. */
  bool compiled() const noexcept { return compiled_; }

  /** @brief The function that records pass `index`, for the executor. Moved out by `takeRecord`. */
  RecordFunction takeRecord(std::uint32_t index);

  /** @brief Forget every resource and pass, keeping the capacity. */
  void clear();

  std::size_t passCount() const noexcept { return passes_.size(); }
  std::size_t resourceCount() const noexcept { return resources_.size(); }

private:
  friend class PassBuilder;

  struct Use {
    std::uint32_t resource = invalidIndex;
    Usage usage = Usage::ColorWrite;
    /** For an attachment, what it does with the old contents. */
    AttachmentOp op;
    bool attachment = false;
    bool readOnlyAttachment = false;

    static Use of(std::uint32_t resource, Usage usage) noexcept {
      Use use;
      use.resource = resource;
      use.usage = usage;
      return use;
    }
  };

  struct Pass {
    std::string name;
    PassKind kind = PassKind::Raster;
    bool kept = false;
    std::vector<Use> uses;
    RecordFunction record;
  };

  std::uint32_t beginPass(std::string name, PassKind kind);
  void endPass(RecordFunction record);
  void declare(std::uint32_t pass, Use const &use, ResourceKind expected);
  void problem(std::string text);

  std::vector<Pass> passes_;
  std::vector<PlannedResource> resources_;
  std::vector<std::string> declarationProblems_;
  Plan plan_;
  bool inPass_ = false;
  bool compiled_ = false;
};

/** @brief The plan as text for the console: the passes with their usages, the barriers before each, the resources and the totals. */
std::string formatText(Plan const &plan);
/** @brief The plan as a Graphviz `digraph`: a node for each pass (culled ones dashed) and an edge from each writer to the passes that read what it wrote. */
std::string formatDot(Plan const &plan);

} // namespace rhi::graph
