#include "Engine/DebugOverlay.hpp"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <imgui.h>

namespace {

char const *presentModeLabel(vk::PresentModeKHR mode) {
  switch (mode) {
  case vk::PresentModeKHR::eFifo:
    return "FIFO (vsync)";
  case vk::PresentModeKHR::eMailbox:
    return "Mailbox (newest frame, no tearing)";
  case vk::PresentModeKHR::eImmediate:
    return "Immediate (no vsync, may tear)";
  case vk::PresentModeKHR::eFifoRelaxed:
    return "FIFO relaxed (vsync unless late)";
  default:
    return "other";
  }
}

// A small line graph of the last frames' values, with the latest one as its caption.
void plotHistory(char const *id, std::array<float, 120> const &history, size_t offset, char const *caption,
                 float latest, float maximum) {
  char text[64];
  std::snprintf(text, sizeof(text), "%s %.1f ms", caption, static_cast<double>(latest));
  ImGui::PlotLines(id, history.data(), static_cast<int>(history.size()), static_cast<int>(offset), text, 0.0f, maximum,
                   ImVec2(260.0f, 32.0f));
}

} // namespace

void DebugOverlay::draw(FrameTimings const &timings, RenderStats const &stats, SceneCounts const &scene,
                        SystemReport const &system, bool &showPerformance, bool &showThreads) {
  static_assert(HISTORY_SIZE == 120, "plotHistory() takes arrays of 120");

  frameMs.add(timings.frameMs);
  updateMs.add(timings.updateMs);
  meshMs.add(timings.meshMs);
  streamMs.add(timings.streamMs);
  tickMs.add(timings.tickMs);
  buildMs.add(timings.buildMs);
  guiMs.add(timings.guiMs);
  guiBeginMs.add(timings.guiBeginMs);
  systemReportMs.add(timings.systemReportMs);
  logMs.add(timings.logMs);
  overlayGuiMs.add(timings.overlayGuiMs);
  gameGuiMs.add(timings.gameGuiMs);
  guiEndMs.add(timings.guiEndMs);
  entityItemsMs.add(timings.entityItemsMs);
  shadowFitMs.add(timings.shadowFitMs);
  cullMs.add(timings.cullMs);
  buildDrawsMs.add(stats.buildDrawsMs);
  recordMs.add(stats.recordMs);
  overlayMs.add(stats.overlayMs);
  fenceWaitMs.add(stats.fenceWaitMs);
  acquireWaitMs.add(stats.acquireWaitMs);
  presentMs.add(stats.presentMs);
  if (stats.gpuMs >= 0.0f) {
    gpuMs.add(stats.gpuMs);
    gpuUploadsMs.add(stats.gpuUploadsMs);
    gpuCullMs.add(stats.gpuCullMs);
    gpuShadowMs.add(stats.gpuShadowMs);
    gpuMirrorMs.add(stats.gpuMirrorMs);
    gpuImageWaitMs.add(stats.gpuImageWaitMs);
    gpuSceneMs.add(stats.gpuSceneMs);
    gpuSkyMs.add(stats.gpuSkyMs);
    gpuBackdropMs.add(stats.gpuBackdropMs);
    gpuChunksMs.add(stats.gpuChunksMs);
    gpuWaterMs.add(stats.gpuWaterMs);
    gpuCloudsMs.add(stats.gpuCloudsMs);
    gpuOverlayMs.add(stats.gpuOverlayMs);
  }
  if (stats.gpuIdleGapMs >= 0.0f) {
    gpuIdleGapMs.add(stats.gpuIdleGapMs);
  }

  // What the CPU did in the frame, and what the GPU did (not counting the time it was made to wait).
  float cpuWork = std::max(0.0f, timings.frameMs - stats.fenceWaitMs - stats.acquireWaitMs - stats.presentMs);
  float gpuBusy = stats.gpuMs >= 0.0f ? std::max(0.0f, stats.gpuMs - stats.gpuImageWaitMs) : 0.0f;
  frameHistory[historyOffset] = timings.frameMs;
  cpuWorkHistory[historyOffset] = cpuWork;
  gpuBusyHistory[historyOffset] = gpuBusy;
  historyOffset = (historyOffset + 1) % HISTORY_SIZE;

  // Position and size only apply the first time; after that the window is the user's to move, resize
  // and dock (a size of 0 fits the window to its content on that first frame).
  // (The window's close button clears showPerformance, so whether to call End() is remembered from before Begin().)
  bool const performanceDrawn = showPerformance;
  if (performanceDrawn) {
    ImGui::SetNextWindowPos(ImVec2(10.0f, 30.0f), ImGuiCond_FirstUseEver); // under the game's menu bar
    ImGui::SetNextWindowSize(ImVec2(0.0f, 0.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowBgAlpha(0.65f);
  }
  if (performanceDrawn && ImGui::Begin(("Performance (" + key(Action::PerformanceWindows) + " hides)###performance").c_str(), &showPerformance)) {
    float frame = frameMs.value;
    float fps = frame > 0.0f ? 1000.0f / frame : 0.0f;
    ImGui::Text("%.0f FPS  (%.2f ms)", fps, frame);
    if (system.debuggerAttached) {
      ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.3f, 1.0f), "A DEBUGGER IS ATTACHED. On Windows that makes every");
      ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.3f, 1.0f), "memory allocation much slower, worse as the world");
      ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.3f, 1.0f), "grows. Start without debugging (Ctrl+F5) to measure.");
    }
#ifndef NDEBUG
    ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.2f, 1.0f), "Debug build: much slower than Release, and the validation");
    ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.2f, 1.0f), "layers are on. Judge performance in a Release build.");
#endif
    ImGui::Text("Worst of the last %zu frames: %.1f ms", HISTORY_SIZE,
                static_cast<double>(*std::ranges::max_element(frameHistory)));
    float scale = std::max(16.7f, *std::ranges::max_element(frameHistory));
    plotHistory("##frameTimes", frameHistory, historyOffset, "Frame", timings.frameMs, scale);
    plotHistory("##cpuWork", cpuWorkHistory, historyOffset, "CPU working", cpuWork, scale);
    plotHistory("##gpuBusy", gpuBusyHistory, historyOffset, "GPU busy", gpuBusy, scale);

    auto percentOfFrame = [frame](float ms) { return frame > 0.0f ? 100.0f * ms / frame : 0.0f; };

    ImGui::SeparatorText("CPU");
    ImGui::Text("Simulation ticks        %6.2f ms", tickMs.value);
    ImGui::Text("Update (entities, world)%6.2f ms", updateMs.value);
    ImGui::Text("  of which chunk meshing%6.2f ms", meshMs.value);
    ImGui::Text("  of which streaming    %6.2f ms", streamMs.value);
    ImGui::Text("Build draw list         %6.2f ms", buildMs.value);
    ImGui::Text("  of which chunk culling%6.2f ms", cullMs.value);
    ImGui::Text("  of which shadow fit   %6.2f ms", shadowFitMs.value);
    ImGui::Text("  of which entities     %6.2f ms", entityItemsMs.value);
    ImGui::Text("GUI (build, extra wins) %6.2f ms", guiMs.value);
    ImGui::Text("  of which new frame    %6.2f ms", guiBeginMs.value);
    ImGui::Text("  of which thread report%6.2f ms", systemReportMs.value);
    ImGui::Text("  of which these windows%6.2f ms", overlayGuiMs.value);
    ImGui::Text("  of which log file     %6.2f ms", logMs.value);
    ImGui::Text("  of which game windows %6.2f ms", gameGuiMs.value);
    ImGui::Text("  of which finishing it %6.2f ms", guiEndMs.value);
    ImGui::Text("Draw commands           %6.2f ms", buildDrawsMs.value);
    ImGui::Text("Record scene            %6.2f ms", recordMs.value);
    ImGui::Text("Record GUI              %6.2f ms", overlayMs.value);
    ImGui::Text("Waiting for the GPU     %6.2f ms  %3.0f%%", fenceWaitMs.value, percentOfFrame(fenceWaitMs.value));
    ImGui::Text("Waiting for an image    %6.2f ms  %3.0f%%", acquireWaitMs.value, percentOfFrame(acquireWaitMs.value));
    ImGui::Text("Submit + present        %6.2f ms  %3.0f%%", presentMs.value, percentOfFrame(presentMs.value));

    ImGui::SeparatorText("GPU (measured on the GPU's own clock)");
    float gpuBusySmoothed = 0.0f;
    if (gpuMs.initialized) {
      gpuBusySmoothed = std::max(0.0f, gpuMs.value - gpuImageWaitMs.value);
      ImGui::Text("Busy                    %6.2f ms  %3.0f%%", gpuBusySmoothed, percentOfFrame(gpuBusySmoothed));
      ImGui::Text("  copying meshes        %6.2f ms", gpuUploadsMs.value);
      ImGui::Text("  culling chunks        %6.2f ms", gpuCullMs.value);
      ImGui::Text("  shadow pass           %6.2f ms", gpuShadowMs.value);
      ImGui::Text("  reflections, clouds, air %6.2f ms", gpuMirrorMs.value);
      ImGui::Text("  scene                 %6.2f ms", gpuSceneMs.value);
      ImGui::Text("    sky                 %6.2f ms", gpuSkyMs.value);
      ImGui::Text("    far terrain         %6.2f ms", gpuBackdropMs.value);
      ImGui::Text("    chunks and plants   %6.2f ms", gpuChunksMs.value);
      ImGui::Text("    water and glass     %6.2f ms", gpuWaterMs.value);
      ImGui::Text("    clouds, rain, snow  %6.2f ms", gpuCloudsMs.value);
      ImGui::Text("  GUI                   %6.2f ms", gpuOverlayMs.value);
      ImGui::Text("Waiting for the image   %6.2f ms  %3.0f%%", gpuImageWaitMs.value,
                  percentOfFrame(gpuImageWaitMs.value));
      if (gpuIdleGapMs.initialized) {
        ImGui::Text("Idle between frames     %6.2f ms  %3.0f%%", gpuIdleGapMs.value,
                    percentOfFrame(gpuIdleGapMs.value));
      }
      ImGui::TextDisabled("Waiting for the image: work is ready but the display hasn't released the image yet.");
      ImGui::TextDisabled("Idle between frames: nothing was submitted (the CPU was late).");
    } else {
      ImGui::TextUnformatted("GPU timing unavailable");
    }

    // How finished frames reach the screen decides how long the GPU and the CPU wait for the display. (These are set in
    // the Graphics menu.)
    ImGui::SeparatorText("Presentation");
    ImGui::Text("Present mode: %s", presentModeLabel(system.presentMode));
    ImGui::Text("%u swap chain images, %u frames in flight, %ux MSAA", system.swapchainImages, system.framesInFlight,
                system.msaaSamples);
    ImGui::TextDisabled("Immediate shows the real speed: no waiting for the display.");

    // Writes the numbers on this window to files, frame by frame, so that they can be read afterwards (Debug menu, or F2).
    ImGui::SeparatorText("Performance log");
    ImGui::TextUnformatted(system.logRecording ? ("Recording (" + key(Action::PerformanceLog) + " stops it)").c_str()
                                               : ("Not recording (" + key(Action::PerformanceLog) + " starts it)").c_str());
    if (system.logRecording) {
      ImGui::Text("Recording: %llu frames, %.0f s", static_cast<unsigned long long>(system.logFrames),
                  system.logSeconds);
    }
    if (!system.logPath.empty()) {
      ImGui::TextWrapped("%s %s", system.logRecording ? "Writing" : "Last log:", system.logPath.c_str());
    }

    ImGui::SeparatorText("Scene");
    ImGui::Text("%u draw calls (%u commands) for %u meshes, %u triangles", stats.drawCalls, stats.drawCommands,
                stats.meshesDrawn, stats.triangles);
    ImGui::Text("Shadows: %u meshes in %u draw calls, %u triangles", stats.shadowMeshes, stats.shadowDrawCalls,
                stats.shadowTriangles);
    if (stats.tracedShadows || stats.rayTracing.instances > 0) {
      ImGui::Text("Rays: %u instances in %u structures (%.1f MB), %u built, %u waiting; CPU %.2f ms (%.2f making them)", stats.rayTracing.instances,
                  stats.rayTracing.geometries, static_cast<double>(stats.rayTracing.bytes) / 1.0e6, stats.rayTracing.built,
                  stats.rayTracing.waiting, static_cast<double>(stats.rayTracing.cpuMs), static_cast<double>(stats.rayTracing.buildCpuMs));
    }
    if (stats.mirrorPasses > 0) {
      // (Less than all of a picture is drawn when the water is seen on part of the screen only: Settings > Advanced, "Draw the reflections only where there is water".)
      ImGui::Text("Water reflections: %u drawn, %.0f%% of their pictures, %llu triangles", stats.mirrorPasses, static_cast<double>(stats.mirrorArea) * 100.0,
                  static_cast<unsigned long long>(stats.mirrorTriangles));
    } else {
      ImGui::Text("Water reflections: none drawn");
    }
    if (stats.modelInstances > 0) {
      ImGui::Text("Models: %u placed, %u in view", stats.modelInstances, stats.modelsDrawn);
    }
    ImGui::Text("Frustum culling: %s (%s)   Sun shadows: %s (%s)", scene.culling ? "on" : "off", key(Action::FrustumCulling).c_str(),
                scene.shadows ? "on" : "off", key(Action::Shadows).c_str());

    // Shows the triangles the GPU is given: how the mesher cut the chunks up (merged quads, one color per chunk).
    if (system.wireframeSupported) {
      ImGui::Text("Wireframe: %s (%s)", system.wireframeMode == WireframeMode::Overlay ? "outlines over the scene"
                                        : system.wireframeMode == WireframeMode::Only  ? "outlines only"
                                                                                       : "off",
                  key(Action::Wireframe).c_str());
    } else {
      ImGui::TextDisabled("Wireframe: this GPU can't draw triangles as lines");
    }
    ImGui::Text("Chunk borders: %s (%s)", scene.chunkBorderMode == 0   ? "off"
                                          : scene.chunkBorderMode == 1 ? "on"
                                                                       : "see-through",
                key(Action::ChunkBorders).c_str());

    WorldStats const &world = scene.world;
    SimulationInfo const &simulation = scene.simulation;
    ImGui::Text("Simulation: tick %llu, %u ticks/s x%.2g, %u this frame%s (%s pause, %s speed)",
                static_cast<unsigned long long>(simulation.tickCount), simulation.ticksPerSecond,
                static_cast<double>(simulation.timeScale), simulation.ticksThisFrame,
                simulation.paused ? "  PAUSED" : "", key(Action::Pause).c_str(), key(Action::SimulationSpeed).c_str());

    ImGui::SeparatorText("World");
    ImGui::Text("Streaming: %zu columns loaded, %zu generating, view distance %d chunks", scene.streaming.loadedColumns,
                scene.streaming.generatingColumns, scene.streaming.viewRadius);
    if (scene.world.editedChunksKept > 0) {
      ImGui::Text("Edited chunks kept while unloaded: %zu", scene.world.editedChunksKept);
    }
    ImGui::Text("Chunks: %zu drawn / %zu meshed / %zu loaded", static_cast<size_t>(scene.chunksDrawn),
                world.meshedChunks, world.chunks);
    ImGui::Text("In view but skipped: %zu closed off (caves), %zu hidden behind the ground",
                static_cast<size_t>(scene.chunksHidden), static_cast<size_t>(scene.chunksOccluded));
    ImGui::Text("Left out of the shadow map (hidden from the sun): %zu", static_cast<size_t>(scene.chunksShadowOccluded));

    // The picture of a recent frame's depth that the second kind of skipping works from: bright is near, dark is far, black
    // is nothing drawn. Every other part is drawn, to keep this cheap.
    ImGui::Checkbox("Show the occlusion picture", &showOcclusion);
    if (showOcclusion && system.occlusion) {
      if (!system.occlusion->isValid()) {
        ImGui::TextDisabled("(no picture yet: this GPU can't make it, or no frame has finished)");
      } else {
        constexpr float CELL = 2.0f;
        ImVec2 origin = ImGui::GetCursorScreenPos();
        ImDrawList *drawList = ImGui::GetWindowDrawList();
        for (uint32_t y = 0; y < system.occlusion->getHeight(); y += 2) {
          for (uint32_t x = 0; x < system.occlusion->getWidth(); x += 2) {
            float distance = std::max(system.occlusion->getDistance(x, y), 1.0f);
            float shade = std::clamp(1.25f - std::log10(distance) * 0.35f, 0.0f, 1.0f);
            auto grey = static_cast<int>(shade * 255.0f);
            ImVec2 from(origin.x + static_cast<float>(x / 2) * CELL, origin.y + static_cast<float>(y / 2) * CELL);
            drawList->AddRectFilled(from, ImVec2(from.x + CELL, from.y + CELL), IM_COL32(grey, grey, grey, 255));
          }
        }
        ImGui::Dummy(ImVec2(static_cast<float>(system.occlusion->getWidth() / 2) * CELL,
                            static_cast<float>(system.occlusion->getHeight() / 2) * CELL));
      }
    }
    ImGui::Text("Far terrain: %zu tiles (%.2f M triangles), %zu being built", scene.farTerrain.tiles,
                static_cast<double>(scene.farTerrain.triangles) / 1.0e6, scene.farTerrain.building);
    ImGui::Text("Waiting to be meshed: %zu (%zu in progress)", world.pendingChunks, world.meshesInFlight);
    ImGui::Text("Meshes: %.2f M triangles, %.1f MB", static_cast<double>(world.indices) / 3.0e6,
                static_cast<double>(world.meshBytes) / (1024.0 * 1024.0));
    constexpr double MEGABYTE = 1024.0 * 1024.0;
    ImGui::Text("Mesh pool: %u pages, %.1f of %.1f MB used, %.2f MB queued to upload", scene.pool.pages,
                static_cast<double>(scene.pool.usedBytes) / MEGABYTE,
                static_cast<double>(scene.pool.reservedBytes) / MEGABYTE,
                static_cast<double>(scene.pool.queuedUploadBytes) / MEGABYTE);

    // What holds the frame rate down, judged from the measurements above.
    ImGui::Separator();
    float cpuWorkSmoothed = std::max(0.0f, frame - fenceWaitMs.value - acquireWaitMs.value - presentMs.value);
    char const *limitedBy = "nothing that is saturated (the frame rate is being paced, most likely by the display)";
    if (gpuMs.initialized && gpuBusySmoothed > 0.85f * frame) {
      limitedBy = "the GPU: it is busy for nearly the whole frame";
    } else if (cpuWorkSmoothed > 0.85f * frame) {
      limitedBy = "the CPU: the main thread is busy for nearly the whole frame";
    } else if (gpuMs.initialized && gpuImageWaitMs.value > 0.25f * frame) {
      limitedBy =
          "presentation: the GPU waits for the display to release the swap chain image (try another present mode)";
    } else if (gpuMs.initialized && gpuIdleGapMs.initialized && gpuIdleGapMs.value > 0.25f * frame) {
      limitedBy = "the CPU feeding the GPU: the GPU sits idle between frames";
    }
    ImGui::TextWrapped("Limited by: %s", limitedBy);
  }
  if (performanceDrawn) {
    ImGui::End();
  }

  if (showThreads) {
    updateThreadRows(system);
    drawThreadsWindow(system, frameMs.value, cpuWorkHistory[(historyOffset + HISTORY_SIZE - 1) % HISTORY_SIZE],
                      showThreads);
  }
}

void DebugOverlay::updateThreadRows(SystemReport const &system) {
  using Clock = std::chrono::steady_clock;

  // The main thread: how much of a core it used since the last look (this runs on it).
  auto now = Clock::now();
  if (!haveMainCpu) {
    mainCpuBefore = currentThreadCpuNanoseconds();
    mainCpuTime = now;
    haveMainCpu = true;
  } else if (std::chrono::duration<double>(now - mainCpuTime).count() >= 0.5) {
    uint64_t cpu = currentThreadCpuNanoseconds();
    double seconds = std::chrono::duration<double>(now - mainCpuTime).count();
    mainCpuPercent = static_cast<float>(100.0 * static_cast<double>(cpu - mainCpuBefore) * 1e-9 / seconds);
    mainCpuBefore = cpu;
    mainCpuTime = now;
  }

  // The worker pool: rates from the change between two reports at least half a second apart.
  if (system.sequence == seenSequence) {
    return;
  }
  if (!havePreviousReport) {
    previousPool = system.pool;
    previousSampledAt = system.sampledAt;
    havePreviousReport = true;
    seenSequence = system.sequence;
    return;
  }
  double seconds = std::chrono::duration<double>(system.sampledAt - previousSampledAt).count();
  if (seconds < 0.5) {
    return; // keep waiting: the next report will be further from the baseline
  }
  seenSequence = system.sequence;

  workerRows.clear();
  for (std::size_t i = 0; i < system.pool.workers.size() && i < previousPool.workers.size(); ++i) {
    ThreadPoolStats::Worker const &latest = system.pool.workers[i];
    ThreadPoolStats::Worker const &before = previousPool.workers[i];
    WorkerRow row;
    row.name = latest.name;
    row.busyPercent =
        std::clamp(static_cast<float>(100.0 * (latest.busySeconds - before.busySeconds) / seconds), 0.0f, 100.0f);
    row.cpuPercent =
        std::clamp(static_cast<float>(100.0 * (latest.cpuSeconds - before.cpuSeconds) / seconds), 0.0f, 100.0f);
    row.job = latest.runningJob ? latest.runningJob : "";
    row.jobsFinished = latest.jobsFinished;
    workerRows.push_back(std::move(row));
  }

  std::vector<JobKindRow> previousKinds = std::move(kindRows);
  kindRows.clear();
  for (ThreadPoolStats::Kind const &kind : system.pool.kinds) {
    ThreadPoolStats::Kind before;
    for (ThreadPoolStats::Kind const &candidate : previousPool.kinds) {
      if (candidate.label == kind.label) {
        before = candidate;
      }
    }
    JobKindRow row;
    row.label = kind.label;
    uint64_t finished = kind.finished - before.finished;
    row.perSecond = static_cast<float>(static_cast<double>(finished) / seconds);
    row.averageMs = finished > 0 ? static_cast<float>(1000.0 * (kind.totalSeconds - before.totalSeconds) /
                                                     static_cast<double>(finished))
                                 : 0.0f;
    // The longest job of the last few seconds: it fades, so that one slow job is still visible a moment later.
    float longest = static_cast<float>(1000.0 * kind.longestSeconds);
    for (JobKindRow const &old : previousKinds) {
      if (old.label == row.label) {
        longest = std::max(longest, old.longestMs * 0.8f);
      }
    }
    row.longestMs = longest;
    kindRows.push_back(std::move(row));
  }

  previousPool = system.pool;
  previousSampledAt = system.sampledAt;
}

std::string DebugOverlay::key(Action action) const {
  std::string const keys = bindings ? bindings->describe(action) : std::string();
  return keys.empty() ? "no key" : keys;
}

void DebugOverlay::drawThreadsWindow(SystemReport const &system, float frameMs, float cpuWorkMs, bool &show) {
  ImGui::SetNextWindowPos(ImVec2(10.0f, 720.0f), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSize(ImVec2(0.0f, 0.0f), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowBgAlpha(0.65f);
  if (!ImGui::Begin(("Threads (" + key(Action::PerformanceWindows) + " hides)###threads").c_str(), &show)) {
    ImGui::End();
    return;
  }

  ImGui::Text("%u logical cores; the program used %.0f%% of one core (= %.1f cores)", system.logicalCores,
              static_cast<double>(system.processCpuPercent), static_cast<double>(system.processCpuPercent) / 100.0);
  ImGui::Text("Main thread: %.0f%% of a core; %.1f of each %.1f ms frame is work, the rest is waiting",
              static_cast<double>(mainCpuPercent), static_cast<double>(cpuWorkMs), static_cast<double>(frameMs));

  ImGui::SeparatorText("Worker threads (below normal priority)");
  ImGui::Text("Waiting jobs: %zu normal (meshing), %zu background (generation)", system.pool.normalQueued,
              system.pool.backgroundQueued);
  ImGui::TextDisabled("Busy = running a job; Core = actually on a core. Core well under Busy means the OS is");
  ImGui::TextDisabled("keeping the thread off the cores (starved by other work).");
  if (ImGui::BeginTable("workers", 5, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
    ImGui::TableSetupColumn("Thread");
    ImGui::TableSetupColumn("Busy");
    ImGui::TableSetupColumn("Core");
    ImGui::TableSetupColumn("Running");
    ImGui::TableSetupColumn("Jobs done");
    ImGui::TableHeadersRow();
    for (WorkerRow const &row : workerRows) {
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      ImGui::TextUnformatted(row.name.c_str());
      ImGui::TableNextColumn();
      ImGui::Text("%3.0f%%", static_cast<double>(row.busyPercent));
      ImGui::TableNextColumn();
      ImGui::Text("%3.0f%%", static_cast<double>(row.cpuPercent));
      ImGui::TableNextColumn();
      ImGui::TextUnformatted(row.job.empty() ? "-" : row.job.c_str());
      ImGui::TableNextColumn();
      ImGui::Text("%llu", static_cast<unsigned long long>(row.jobsFinished));
    }
    ImGui::EndTable();
  }

  if (!kindRows.empty() && ImGui::BeginTable("kinds", 4, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
    ImGui::TableSetupColumn("Job");
    ImGui::TableSetupColumn("Per second");
    ImGui::TableSetupColumn("Average");
    ImGui::TableSetupColumn("Longest");
    ImGui::TableHeadersRow();
    for (JobKindRow const &row : kindRows) {
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      ImGui::TextUnformatted(row.label.c_str());
      ImGui::TableNextColumn();
      ImGui::Text("%.1f", static_cast<double>(row.perSecond));
      ImGui::TableNextColumn();
      ImGui::Text("%.2f ms", static_cast<double>(row.averageMs));
      ImGui::TableNextColumn();
      ImGui::Text("%.1f ms", static_cast<double>(row.longestMs));
    }
    ImGui::EndTable();
  }

  ImGui::SeparatorText("All threads of the program (busiest first)");
  ImGui::TextDisabled("Unnamed ones belong to the graphics driver and the window system.");
  if (ImGui::BeginTable("threads", 3, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
    ImGui::TableSetupColumn("Id");
    ImGui::TableSetupColumn("Name");
    ImGui::TableSetupColumn("Core");
    ImGui::TableHeadersRow();
    std::size_t shown = 0;
    for (ThreadSample const &thread : system.threads) {
      if (++shown > 16) {
        break;
      }
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      ImGui::Text("%llu", static_cast<unsigned long long>(thread.id));
      ImGui::TableNextColumn();
      ImGui::TextUnformatted(thread.name.empty() ? "(unnamed)" : thread.name.c_str());
      ImGui::TableNextColumn();
      ImGui::Text("%5.1f%%", static_cast<double>(thread.cpuPercent));
    }
    ImGui::EndTable();
  }
  ImGui::Text("%zu threads in all", system.threads.size());
  ImGui::End();
}
