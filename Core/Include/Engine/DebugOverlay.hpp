#pragma once

#include <algorithm>
#include <array>
#include <cfloat>
#include <cstddef>
#include <cstdint>

#include "Engine/ChunkStreamer.hpp"
#include "Engine/Renderer.hpp"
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
 * @brief A small ImGui window with frame rate, CPU wait times, GPU time and scene counts.
 *
 * Call draw() between Gui::beginFrame() and Gui::endFrame().
 */
class DebugOverlay {
public:
  /**
   * @brief Add the performance window to the current ImGui frame.
   * @param timings The engine's CPU-side timings for this frame.
   * @param stats What the renderer measured about the previous frame.
   * @param scene What the world contributed to the frame.
   */
  void draw(FrameTimings const &timings, RenderStats const &stats, SceneCounts const &scene);

private:
  static constexpr size_t HISTORY_SIZE = 120;

  std::array<float, HISTORY_SIZE> frameHistory{};
  size_t historyOffset = 0;

  SmoothedValue frameMs;
  SmoothedValue updateMs;
  SmoothedValue meshMs;
  SmoothedValue tickMs;
  SmoothedValue buildMs;
  SmoothedValue guiMs;
  SmoothedValue recordMs;
  SmoothedValue overlayMs;
  SmoothedValue fenceWaitMs;
  SmoothedValue acquireWaitMs;
  SmoothedValue presentMs;
  SmoothedValue gpuMs;
};
