#pragma once

class CameraController;
class Engine;

/**
 * @brief A scripted flight for measuring the game's performance without anybody at the controls: it records the performance log
 * (the same as F2) while the camera stays still, flies high over the land, at a middle height and low over the ground, and turns round,
 * and then quits. Started by setting the environment variable GAME_BENCHMARK; the log is in Logs/ as usual, and each phase is printed
 * when it begins, with the time (which is the log's time). The variable's value scales the length of the phases (GAME_BENCHMARK=0.3 is a
 * short run, for comparing settings; 1 or anything else is the full 130 s). With GAME_BENCHMARK_POSE="x,y,z,distance,pitch,yaw" (z the
 * height of what it looks at; pitch and yaw in degrees) the camera is put at that pose instead, not following the ground, and stays there for 14 s
 * times the scale (for taking the same picture in different builds). With GAME_BENCHMARK_FREEZE=<seconds> as well, the simulation is paused
 * that many seconds into the pose (the clouds, the ripples and the day stop), so that pictures taken in different builds can be compared
 * pixel by pixel; the run does not end by itself then. With GAME_BENCHMARK_POSE_TURN=<degrees a second> the camera turns on the spot at that rate while it is at the pose
 * (a camera that moves, for looking at what the temporal upscalers do to a bright thing; not together with a freeze).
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
  bool posed = false;
  bool followedTerrain = true; // (put back at the end: it is a setting, which is saved)
  float poseX = 0.0f;
  float poseY = 0.0f;
  float poseZ = 0.0f;
  float poseDistance = 0.0f;
  float posePitch = 0.0f;
  float poseYaw = 0.0f;
  float freezeAt = 0.0f; // seconds into the pose to pause the simulation at, or 0
  float poseTurn = 0.0f; // degrees a second that the camera turns at the pose
  bool frozen = false;
  float quitAt = 0.0f;
};
