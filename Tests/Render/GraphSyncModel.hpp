#pragma once

// A model of the hardware's synchronization rules, written apart from `advance`, that every barrier the graph makes is held against
// (Tests/Render/GraphUsageTests.cpp for one resource, GraphTests.cpp for the barriers of a whole plan).

#include <optional>
#include <string>
#include <vector>

#include "Graph/Usage.hpp"

namespace graphtest {

using namespace rhi::graph;
using Access = vk::AccessFlagBits2;
using Stage = vk::PipelineStageFlagBits2;
using Layout = vk::ImageLayout;

constexpr vk::AccessFlags2 modelWriteBits = Access::eShaderWrite | Access::eShaderStorageWrite | Access::eColorAttachmentWrite |
                                            Access::eDepthStencilAttachmentWrite | Access::eTransferWrite | Access::eHostWrite | Access::eMemoryWrite;

struct Event {
  vk::PipelineStageFlags2 stage;
  vk::AccessFlags2 access;
  bool write = false;
  long position = -1;    // the use it belongs to; -1 for the state a resource is handed over in
  long carrier = -1;     // for a layout transition, the use whose barrier carries it
};

struct Step {
  Scope use;
  std::optional<Barrier> barrier;
};

inline bool covers(vk::PipelineStageFlags2 mask, vk::PipelineStageFlags2 stages) {
  return (mask & Stage::eAllCommands) || (mask & stages) == stages;
}

/**
 * The hardware's rule, for the last write and the reads since it (every earlier write is behind the last one): an earlier access is
 * ordered before a later one, and a write is visible to it, when some barrier between them has the earlier access in its first scope
 * (all its stages, and for a write all its write bits among the source accesses) and the later one in its second (all its stages, and
 * when what came before is a write all its accesses). A layout transition is a write made at its barrier's destination, which that
 * barrier already orders and makes visible to what the barrier names.
 */
inline std::optional<std::string> findHazard(std::optional<Scope> handedOver, bool isImage, std::vector<Step> const &steps) {
  Layout current = handedOver ? handedOver->layout : Layout::eUndefined;
  std::optional<Event> lastWrite;
  std::vector<Event> reads;
  if (handedOver) {
    Event const initial{handedOver->stage, handedOver->access, handedOver->writes, -1, -1};
    if (initial.write) {
      lastWrite = initial;
    } else {
      reads.push_back(initial);
    }
  }

  auto ordered = [&](Event const &before, Event const &after, long atUse) -> bool {
    // A transition's own barrier is a candidate with its first scope waived: the transition happens after it.
    long const first = before.carrier >= 0 ? before.carrier : before.position + 1;
    for (long k = first; k <= atUse; ++k) {
      std::optional<Barrier> const &barrier = steps[static_cast<std::size_t>(k)].barrier;
      if (!barrier) {
        continue;
      }
      bool const waived = before.carrier == k;
      bool const sourceOk =
          waived || (covers(barrier->srcStage, before.stage) &&
                     (!before.write || (barrier->srcAccess & before.access & modelWriteBits) == (before.access & modelWriteBits) ||
                      (barrier->srcAccess & Access::eMemoryWrite)));
      // A transition that comes after is made at the barrier's destination, which names it by definition.
      bool const destinationOk = after.carrier >= 0 || (covers(barrier->dstStage, after.stage) &&
                                                       (!before.write || (barrier->dstAccess & after.access) == after.access));
      if (sourceOk && destinationOk) {
        return true;
      }
    }
    return false;
  };

  for (std::size_t i = 0; i < steps.size(); ++i) {
    long const at = static_cast<long>(i);
    Scope const &use = steps[i].use;
    std::optional<Barrier> const &barrier = steps[i].barrier;
    if (isImage) {
      if (barrier && barrier->changesLayout()) {
        if (barrier->oldLayout != current) {
          return "use " + std::to_string(i) + ": the barrier leaves a layout the image is not in";
        }
        if (barrier->newLayout != use.layout) {
          return "use " + std::to_string(i) + ": the barrier makes a layout the use does not want";
        }
        current = use.layout;
      } else if (use.layout != current) {
        return "use " + std::to_string(i) + ": the image is in the wrong layout";
      }
    }
    if (barrier && barrier->changesLayout()) {
      Event const transition{barrier->dstStage, Access::eMemoryWrite, true, at, at};
      if (lastWrite && !ordered(*lastWrite, transition, at)) {
        return "use " + std::to_string(i) + ": the transition is not ordered after the last write";
      }
      for (Event const &read : reads) {
        if (!ordered(read, transition, at)) {
          return "use " + std::to_string(i) + ": the transition is not ordered after a read";
        }
      }
      lastWrite = transition;
      reads.clear();
    }
    Event const now{use.stage, use.access, use.writes, at, -1};
    if (lastWrite && !ordered(*lastWrite, now, at)) {
      return "use " + std::to_string(i) + ": a use that is not ordered after, or cannot see, the last write";
    }
    if (now.write) {
      for (Event const &read : reads) {
        if (!ordered(read, now, at)) {
          return "use " + std::to_string(i) + ": a write that is not ordered after a read";
        }
      }
      lastWrite = now;
      reads.clear();
    } else {
      reads.push_back(now);
    }
  }
  return std::nullopt;
}

} // namespace graphtest
