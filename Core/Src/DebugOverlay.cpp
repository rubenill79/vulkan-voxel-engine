#include "Engine/DebugOverlay.hpp"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cstddef>
#include <imgui.h>

void DebugOverlay::draw(FrameTimings const &timings, RenderStats const &stats, SceneCounts const &scene) {
  frameMs.add(timings.frameMs);
  updateMs.add(timings.updateMs);
  meshMs.add(timings.meshMs);
  tickMs.add(timings.tickMs);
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
    ImGui::Text("Simulation ticks        %6.2f ms", tickMs.value);
    ImGui::Text("Update (entities, world)%6.2f ms", updateMs.value);
    ImGui::Text("  of which chunk meshing%6.2f ms", meshMs.value);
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
    ImGui::Text("%u draw calls for %u meshes, %u triangles", stats.drawCalls, stats.meshesDrawn, stats.triangles);
    ImGui::Text("Shadows: %u meshes in %u draw calls, %u triangles", stats.shadowMeshes, stats.shadowDrawCalls,
                stats.shadowTriangles);
    ImGui::Text("Frustum culling: %s (F4)   Sun shadows: %s (F5)", scene.culling ? "on" : "off",
                scene.shadows ? "on" : "off");
    ImGui::Text("Chunk borders: %s (F6)", scene.chunkBorderMode == 0   ? "off"
                                          : scene.chunkBorderMode == 1 ? "on"
                                                                       : "see-through");

    WorldStats const &world = scene.world;
    SimulationInfo const &simulation = scene.simulation;
    ImGui::Text("Simulation: tick %llu, %u ticks/s x%.2g, %u this frame%s (F7 pause, F8 speed)",
                static_cast<unsigned long long>(simulation.tickCount), simulation.ticksPerSecond,
                static_cast<double>(simulation.timeScale), simulation.ticksThisFrame,
                simulation.paused ? "  PAUSED" : "");

    ImGui::SeparatorText("World");
    ImGui::Text("Streaming: %zu columns loaded, %zu generating, view distance %d chunks", scene.streaming.loadedColumns,
                scene.streaming.generatingColumns, scene.streaming.viewRadius);
    if (scene.world.editedChunksKept > 0) {
      ImGui::Text("Edited chunks kept while unloaded: %zu", scene.world.editedChunksKept);
    }
    ImGui::Text("Chunks: %zu drawn / %zu meshed / %zu loaded", static_cast<size_t>(scene.chunksDrawn),
                world.meshedChunks, world.chunks);
    ImGui::Text("Waiting to be meshed: %zu (%zu in progress)", world.pendingChunks, world.meshesInFlight);
    ImGui::Text("Meshes: %.2f M triangles, %.1f MB", static_cast<double>(world.indices) / 3.0e6,
                static_cast<double>(world.meshBytes) / (1024.0 * 1024.0));
    constexpr double MEGABYTE = 1024.0 * 1024.0;
    ImGui::Text("Mesh pool: %u pages, %.1f of %.1f MB used, %.2f MB queued to upload", scene.pool.pages,
                static_cast<double>(scene.pool.usedBytes) / MEGABYTE,
                static_cast<double>(scene.pool.reservedBytes) / MEGABYTE,
                static_cast<double>(scene.pool.queuedUploadBytes) / MEGABYTE);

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
