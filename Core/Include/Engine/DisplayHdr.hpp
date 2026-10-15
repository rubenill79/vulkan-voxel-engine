#pragma once

#include "Engine/Window.hpp"

/**
 * @brief What the operating system says about HDR on the monitor a window is on.
 */
struct HdrDisplayInfo {
  /** @brief Whether the system could be asked (Windows). Where it is false the other fields are guesses, and the surface's formats are all there is to go by. */
  bool known = false;
  /** @brief Whether the monitor is in HDR mode right now (Windows' "Use HDR"). A picture made for HDR shows wrong where it is not: the values above 1 clip. */
  bool hdrOn = false;
  /** @brief The brightest the monitor can show, in nits (cd/m2), as it reports it; 0 if it did not say. */
  float peakNits = 0.0f;
  /** @brief How bright the system shows white for SDR content ("SDR content brightness"), in nits; 0 if it did not say. */
  float sdrWhiteNits = 0.0f;
};

/**
 * @brief Ask the system about HDR on the monitor that has most of a window. It builds what it asks with (the factory of the display adapters) each time, since a
 * stale one does not see a change of the monitor's mode: call it now and then, not every frame.
 * @param window The window.
 * @return The answer; `known` is false where there is no way to ask.
 */
HdrDisplayInfo queryHdrDisplay(Window const &window);
