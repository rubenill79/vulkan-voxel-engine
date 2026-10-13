#pragma once

#include <algorithm>
#include <array>
#include <cfloat>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "Engine/ChunkStreamer.hpp"
#include "Engine/KeyBindings.hpp"
#include "Engine/FarTerrain.hpp"
#include "Engine/Renderer.hpp"
#include "Engine/ThreadInfo.hpp"
#include "Engine/ThreadPool.hpp"
#include "Engine/World.hpp"

/**
 * @brief What the engine measured about a frame on the CPU side, in milliseconds.
 */
struct FrameTimings {
  /** @brief Time since the previous frame started. */
  float frameMs;
  /** @brief Time spent updating entities and the world (including chunk meshing). */
  float updateMs;
  /** @brief The part of updateMs spent re-meshing changed chunks and uploading their meshes. */
  float meshMs;
  /** @brief Time spent running simulation ticks (the fixed updates), in the frame's zero or more ticks. */
  float tickMs;
  /** @brief Time spent building the draw list. */
  float buildMs;
  /** @brief Time spent in the GUI: building it, and rendering + presenting any extra OS windows. */
  float guiMs;
  /** @brief The part of updateMs spent loading and unloading chunk columns (see ChunkStreamer::update()). */
  float streamMs = 0.0f;
  /** @brief The part of guiMs spent starting the ImGui frame (its new-frame work and the dockspace). */
  float guiBeginMs = 0.0f;
  /** @brief The part of guiMs spent refreshing the report on the threads and the display. */
  float systemReportMs = 0.0f;
  /** @brief The part of guiMs spent writing the performance log's line for the frame before. */
  float logMs = 0.0f;
  /** @brief The part of guiMs spent building the overlay's own windows (performance, threads). */
  float overlayGuiMs = 0.0f;
  /** @brief The part of guiMs spent building the game's windows. */
  float gameGuiMs = 0.0f;
  /** @brief The part of guiMs spent finishing the frame's GUI (ImGui::Render, and any extra OS windows). */
  float guiEndMs = 0.0f;
  /** @brief The part of buildMs spent making draw items for the entities. */
  float entityItemsMs = 0.0f;
  /** @brief The part of buildMs spent fitting the sun's shadow map to what the camera sees. */
  float shadowFitMs = 0.0f;
  /** @brief The part of buildMs spent culling the chunks and making draw items for them. */
  float cullMs = 0.0f;
};

/**
 * @brief The state of the fixed-rate simulation.
 */
struct SimulationInfo {
  /** @brief Ticks run since the start. */
  uint64_t tickCount = 0;
  /** @brief How many ticks a second of simulated time has. */
  uint32_t ticksPerSecond = 60;
  /** @brief How many ticks ran in this frame. */
  uint32_t ticksThisFrame = 0;
  /** @brief How fast simulated time runs compared to real time. */
  float timeScale = 1.0f;
  /** @brief Whether the simulation is paused. */
  bool paused = false;
};

/**
 * @brief What the engine knows about the voxel world's contribution to the frame.
 */
struct SceneCounts {
  /** @brief The simulation clock. */
  SimulationInfo simulation;
  /** @brief What the chunk streamer is doing. */
  StreamingStats streaming;
  /** @brief What the world holds. */
  WorldStats world;
  /** @brief How many chunks were handed to the renderer (the rest were culled or have nothing to draw). */
  uint32_t chunksDrawn = 0;
  /** @brief How many chunks in the camera's view were skipped because nothing can be seen into them (cave culling). */
  uint32_t chunksHidden = 0;
  /** @brief How many chunks in the camera's view were skipped because a recent frame showed them behind nearer surfaces. */
  uint32_t chunksOccluded = 0;
  /** @brief What the caves' search did in the frame: 0 none, 1 made whole, 2 added to, 3 kept as it was (see ChunkVisibility::search()). */
  uint32_t searchKind = 0;
  /** @brief How many chunks were left out of the sun's shadow map because a recent one showed them hidden from the sun. */
  uint32_t chunksShadowOccluded = 0;
  /** @brief How many chunks were drawn into the sun's shadow map. */
  uint32_t chunksCastingShadows = 0;
  /** @brief Whether the sun is casting shadows (they can be switched off, and the sun sets at night). */
  bool shadows = false;
  /** @brief The debug chunk borders' mode: 0 off, 1 hidden by the terrain, 2 shown through it. */
  int chunkBorderMode = 0;
  /** @brief How much GPU memory the meshes are in. */
  MeshPoolStats pool;
  /** @brief Whether chunks outside the camera's view are being skipped. */
  bool culling = true;
  /** @brief What the far terrain (the coarse tiles beyond the chunks) is doing. */
  FarTerrainStats farTerrain;
};

/**
 * @brief What the engine knows about the machine's threads and the display, for the overlay's thread window and
 * present mode picker. Refreshed a few times a second.
 */
struct SystemReport {
  /** @brief Changes each time the report is refreshed; the overlay works out rates from the new numbers then. */
  uint64_t sequence = 0;
  /** @brief When the worker pool's statistics were read. */
  std::chrono::steady_clock::time_point sampledAt;
  /** @brief What the worker threads have been doing. */
  ThreadPoolStats pool;
  /** @brief Every thread of the program (the workers, the main thread, the driver's threads, ...), busiest first. */
  std::vector<ThreadSample> threads;
  /** @brief How much processor time the whole program used lately, in percent of one core. */
  float processCpuPercent = 0.0f;
  /** @brief How many hardware threads the machine has. */
  unsigned logicalCores = 1;
  /** @brief How finished frames are shown. */
  vk::PresentModeKHR presentMode = vk::PresentModeKHR::eFifo;
  /** @brief The present modes the display surface supports. */
  std::vector<vk::PresentModeKHR> presentModes;
  /** @brief How many images the swap chain has. */
  uint32_t swapchainImages = 0;
  /** @brief How many frames can be in flight at once. */
  uint32_t framesInFlight = 0;
  /** @brief Which faces the shadow pass skips. */
  vk::CullModeFlagBits shadowCullMode = vk::CullModeFlagBits::eFront;
  /** @brief How many samples per pixel the scene is anti-aliased with. */
  uint32_t msaaSamples = 1;
  /** @brief The picture of a recent frame's depth that occlusion culling uses (owned by the renderer; null if none). */
  OcclusionBuffer const *occlusion = nullptr;
  /** @brief How the wireframe debug view shows the scene. */
  WireframeMode wireframeMode = WireframeMode::Off;
  /** @brief Whether the GPU can draw the wireframe debug view. */
  bool wireframeSupported = false;
  /** @brief How much of each frame the main thread may spend adding generated chunks and meshes to the world. */
  float streamingBudgetMs = 0.0f;
  /**
   * @brief Whether a debugger is attached. On Windows that makes every memory allocation much slower (a debug heap),
   * which the timings then show.
   */
  bool debuggerAttached = false;
  /** @brief Whether the performance log is recording. */
  bool logRecording = false;
  /** @brief How many frames it has recorded. */
  uint64_t logFrames = 0;
  /** @brief How long it has been recording, in seconds. */
  double logSeconds = 0.0;
  /** @brief Where the log is (the frames file of the current or the last recording); empty if none yet. */
  std::string logPath;
};

// An exponential moving average, so the numbers on screen are readable instead of flickering.
struct SmoothedValue {
  float value = 0.0f;
  bool initialized = false;

  void add(float sample) {
    value = initialized ? value + (sample - value) * 0.05f : sample;
    initialized = true;
  }
};

/**
 * @brief Two ImGui windows that only show things: performance (frame rate, where the CPU and the GPU spend a frame,
 * scene counts, the settings that decide how frames are shown) and threads (the worker pool, what the program's other
 * threads are doing). The settings themselves are changed in the game's menus.
 *
 * Call draw() between Gui::beginFrame() and Gui::endFrame().
 */
class DebugOverlay {
public:
  /**
   * @brief Give the keys the windows name (their text says which key hides or toggles what).
   * @param keys The bindings (must outlive the overlay); without them the text says "no key".
   */
  void setBindings(KeyBindings const *keys) { bindings = keys; }

  /**
   * @brief Add the performance and threads windows to the current ImGui frame.
   * @param timings The engine's CPU-side timings for this frame.
   * @param stats What the renderer measured about the previous frame.
   * @param scene What the world contributed to the frame.
   * @param system What the engine knows about threads and the display.
   * @param showPerformance Whether the performance window is shown; its close button clears it.
   * @param showThreads Whether the threads window is shown; its close button clears it.
   */
  void draw(FrameTimings const &timings, RenderStats const &stats, SceneCounts const &scene,
            SystemReport const &system, bool &showPerformance, bool &showThreads);

private:
  static constexpr size_t HISTORY_SIZE = 120;

  KeyBindings const *bindings = nullptr;
  // What the player's keys for an action read, or "no key".
  std::string key(Action action) const;

  std::array<float, HISTORY_SIZE> frameHistory{};
  std::array<float, HISTORY_SIZE> cpuWorkHistory{};
  std::array<float, HISTORY_SIZE> gpuBusyHistory{};
  size_t historyOffset = 0;

  // What the threads window shows, worked out from two reports at least half a second apart.
  struct WorkerRow {
    std::string name;
    float busyPercent = 0.0f; // of the time, running jobs
    float cpuPercent = 0.0f;  // of the time, actually on a core
    std::string job;          // what it is running now
    uint64_t jobsFinished = 0;
  };
  struct JobKindRow {
    std::string label;
    float perSecond = 0.0f;
    float averageMs = 0.0f;
    float longestMs = 0.0f;
  };
  std::vector<WorkerRow> workerRows;
  std::vector<JobKindRow> kindRows;
  uint64_t seenSequence = 0;
  bool havePreviousReport = false;
  ThreadPoolStats previousPool;
  std::chrono::steady_clock::time_point previousSampledAt;

  // The main thread's share of a core, measured over the same kind of interval.
  uint64_t mainCpuBefore = 0;
  std::chrono::steady_clock::time_point mainCpuTime;
  bool haveMainCpu = false;
  float mainCpuPercent = 0.0f;

  void updateThreadRows(SystemReport const &system);
  void drawThreadsWindow(SystemReport const &system, float frameMs, float cpuWorkMs, bool &show);

  bool showOcclusion = false; // draw the picture occlusion culling works from
  SmoothedValue frameMs;
  SmoothedValue updateMs;
  SmoothedValue meshMs;
  SmoothedValue streamMs;
  SmoothedValue tickMs;
  SmoothedValue buildMs;
  SmoothedValue guiMs;
  SmoothedValue guiBeginMs;
  SmoothedValue systemReportMs;
  SmoothedValue logMs;
  SmoothedValue overlayGuiMs;
  SmoothedValue gameGuiMs;
  SmoothedValue guiEndMs;
  SmoothedValue entityItemsMs;
  SmoothedValue shadowFitMs;
  SmoothedValue cullMs;
  SmoothedValue buildDrawsMs;
  SmoothedValue recordMs;
  SmoothedValue overlayMs;
  SmoothedValue fenceWaitMs;
  SmoothedValue acquireWaitMs;
  SmoothedValue presentMs;
  SmoothedValue gpuMs;
  SmoothedValue gpuUploadsMs;
  SmoothedValue gpuCullMs;
  SmoothedValue gpuShadowMs;
  SmoothedValue gpuMirrorMs;
  SmoothedValue gpuImageWaitMs;
  SmoothedValue gpuSceneMs;
  SmoothedValue gpuSkyMs;
  SmoothedValue gpuBackdropMs;
  SmoothedValue gpuChunksMs;
  SmoothedValue gpuWaterMs;
  SmoothedValue gpuCloudsMs;
  SmoothedValue gpuOverlayMs;
  SmoothedValue gpuIdleGapMs;
};
