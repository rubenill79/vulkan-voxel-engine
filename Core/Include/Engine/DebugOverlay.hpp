#pragma once

#include <algorithm>
#include <array>
#include <cfloat>
#include <cstddef>
#include <cstdint>

#include "Engine/Renderer.hpp"

/**
 * @brief What the engine measured about a frame on the CPU side, in milliseconds.
 */
struct FrameTimings {
  /** @brief Time since the previous frame started. */
  float frameMs;
  /** @brief Time spent updating entities. */
  float updateMs;
  /** @brief Time spent building the draw list. */
  float buildMs;
  /** @brief Time spent in the GUI: building it, and rendering + presenting any extra OS windows. */
  float guiMs;
};

/**
 * @brief What the engine knows about the voxel world's contribution to the frame.
 */
struct SceneCounts {
  /** @brief How many chunks the world holds. */
  uint32_t chunksLoaded = 0;
  /** @brief How many chunks were handed to the renderer (the rest were culled or have nothing to draw). */
  uint32_t chunksDrawn = 0;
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
  SmoothedValue buildMs;
  SmoothedValue guiMs;
  SmoothedValue recordMs;
  SmoothedValue overlayMs;
  SmoothedValue fenceWaitMs;
  SmoothedValue acquireWaitMs;
  SmoothedValue presentMs;
  SmoothedValue gpuMs;
};
