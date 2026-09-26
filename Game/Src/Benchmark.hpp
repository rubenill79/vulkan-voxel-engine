#pragma once

class CameraController;
class Engine;

/**
 * @brief A scripted flight for measuring the game's performance without anybody at the controls: it records the performance log
 * (the same as F2) while the camera stays still, flies high over the land, at a middle height and low over the ground, and turns round,
 * and then quits. Started by setting the environment variable GAME_BENCHMARK; the log is in Logs/ as usual, and each phase is printed
 * when it begins, with the time (which is the log's time). The variable's value scales the length of the phases (GAME_BENCHMARK=0.3 is a
 * short run, for comparing settings; 1 or anything else is the full 130 s).
 */
class Benchmark {
public:
  Benchmark(Engine &engine, CameraController &camera, float scale);

  /**
   * @brief Advance the script by one simulation tick.
   * @param seconds How long the tick lasts.
   */
  void tick(float seconds);

private:
  Engine &engine;
  CameraController &camera;
  float scale;
  float time = 0.0f;
  int phase = -1;
  float phaseEnd = 0.0f;
  bool started = false;
  bool finished = false;
  float quitAt = 0.0f;
};
