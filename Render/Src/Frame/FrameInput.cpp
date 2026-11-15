#include "Frame/FrameInput.hpp"

#include "Assert/Assert.hpp"
#include "RHI/Upload.hpp"

namespace frame {

Recorded recordFrame(rhi::graph::Executor &executor, rhi::graph::Graph &graph, rhi::Frame const &frame, Target const &target, std::uint64_t index,
                     double seconds, double deltaSeconds, input::InputState const &input, FrameFunction const &fill, rhi::Uploader *uploader) {
  rhi::graph::ImageImport backbuffer;
  backbuffer.desc = rhi::graph::ImageDesc{target.format, target.extent};
  backbuffer.image = target.image;
  backbuffer.view = target.view;
  backbuffer.startsIn = target.startsIn;
  backbuffer.endsIn = target.endsIn;
  backbuffer.usage = target.usage;

  graph.clear();
  rhi::graph::ImageId const back = graph.importImage("backbuffer", backbuffer);
  // The mesh pool and the like idle in the state the draws read them in; the upload pass writes them, and so comes before every reader.
  rhi::graph::MemoryId const uploads = graph.importMemory(
      "uploads", rhi::graph::MemoryImport{.bytes = 0, .startsIn = rhi::graph::Usage::GeometryRead, .endsIn = rhi::graph::Usage::GeometryRead});
  if (uploader != nullptr && uploader->stats().queued > 0) {
    graph.addPass("upload", rhi::graph::PassKind::Transfer, [uploader, uploads](rhi::graph::PassBuilder &builder) {
      builder.writeMemory(uploads, rhi::graph::Usage::TransferDst);
      builder.keep();
      return rhi::graph::RecordFunction([uploader](rhi::graph::PassContext &context) { uploader->record(context.frame()); });
    });
  }
  if (fill) {
    FrameInput const given{index, frame, seconds, deltaSeconds, input, graph, back, uploads, target.extent, target.format};
    fill(given);
  }
  Recorded result;
  result.stats = executor.run(graph, frame);
  if (result.stats.recorded) {
    ENGINE_ASSERT(back.index < graph.plan().resources.size());
    result.backbufferFirstStage = graph.plan().resources[back.index].firstStage;
  }
  return result;
}

} // namespace frame
