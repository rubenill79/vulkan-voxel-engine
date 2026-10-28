#include "Graph/Graph.hpp"

#include <format>

namespace rhi::graph {

namespace {

std::string_view kindName(PassKind kind) noexcept {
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

std::string megabytes(std::uint64_t bytes) { return std::format("{:.1f} MiB", static_cast<double>(bytes) / (1024.0 * 1024.0)); }

std::string describe(PlannedResource const &resource) {
  if (resource.kind == ResourceKind::Memory) {
    return resource.bytes != 0 ? std::format("memory, {}", megabytes(resource.bytes)) : std::string("memory");
  }
  return std::format("{} {}x{}{}, {}", vk::to_string(resource.desc.format), resource.desc.extent.width, resource.desc.extent.height,
                     resource.desc.samples == vk::SampleCountFlagBits::e1 ? std::string{} : " " + vk::to_string(resource.desc.samples),
                     megabytes(resource.bytes));
}

void writeBarrier(std::string &out, Plan const &plan, PlannedBarrier const &planned) {
  PlannedResource const &resource = plan.resources[planned.resource];
  Barrier const &b = planned.barrier;
  out += std::format("      {}: {} -> {}", resource.name, planned.from ? nameOf(*planned.from) : std::string_view("(nothing)"), nameOf(planned.to));
  if (b.changesLayout()) {
    out += std::format(", {} -> {}", vk::to_string(b.oldLayout), vk::to_string(b.newLayout));
  }
  out += std::format(", {} {} -> {} {}\n", vk::to_string(b.srcStage), vk::to_string(b.srcAccess), vk::to_string(b.dstStage), vk::to_string(b.dstAccess));
}

} // namespace

std::string formatText(Plan const &plan) {
  std::string out = std::format("render graph: {} passes ({} culled), {} barriers, transients {} (at most {} alive, {} aliasable)\n", plan.passes.size(),
                                plan.culledPasses, plan.barrierCount, megabytes(plan.transientBytes), megabytes(plan.peakBytes),
                                megabytes(plan.aliasableBytes));
  for (std::size_t p = 0; p < plan.passes.size(); ++p) {
    PlannedPass const &pass = plan.passes[p];
    out += std::format("  {} {} [{}]{}{}\n", p, pass.name, kindName(pass.kind), pass.kept ? " kept" : "", pass.culled ? " CULLED" : "");
    for (PlannedUse const &use : pass.uses) {
      out += std::format("      uses {} as {}\n", plan.resources[use.resource].name, nameOf(use.usage));
    }
    if (!pass.barriers.empty()) {
      out += "    barrier before:\n";
      for (PlannedBarrier const &barrier : pass.barriers) {
        writeBarrier(out, plan, barrier);
      }
    }
    for (PlannedAttachment const &color : pass.colors) {
      out += std::format("      colour {} load {} {}\n", plan.resources[color.image.index].name,
                         color.op.load == AttachmentLoad::Clear ? "clear" : color.op.load == AttachmentLoad::Load ? "load" : "don't care",
                         color.store ? "store" : "don't store");
    }
    if (pass.depth) {
      out += std::format("      depth {} load {} {}\n", plan.resources[pass.depth->image.index].name,
                         pass.depth->op.load == AttachmentLoad::Clear ? "clear" : "load", pass.depth->store ? "store" : "don't store");
    }
  }
  if (!plan.finalBarriers.empty()) {
    out += "  after the last pass:\n";
    for (PlannedBarrier const &barrier : plan.finalBarriers) {
      writeBarrier(out, plan, barrier);
    }
  }
  out += "resources:\n";
  for (PlannedResource const &resource : plan.resources) {
    out += std::format("  {} [{}, {}] {}", resource.name, resource.origin == Origin::Transient ? "transient" : "imported", describe(resource),
                       resource.live() ? std::format("passes {} to {}", resource.firstPass, resource.lastPass) : std::string("not used"));
    out += "\n";
  }
  for (std::string const &warning : plan.warnings) {
    out += std::format("warning: {}\n", warning);
  }
  for (std::string const &problem : plan.problems) {
    out += std::format("ERROR: {}\n", problem);
  }
  return out;
}

namespace {

/** A name inside the quotes of a Graphviz label: a quote and a backslash escaped, and a line end or another control byte made a space. */
std::string dotEscaped(std::string_view name) {
  std::string out;
  out.reserve(name.size());
  for (char const c : name) {
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) {
      out += ' ';
    } else {
      out += c;
    }
  }
  return out;
}

} // namespace

std::string formatDot(Plan const &plan) {
  std::string out = "digraph render_graph {\n  rankdir=LR;\n  node [shape=box];\n";
  for (std::size_t p = 0; p < plan.passes.size(); ++p) {
    PlannedPass const &pass = plan.passes[p];
    out += std::format("  p{} [label=\"{}\\n{}\"{}];\n", p, dotEscaped(pass.name), kindName(pass.kind), pass.culled ? ", style=dashed" : "");
  }
  // An edge from the last live pass that wrote a resource to each later pass that uses it.
  std::vector<int> writer(plan.resources.size(), -1);
  for (std::size_t p = 0; p < plan.passes.size(); ++p) {
    PlannedPass const &pass = plan.passes[p];
    if (pass.culled) {
      continue;
    }
    for (PlannedUse const &use : pass.uses) {
      if (writer[use.resource] >= 0 && writer[use.resource] != static_cast<int>(p)) {
        out += std::format("  p{} -> p{} [label=\"{}\"];\n", writer[use.resource], p, dotEscaped(plan.resources[use.resource].name));
      }
    }
    for (PlannedUse const &use : pass.uses) {
      if (scopeOf(use.usage).writes) {
        writer[use.resource] = static_cast<int>(p);
      }
    }
  }
  out += "}\n";
  return out;
}

} // namespace rhi::graph
