#include "Engine/DebugOverlay.hpp"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cstddef>
#include <imgui.h>

void DebugOverlay::draw(FrameTimings const &timings, RenderStats const &stats, SceneCounts const &scene) {
  frameMs.add(timings.frameMs);
  updateMs.add(timings.updateMs);
  buildMs.add(timings.buildMs);
  guiMs.add(timings.guiMs);
  recordMs.add(stats.recordMs);
  overlayMs.add(stats.overlayMs);
  fenceWaitMs.add(stats.fenceWaitMs);
  acquireWaitMs.add(stats.acquireWaitMs);
  presentMs.add(stats.presentMs);
  if (stats.gpuMs >= 0.0f) {
    gpuMs.add(stats.gpuMs);
  }

  frameHistory[historyOffset] = timings.frameMs;
  historyOffset = (historyOffset + 1) % HISTORY_SIZE;

  // Position and size only apply the first time; after that the window is the user's to move, resize
  // and dock (a size of 0 fits the window to its content on that first frame).
  ImGui::SetNextWindowPos(ImVec2(10.0f, 10.0f), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSize(ImVec2(0.0f, 0.0f), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowBgAlpha(0.65f);
  if (ImGui::Begin("Performance (F3 hides)")) {
    float frame = frameMs.value;
    float fps = frame > 0.0f ? 1000.0f / frame : 0.0f;
    ImGui::Text("%.0f FPS  (%.2f ms)", fps, frame);
    ImGui::PlotLines("##frameTimes", frameHistory.data(), static_cast<int>(HISTORY_SIZE), static_cast<int>(historyOffset),
                     nullptr, 0.0f, FLT_MAX, ImVec2(260.0f, 40.0f));

    auto percentOfFrame = [frame](float ms) { return frame > 0.0f ? 100.0f * ms / frame : 0.0f; };

    ImGui::SeparatorText("CPU");
    ImGui::Text("Update (entities, world)%6.2f ms", updateMs.value);
    ImGui::Text("Build draw list         %6.2f ms", buildMs.value);
    ImGui::Text("GUI (build, extra wins) %6.2f ms", guiMs.value);
    ImGui::Text("Record scene            %6.2f ms", recordMs.value);
    ImGui::Text("Record GUI              %6.2f ms", overlayMs.value);
    ImGui::Text("Waiting for the GPU     %6.2f ms  %3.0f%%", fenceWaitMs.value, percentOfFrame(fenceWaitMs.value));
    ImGui::Text("Waiting for an image    %6.2f ms  %3.0f%%", acquireWaitMs.value, percentOfFrame(acquireWaitMs.value));
    ImGui::Text("Submit + present        %6.2f ms  %3.0f%%", presentMs.value, percentOfFrame(presentMs.value));

    ImGui::SeparatorText("GPU");
    if (gpuMs.initialized) {
      ImGui::Text("Rendering               %6.2f ms  %3.0f%%", gpuMs.value, percentOfFrame(gpuMs.value));
      ImGui::Text("Idle (approx.)          %6.2f ms  %3.0f%%", std::max(0.0f, frame - gpuMs.value),
                  percentOfFrame(std::max(0.0f, frame - gpuMs.value)));
    } else {
      ImGui::TextUnformatted("GPU timing unavailable");
    }

    ImGui::SeparatorText("Scene");
    ImGui::Text("%u draw calls, %u triangles", stats.drawCalls, stats.triangles);
    ImGui::Text("Chunks: %u drawn of %u loaded", scene.chunksDrawn, scene.chunksLoaded);
    ImGui::Text("Frustum culling: %s (F4)", scene.culling ? "on" : "off");

    ImGui::Separator();
    char const *limitedBy = "the CPU";
    if (fenceWaitMs.value > 0.5f * frame) {
      limitedBy = "the GPU (the CPU waits for it to finish frames)";
    } else if (acquireWaitMs.value + presentMs.value > 0.5f * frame) {
      limitedBy = "presentation (vsync / swap chain)";
    }
    ImGui::Text("Limited by: %s", limitedBy);
  }
  ImGui::End();
}
