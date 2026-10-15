#include "Benchmark.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iostream>

#include <glm/gtc/constants.hpp>

#include "CameraController.hpp"
#include "Engine/Engine.hpp"

namespace {

// One stretch of the route: how long, where the camera is (a distance of 0 keeps the one it has), and how it moves.
struct Phase {
  char const *name;
  float seconds;
  float distance;
  float pitchDegrees;
  float speed; // over the ground, in distances of the camera a second
  float turn;  // radians a second
};

constexpr Phase ROUTE[] = {
    {"world loading in, camera still", 15.0f, 0.0f, 0.0f, 0.0f, 0.0f},
    {"overhead, still", 15.0f, 0.0f, 0.0f, 0.0f, 0.0f},
    {"overhead, flying", 30.0f, 0.0f, 0.0f, 0.15f, 0.08f},
    {"middle height, flying", 25.0f, 300.0f, 40.0f, 0.3f, 0.10f},
    {"low over the ground, flying", 30.0f, 40.0f, 25.0f, 0.6f, 0.12f},
    {"low, turning round", 15.0f, 40.0f, 25.0f, 0.0f, 1.0f},
};
constexpr int PHASES = static_cast<int>(sizeof(ROUTE) / sizeof(ROUTE[0]));

} // namespace

Benchmark::Benchmark(Engine &engine, CameraController &camera, float scale) : engine(engine), camera(camera), scale(scale) {
  if (char const *pose = std::getenv("GAME_BENCHMARK_POSE")) {
    posed = std::sscanf(pose, "%f,%f,%f,%f,%f,%f", &poseX, &poseY, &poseZ, &poseDistance, &posePitch, &poseYaw) == 6;
  }
  if (char const *freeze = std::getenv("GAME_BENCHMARK_FREEZE")) {
    freezeAt = std::max(static_cast<float>(std::atof(freeze)), 0.0f);
  }
  if (char const *turn = std::getenv("GAME_BENCHMARK_POSE_TURN")) {
    poseTurn = static_cast<float>(std::atof(turn));
  }
}

void Benchmark::tick(float seconds) {
  if (!started) {
    started = true;
    if (!engine.getPerformanceLog().isRecording()) {
      engine.requestPerformanceLogToggle();
    }
    std::cout << "Benchmark: recording the performance log\n" << std::flush;
  }
  time += seconds;

  if (posed) {
    // One pose, held: the camera goes there at the start, and the run ends after a while.
    if (phase < 0) {
      phase = 0;
      followedTerrain = camera.isFollowingTerrain();
      camera.setFollowTerrain(false);
      camera.jumpTo(glm::vec3(poseX, poseY, poseZ));
      camera.setView(poseDistance, glm::radians(posePitch));
      camera.steer(0.0f, 0.0f, glm::radians(poseYaw));
      std::cout << "Benchmark: at the pose\n" << std::flush;
    }
    if (poseTurn != 0.0f && !frozen) {
      camera.steer(0.0f, 0.0f, glm::radians(poseTurn) * seconds);
    }
    if (freezeAt > 0.0f && !frozen && time >= freezeAt) {
      frozen = true;
      engine.setPaused(true);
      if (engine.getPerformanceLog().isRecording()) {
        engine.requestPerformanceLogToggle(); // (a frozen picture has nothing to measure: the log is closed here, as at the end of a run)
      }
      std::cout << "Benchmark: frozen at " << time << " s\n" << std::flush;
    }
    if (freezeAt <= 0.0f && time >= 14.0f * scale && !finished) {
      finished = true;
      quitAt = time + 2.0f;
      if (engine.getPerformanceLog().isRecording()) {
        engine.requestPerformanceLogToggle();
      }
    } else if (finished && time >= quitAt) {
      camera.setFollowTerrain(followedTerrain);
      engine.requestQuit();
    }
    return;
  }

  // On to the next phase when the one before is over (or the first one, at the start).
  if (phase < PHASES && (phase < 0 || time >= phaseEnd)) {
    ++phase;
    if (phase < PHASES) {
      Phase const &next = ROUTE[phase];
      phaseEnd = time + std::max(next.seconds * scale, 4.0f);
      std::cout << "Benchmark: at " << time << " s: " << next.name << "\n" << std::flush;
      if (next.distance > 0.0f) {
        camera.setView(next.distance, glm::radians(next.pitchDegrees));
      }
    }
  }

  if (phase < PHASES) {
    Phase const &now = ROUTE[phase];
    if (now.speed > 0.0f || now.turn != 0.0f) {
      camera.steer(now.speed * camera.getDistance() * seconds, 0.0f, now.turn * seconds);
    }
    return;
  }

  // The route is done: stop the log, and quit a moment later (the log is closed at the start of a frame).
  if (!finished) {
    finished = true;
    quitAt = time + 2.0f;
    if (engine.getPerformanceLog().isRecording()) {
      engine.requestPerformanceLogToggle();
    }
    std::cout << "Benchmark: done at " << time << " s\n" << std::flush;
  } else if (time >= quitAt) {
    engine.requestQuit();
  }
}
