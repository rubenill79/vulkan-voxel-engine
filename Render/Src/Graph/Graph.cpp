#include "Graph/Graph.hpp"

#include <algorithm>
#include <format>

#include <vulkan/vulkan_format_traits.hpp>

#include "Assert/Assert.hpp"

namespace rhi::graph {

namespace {

std::string_view passKindName(PassKind kind) noexcept {
  switch (kind) {
  case PassKind::Raster:
    return "raster";
  case PassKind::Compute:
    return "compute";
  case PassKind::Transfer:
    return "transfer";
  case PassKind::External:
    return "external";
  }
  return "?";
}

/** Whether a use looks at what the resource held before it: a pure read, a blend or a read-write, and an attachment that loads. */
bool readsOldContents(Usage usage, bool attachment, AttachmentOp const &op) noexcept {
  if (!scopeOf(usage).writes) {
    return true;
  }
  if (usage == Usage::ColorBlend || usage == Usage::StorageReadWrite) {
    return true;
  }
  return attachment && op.load == AttachmentLoad::Load;
}

/** Whether a use leaves nothing of what was there before it: an attachment that does not load. */
bool overwritesAll(Usage usage, bool attachment, AttachmentOp const &op) noexcept {
  return attachment && scopeOf(usage).writes && op.load != AttachmentLoad::Load;
}

/** A write that reads nothing: the only kind of use that makes a transient worth having by itself. */
bool isPureWrite(Usage usage) noexcept {
  Scope const scope = scopeOf(usage);
  constexpr vk::AccessFlags2 writes = vk::AccessFlagBits2::eShaderWrite | vk::AccessFlagBits2::eShaderStorageWrite | vk::AccessFlagBits2::eColorAttachmentWrite |
                                      vk::AccessFlagBits2::eDepthStencilAttachmentWrite | vk::AccessFlagBits2::eTransferWrite;
  return scope.writes && (scope.access & ~writes) == vk::AccessFlags2{};
}

} // namespace

bool isDepthFormat(vk::Format format) noexcept {
  switch (format) {
  case vk::Format::eD16Unorm:
  case vk::Format::eX8D24UnormPack32:
  case vk::Format::eD32Sfloat:
  case vk::Format::eD16UnormS8Uint:
  case vk::Format::eD24UnormS8Uint:
  case vk::Format::eD32SfloatS8Uint:
    return true;
  default:
    return false;
  }
}

vk::ImageAspectFlags aspectOf(vk::Format format) noexcept {
  switch (format) {
  case vk::Format::eD16UnormS8Uint:
  case vk::Format::eD24UnormS8Uint:
  case vk::Format::eD32SfloatS8Uint:
    return vk::ImageAspectFlagBits::eDepth | vk::ImageAspectFlagBits::eStencil;
  case vk::Format::eD16Unorm:
  case vk::Format::eX8D24UnormPack32:
  case vk::Format::eD32Sfloat:
    return vk::ImageAspectFlagBits::eDepth;
  default:
    return vk::ImageAspectFlagBits::eColor;
  }
}

std::uint64_t bytesOf(ImageDesc const &desc) noexcept {
  if (desc.format == vk::Format::eUndefined) {
    return 0;
  }
  std::uint64_t const texels = std::uint64_t{desc.extent.width} * desc.extent.height * static_cast<std::uint64_t>(desc.samples);
  return texels * vk::blockSize(desc.format) / vk::texelsPerBlock(desc.format);
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Declaration
// ---------------------------------------------------------------------------------------------------------------------------------

ImageId Graph::createImage(std::string name, ImageDesc const &desc) {
  if (desc.format == vk::Format::eUndefined || desc.extent.width == 0 || desc.extent.height == 0) {
    problem(std::format("transient image '{}' has no format or an empty extent ({}, {}x{})", name, vk::to_string(desc.format), desc.extent.width,
                        desc.extent.height));
  }
  compiled_ = false;
  PlannedResource resource;
  resource.name = std::move(name);
  resource.kind = ResourceKind::Image;
  resource.origin = Origin::Transient;
  resource.desc = desc;
  resource.bytes = bytesOf(desc);
  resources_.push_back(std::move(resource));
  return ImageId{static_cast<std::uint32_t>(resources_.size() - 1)};
}

ImageId Graph::importImage(std::string name, ImageImport const &import) {
  compiled_ = false;
  PlannedResource resource;
  resource.name = std::move(name);
  resource.kind = ResourceKind::Image;
  resource.origin = Origin::Imported;
  resource.desc = import.desc;
  resource.bytes = bytesOf(import.desc);
  resource.usage = import.usage; // what the owner made it with, until the compile replaces it with what the live passes need
  resource.startsIn = import.startsIn;
  resource.endsIn = import.endsIn;
  resource.image = import.image;
  resource.view = import.view;
  for (std::optional<Usage> const &state : {import.startsIn, import.endsIn}) {
    if (state && !info(*state).onImage) {
      problem(std::format("imported image '{}' starts or ends in {}, which is not a use of an image", resource.name, nameOf(*state)));
    }
  }
  resources_.push_back(std::move(resource));
  return ImageId{static_cast<std::uint32_t>(resources_.size() - 1)};
}

MemoryId Graph::importMemory(std::string name, MemoryImport const &import) {
  compiled_ = false;
  PlannedResource resource;
  resource.name = std::move(name);
  resource.kind = ResourceKind::Memory;
  resource.origin = Origin::Imported;
  resource.bytes = import.bytes;
  resource.startsIn = import.startsIn;
  resource.endsIn = import.endsIn;
  for (std::optional<Usage> const &state : {import.startsIn, import.endsIn}) {
    if (state && !info(*state).onMemory) {
      problem(std::format("imported memory '{}' starts or ends in {}, which is not a use of a memory", resource.name, nameOf(*state)));
    }
  }
  resources_.push_back(std::move(resource));
  return MemoryId{static_cast<std::uint32_t>(resources_.size() - 1)};
}

std::uint32_t Graph::beginPass(std::string name, PassKind kind) {
  ENGINE_CHECK(!inPass_, "a pass was added from inside another pass's setup");
  inPass_ = true;
  compiled_ = false;
  Pass pass;
  pass.name = std::move(name);
  pass.kind = kind;
  passes_.push_back(std::move(pass));
  return static_cast<std::uint32_t>(passes_.size() - 1);
}

void Graph::endPass(RecordFunction record) {
  inPass_ = false;
  Pass &pass = passes_.back();
  if (!record) {
    problem(std::format("pass '{}' returned no function to record with", pass.name));
  }
  pass.record = std::move(record);
}

void Graph::problem(std::string text) { declarationProblems_.push_back(std::move(text)); }

void Graph::declare(std::uint32_t passIndex, Use const &use, ResourceKind expected) {
  Pass &pass = passes_[passIndex];
  if (use.resource >= resources_.size()) {
    problem(std::format("pass '{}' uses a resource that is not in this graph", pass.name));
    return;
  }
  PlannedResource const &resource = resources_[use.resource];
  if (resource.kind != expected) {
    problem(std::format("pass '{}' uses '{}' as {} and it is {}", pass.name, resource.name, expected == ResourceKind::Image ? "an image" : "a memory",
                        resource.kind == ResourceKind::Image ? "an image" : "a memory"));
    return;
  }
  UsageInfo const &row = info(use.usage);
  if (!(expected == ResourceKind::Image ? row.onImage : row.onMemory)) {
    problem(std::format("pass '{}' declares {} on '{}', which is not a use of {}", pass.name, row.name, resource.name,
                        expected == ResourceKind::Image ? "an image" : "a memory"));
    return;
  }
  if (!allowedIn(pass.kind, use.usage)) {
    problem(std::format("pass '{}' is {} and cannot declare {} on '{}'", pass.name, passKindName(pass.kind), row.name, resource.name));
    return;
  }
  pass.uses.push_back(use);
}

void PassBuilder::colorOutput(ImageId image, AttachmentOp op) {
  graph_.declare(pass_,
                 Graph::Use{.resource = image.index,
                            .usage = op.load == AttachmentLoad::Load ? Usage::ColorBlend : Usage::ColorWrite,
                            .op = op,
                            .attachment = true},
                 ResourceKind::Image);
}

void PassBuilder::depthOutput(ImageId image, AttachmentOp op) {
  if (op.load == AttachmentLoad::DontCare) {
    graph_.problem(std::format("pass '{}' depth-tests an image it does not clear or load: the test would read nothing defined", graph_.passes_[pass_].name));
  }
  graph_.declare(pass_, Graph::Use{.resource = image.index, .usage = Usage::DepthWrite, .op = op, .attachment = true}, ResourceKind::Image);
}

void PassBuilder::depthTest(ImageId image) {
  graph_.declare(pass_,
                 Graph::Use{.resource = image.index,
                            .usage = Usage::DepthRead,
                            .op = AttachmentOp::keep(),
                            .attachment = true,
                            .readOnlyAttachment = true},
                 ResourceKind::Image);
}

void PassBuilder::sampled(ImageId image) {
  Graph::Pass const &pass = graph_.passes_[pass_];
  if (pass.kind == PassKind::Transfer) {
    graph_.problem(std::format("pass '{}' is transfer and cannot sample", pass.name));
    return;
  }
  graph_.declare(pass_, Graph::Use::of(image.index, pass.kind == PassKind::Compute ? Usage::SampledCompute : Usage::SampledFragment),
                 ResourceKind::Image);
}

void PassBuilder::readImage(ImageId image, Usage usage) {
  if (scopeOf(usage).writes) {
    graph_.problem(std::format("pass '{}' reads an image with {}, which writes", graph_.passes_[pass_].name, nameOf(usage)));
    return;
  }
  graph_.declare(pass_, Graph::Use::of(image.index, usage), ResourceKind::Image);
}

void PassBuilder::writeImage(ImageId image, Usage usage) {
  if (!scopeOf(usage).writes) {
    graph_.problem(std::format("pass '{}' writes an image with {}, which does not write", graph_.passes_[pass_].name, nameOf(usage)));
    return;
  }
  graph_.declare(pass_, Graph::Use::of(image.index, usage), ResourceKind::Image);
}

void PassBuilder::readMemory(MemoryId memory, Usage usage) {
  if (scopeOf(usage).writes) {
    graph_.problem(std::format("pass '{}' reads a memory with {}, which writes", graph_.passes_[pass_].name, nameOf(usage)));
    return;
  }
  graph_.declare(pass_, Graph::Use::of(memory.index, usage), ResourceKind::Memory);
}

void PassBuilder::writeMemory(MemoryId memory, Usage usage) {
  if (!scopeOf(usage).writes) {
    graph_.problem(std::format("pass '{}' writes a memory with {}, which does not write", graph_.passes_[pass_].name, nameOf(usage)));
    return;
  }
  graph_.declare(pass_, Graph::Use::of(memory.index, usage), ResourceKind::Memory);
}

void PassBuilder::keep() { graph_.passes_[pass_].kept = true; }

RecordFunction Graph::takeRecord(std::uint32_t index) {
  ENGINE_CHECK(index < passes_.size(), "a pass that is not in the graph");
  if (index >= passes_.size()) {
    return {};
  }
  return std::move(passes_[index].record);
}

void Graph::clear() {
  passes_.clear();
  resources_.clear();
  declarationProblems_.clear();
  plan_ = Plan{};
  inPass_ = false;
  compiled_ = false;
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Compile
// ---------------------------------------------------------------------------------------------------------------------------------

Plan const &Graph::compile() {
  Plan &plan = plan_;
  plan = Plan{};
  plan.problems = declarationProblems_;

  std::size_t const passCount = passes_.size();
  std::size_t const resourceCount = resources_.size();
  plan.resources = resources_;
  std::vector<vk::ImageUsageFlags> owned(resourceCount);
  for (std::size_t i = 0; i < resourceCount; ++i) {
    PlannedResource &resource = plan.resources[i];
    owned[i] = resource.usage;
    resource.usage = {};
  }
  plan.passes.resize(passCount);
  for (std::size_t p = 0; p < passCount; ++p) {
    PlannedPass &planned = plan.passes[p];
    Pass const &pass = passes_[p];
    planned.name = pass.name;
    planned.kind = pass.kind;
    planned.kept = pass.kept;
    planned.uses.reserve(pass.uses.size());
    for (Use const &use : pass.uses) {
      planned.uses.push_back(PlannedUse{use.resource, use.usage});
    }
  }

  // 1. Cull. What is needed at the end is every import with a state to be left in; walking back, a pass runs when it is kept or writes
  // something that a later pass that runs (or the end) needs, and what it reads becomes needed in its turn. A pass that overwrites a
  // resource entirely ends the need for what came before it.
  std::vector<char> needed(resourceCount, 0);
  for (std::size_t i = 0; i < resourceCount; ++i) {
    needed[i] = plan.resources[i].origin == Origin::Imported && plan.resources[i].endsIn.has_value();
  }
  std::vector<char> live(passCount, 0);
  for (std::size_t p = passCount; p-- > 0;) {
    Pass const &pass = passes_[p];
    bool runs = pass.kept;
    for (Use const &use : pass.uses) {
      runs = runs || (scopeOf(use.usage).writes && needed[use.resource]);
    }
    if (!runs) {
      continue;
    }
    live[p] = 1;
    for (Use const &use : pass.uses) {
      if (readsOldContents(use.usage, use.attachment, use.op)) {
        needed[use.resource] = 1;
      } else if (overwritesAll(use.usage, use.attachment, use.op)) {
        needed[use.resource] = 0;
      }
    }
  }

  // 2. Lifetimes, and the flags a live pass needs of each image.
  std::vector<char> anyRead(resourceCount, 0);
  for (std::size_t p = 0; p < passCount; ++p) {
    PlannedPass &planned = plan.passes[p];
    if (!live[p]) {
      planned.culled = true;
      ++plan.culledPasses;
      continue;
    }
    for (Use const &use : passes_[p].uses) {
      PlannedResource &resource = plan.resources[use.resource];
      if (resource.firstPass < 0) {
        resource.firstPass = static_cast<int>(p);
      }
      resource.lastPass = static_cast<int>(p);
      if (resource.firstPass == static_cast<int>(p)) {
        resource.firstStage |= scopeOf(use.usage).stage;
      }
      resource.usage |= info(use.usage).imageUsage;
      anyRead[use.resource] = anyRead[use.resource] || !isPureWrite(use.usage);
    }
  }

  // 3. State and barriers, in the order of the passes, then the imports' last transitions.
  std::vector<ResourceState> state(resourceCount);
  std::vector<std::optional<Usage>> lastUse(resourceCount);
  std::vector<char> touched(resourceCount, 0);
  for (std::size_t i = 0; i < resourceCount; ++i) {
    if (plan.resources[i].origin == Origin::Imported) {
      state[i] = ResourceState::startingAt(plan.resources[i].startsIn);
      lastUse[i] = plan.resources[i].startsIn;
    }
  }
  std::vector<std::uint32_t> order;
  for (std::size_t p = 0; p < passCount; ++p) {
    if (!live[p]) {
      continue;
    }
    PlannedPass &planned = plan.passes[p];
    Pass const &pass = passes_[p];
    order.clear();
    for (Use const &use : pass.uses) {
      if (std::find(order.begin(), order.end(), use.resource) == order.end()) {
        order.push_back(use.resource);
      }
    }
    for (std::uint32_t const index : order) {
      PlannedResource const &resource = plan.resources[index];
      bool const isImage = resource.kind == ResourceKind::Image;
      Scope merged;
      Usage first = Usage::ColorWrite;
      Usage last = Usage::ColorWrite;
      bool haveFirst = false;
      for (Use const &use : pass.uses) {
        if (use.resource != index) {
          continue;
        }
        Scope const scope = scopeOf(use.usage);
        if (!haveFirst) {
          merged = scope;
          first = use.usage;
          haveFirst = true;
          // The first use of something with no contents must not look at them.
          bool const hasNoContents = !touched[index] && isImage && (resource.origin == Origin::Transient || !resource.startsIn.has_value());
          if (hasNoContents && readsOldContents(use.usage, use.attachment, use.op)) {
            plan.problems.push_back(std::format("pass '{}' reads '{}' with {} and nothing before it wrote '{}'", pass.name, resource.name,
                                                nameOf(use.usage), resource.name));
          }
        } else if (compatible(merged, scope)) {
          merged = merge(merged, scope);
        } else {
          plan.problems.push_back(std::format("pass '{}' uses '{}' as {} and as {} at once, in different layouts", pass.name, resource.name,
                                              nameOf(first), nameOf(use.usage)));
        }
        last = use.usage;
      }
      std::optional<Barrier> barrier = advance(state[index], merged, isImage);
      if (barrier) {
        // An image imported with no contents is made available by something outside the graph: the swapchain image, by the semaphore of its
        // acquire, which the submit waits on at `firstStage`. The transition out of `Undefined` is a write, and it is ordered after that wait
        // only by a barrier whose first scope has the wait's stage in it (a source of none is no dependency on the semaphore at all, and the
        // synchronization validation says so: SYNC-HAZARD-WRITE-AFTER-READ against vkAcquireNextImageKHR, found by the first windowed run).
        // Where the image is not acquired (a test's offscreen target) the same source costs nothing: what it waits for is already over.
        if (isImage && !touched[index] && resource.origin == Origin::Imported && !resource.startsIn) {
          barrier->srcStage |= resource.firstStage;
        }
        planned.barriers.push_back(PlannedBarrier{index, resource.kind, lastUse[index], first, *barrier});
        ++plan.barrierCount;
      }
      lastUse[index] = last;
      touched[index] = 1;
    }
  }
  for (std::size_t i = 0; i < resourceCount; ++i) {
    PlannedResource const &resource = plan.resources[i];
    if (resource.origin != Origin::Imported || !resource.endsIn || !touched[i]) {
      continue;
    }
    std::optional<Barrier> const barrier = advance(state[i], scopeOf(*resource.endsIn), resource.kind == ResourceKind::Image);
    if (barrier) {
      plan.finalBarriers.push_back(PlannedBarrier{static_cast<std::uint32_t>(i), resource.kind, lastUse[i], *resource.endsIn, *barrier});
      ++plan.barrierCount;
    }
  }

  // 4. The attachments of the raster passes, with the operations the declarations and the lifetimes give.
  for (std::size_t p = 0; p < passCount; ++p) {
    if (!live[p] || passes_[p].kind != PassKind::Raster) {
      continue;
    }
    PlannedPass &planned = plan.passes[p];
    bool haveArea = false;
    vk::SampleCountFlagBits samples = vk::SampleCountFlagBits::e1;
    for (Use const &use : passes_[p].uses) {
      if (!use.attachment) {
        continue;
      }
      PlannedResource const &resource = plan.resources[use.resource];
      bool const depthUse = use.usage == Usage::DepthWrite || use.usage == Usage::DepthRead;
      if (depthUse != isDepthFormat(resource.desc.format)) {
        plan.problems.push_back(std::format("pass '{}' uses '{}' ({}) as a {} attachment", planned.name, resource.name, vk::to_string(resource.desc.format),
                                            depthUse ? "depth" : "colour"));
      }
      if (!haveArea) {
        planned.renderArea = resource.desc.extent;
        samples = resource.desc.samples;
        haveArea = true;
      } else if (planned.renderArea != resource.desc.extent || samples != resource.desc.samples) {
        plan.problems.push_back(std::format("pass '{}' has attachments of different sizes or sample counts ('{}' is {}x{})", planned.name, resource.name,
                                            resource.desc.extent.width, resource.desc.extent.height));
      }
      bool const later = resource.lastPass > static_cast<int>(p) || (resource.origin == Origin::Imported && resource.endsIn.has_value());
      PlannedAttachment attachment{ImageId{use.resource}, use.op, use.readOnlyAttachment ? false : later, use.readOnlyAttachment};
      if (depthUse) {
        if (planned.depth) {
          plan.problems.push_back(std::format("pass '{}' has two depth attachments", planned.name));
        } else {
          planned.depth = attachment;
        }
      } else {
        planned.colors.push_back(attachment);
      }
    }
    if (!haveArea) {
      plan.problems.push_back(std::format("raster pass '{}' has no attachment to draw into", planned.name));
    }
  }

  // 5. What the flags of an import allow, what is made for nothing, and what aliasing could give back.
  std::uint64_t peak = 0;
  for (std::size_t i = 0; i < resourceCount; ++i) {
    PlannedResource const &resource = plan.resources[i];
    if (resource.origin == Origin::Imported && owned[i] != vk::ImageUsageFlags{} && (resource.usage & ~owned[i]) != vk::ImageUsageFlags{}) {
      plan.problems.push_back(std::format("imported image '{}' was made without {} that a pass needs of it", resource.name,
                                          vk::to_string(resource.usage & ~owned[i])));
    }
    if (resource.origin == Origin::Transient && resource.live()) {
      plan.transientBytes += resource.bytes;
      if (!anyRead[i]) {
        plan.warnings.push_back(std::format("transient '{}' is written and never read", resource.name));
      }
    }
  }
  // The most bytes alive at one live pass, by a sweep over the lifetimes: a resource adds its bytes at its first pass and gives them back
  // after its last (a scan of every resource for every pass was most of the compile at 200 passes).
  std::vector<std::int64_t> change(passCount + 1, 0);
  for (PlannedResource const &resource : plan.resources) {
    if (resource.origin == Origin::Transient && resource.live()) {
      change[static_cast<std::size_t>(resource.firstPass)] += static_cast<std::int64_t>(resource.bytes);
      change[static_cast<std::size_t>(resource.lastPass) + 1] -= static_cast<std::int64_t>(resource.bytes);
    }
  }
  std::int64_t running = 0;
  for (std::size_t p = 0; p < passCount; ++p) {
    running += change[p];
    if (live[p]) {
      peak = std::max(peak, static_cast<std::uint64_t>(running));
    }
  }
  plan.peakBytes = peak;
  plan.aliasableBytes = plan.transientBytes - peak;

  ENGINE_CHECK(plan.problems.empty(), [&] {
    std::string text = "the render graph is wrong:";
    for (std::string const &line : plan.problems) {
      text += "\n  ";
      text += line;
    }
    return text;
  }());
  compiled_ = true;
  return plan;
}

} // namespace rhi::graph
