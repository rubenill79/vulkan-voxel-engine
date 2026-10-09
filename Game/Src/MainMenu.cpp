#include "MainMenu.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <utility>
#include <vector>

#include <imgui.h>

#include "BuildController.hpp"
#include "CameraController.hpp"
#include "Engine/Chunk.hpp"
#include "Engine/Engine.hpp"
#include "LightingController.hpp"
#include "WeatherController.hpp"
#include "SaveWindow.hpp"
#include "SettingsWindow.hpp"

namespace {

// How long the result of a save or load stays in the menu bar.
constexpr double STATUS_SECONDS = 6.0;

} // namespace

MainMenu::MainMenu(Engine &engine, uint32_t const &seed, BuildController &build, CameraController &camera,
                   LightingController &lighting, WeatherController &weather, SaveWindow &saves, SettingsWindow &settings,
                   std::function<void(int)> onViewDistanceChanged, std::function<void()> onNewWorld, std::function<void()> onFactoryDemo)
    : engine(engine), seed(seed), build(build), camera(camera), lighting(lighting), weather(weather), saves(saves), settings(settings),
      onViewDistanceChanged(std::move(onViewDistanceChanged)), onNewWorld(std::move(onNewWorld)),
      onFactoryDemo(std::move(onFactoryDemo)) {}

void MainMenu::drawGui() {
  if (ImGui::BeginMainMenuBar()) {
    if (ImGui::BeginMenu("File")) {
      drawFileMenu();
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("World")) {
      drawWorldMenu();
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Build")) {
      build.drawMenu();
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Camera")) {
      drawCameraMenu();
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Environment")) {
      lighting.drawMenu();
      if (ImGui::BeginMenu("Weather")) {
        weather.drawMenu();
        ImGui::EndMenu();
      }
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Graphics")) {
      drawGraphicsMenu();
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Performance")) {
      drawPerformanceMenu();
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Debug")) {
      drawDebugMenu();
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Help")) {
      drawHelpMenu();
      ImGui::EndMenu();
    }
    drawStatus();
    ImGui::EndMainMenuBar();
  }
  drawNewWorldPopup();
}

void MainMenu::drawFileMenu() {
  if (ImGui::MenuItem("Save", "F9")) {
    engine.requestSave("quicksave");
  }
  if (ImGui::MenuItem("Load", "F11")) {
    engine.requestLoad("quicksave");
  }
  ImGui::MenuItem("Saves...", nullptr, &saves.visible());
  ImGui::Separator();
  if (ImGui::MenuItem("Quit", "Alt+F4")) {
    engine.requestQuit();
  }
}

void MainMenu::drawWorldMenu() {
  if (ImGui::MenuItem("New world...")) {
    askNewWorld = true;
  }
  // A small factory that works, on flat ground where the camera looks: to see what the models with a role do, and to try the chests and machines by hand.
  if (ImGui::MenuItem("Factory demo here")) {
    onFactoryDemo();
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Builds a flat platform with miners, belts, a splitter, mergers, smelters and chests\nwhere the camera looks (what stood there is taken away).");
  }
  ImGui::Separator();
  ImGui::TextDisabled("Seed %u (infinite, generated as you go)", seed);

  // How much of each frame may go to adding what the worker threads made: less is smoother while moving, more loads faster.
  float budget = engine.getStreamingBudget();
  if (ImGui::SliderFloat("Streaming budget", &budget, 0.5f, 10.0f, "%.1f ms/frame")) {
    engine.setStreamingBudget(budget);
  }
  ImGui::TextDisabled("Lower = smoother frames while chunks load, higher = loads faster");
  StreamingStats stats = engine.getStreamer().getStats();
  ImGui::TextDisabled("%zu columns loaded, %zu being generated", stats.loadedColumns, stats.generatingColumns);
}

void MainMenu::drawCameraMenu() {
  if (ImGui::MenuItem("Look at the sun")) {
    lighting.lookAtSun();
  }
  if (ImGui::MenuItem("Look at the moon")) {
    lighting.lookAtMoon();
  }
  ImGui::Separator();
  camera.drawMenu();
}

void MainMenu::drawGraphicsMenu() {
  // The options are in the settings window; here are the way to it, the presets, and what is skipped when drawing.
  ImGui::MenuItem("Settings...", "F10", &settings.visible());
  if (ImGui::BeginMenu("Quality preset")) {
    int const current = settings.currentPreset();
    for (int i = 0; i < SettingsWindow::presetCount(); ++i) {
      if (ImGui::MenuItem(SettingsWindow::presetName(i), nullptr, i == current)) {
        settings.applyPreset(i);
      }
    }
    if (current < 0) {
      ImGui::MenuItem("Custom", nullptr, true, false);
    }
    ImGui::EndMenu();
  }
  ImGui::Separator();

  bool shadows = engine.isShadowsEnabled();
  if (ImGui::Checkbox("Shadows (F5)", &shadows)) {
    engine.setShadowsEnabled(shadows);
  }
  bool pbr = engine.getRenderer().isTerrainPbr();
  if (ImGui::Checkbox("PBR materials", &pbr)) {
    engine.getRenderer().setTerrainPbr(pbr);
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Off: the world's surfaces are flat colors lit by diffuse light alone (a little faster).");
  }
  ImGui::Separator();

  // What is skipped when drawing, because it can't be seen.
  if (ImGui::BeginMenu("Culling")) {
    SettingsWindow::drawCullingControls(engine);
    ImGui::EndMenu();
  }
}

void MainMenu::drawPerformanceMenu() {
  float framesPerSecond = ImGui::GetIO().Framerate;
  ImGui::TextDisabled("%.0f FPS  (%.2f ms)", static_cast<double>(framesPerSecond),
                      framesPerSecond > 0.0f ? static_cast<double>(1000.0f / framesPerSecond) : 0.0);
  ImGui::Separator();

  // The two windows with the detailed numbers (F3 shows or hides both).
  bool performance = engine.isPerformanceWindowShown();
  if (ImGui::Checkbox("Performance window (F3)", &performance)) {
    engine.setPerformanceWindowShown(performance);
  }
  bool threads = engine.isThreadsWindowShown();
  if (ImGui::Checkbox("Threads window (F3)", &threads)) {
    engine.setThreadsWindowShown(threads);
  }
  ImGui::Separator();

  // Writes the numbers in those windows to files, frame by frame, so that they can be read afterwards.
  PerformanceLog const &log = engine.getPerformanceLog();
  bool recording = log.isRecording();
  if (ImGui::MenuItem(recording ? "Stop recording the performance log" : "Record a performance log", "F2")) {
    engine.requestPerformanceLogToggle();
  }
  if (recording) {
    ImGui::TextDisabled("Recording: %llu frames, %.0f s", static_cast<unsigned long long>(log.getFrameCount()),
                        log.getSeconds());
  }
  if (!engine.getPerformanceLogPath().empty()) {
    ImGui::TextDisabled("%s %s", recording ? "Writing" : "Last log:", engine.getPerformanceLogPath().c_str());
  }
}

void MainMenu::drawDebugMenu() {
  // Shows the triangles the GPU is given: how the mesher cut the chunks up (merged quads, one color per chunk).
  Renderer &renderer = engine.getRenderer();
  if (ImGui::BeginMenu("Wireframe (F1)", renderer.isWireframeSupported())) {
    struct Choice {
      WireframeMode mode;
      char const *label;
    };
    for (Choice choice : {Choice{WireframeMode::Off, "Off"}, Choice{WireframeMode::Overlay, "Outlines over the scene"},
                          Choice{WireframeMode::Only, "Outlines only (every triangle drawn)"}}) {
      if (ImGui::MenuItem(choice.label, nullptr, renderer.getWireframeMode() == choice.mode)) {
        renderer.setWireframeMode(choice.mode);
      }
    }
    ImGui::EndMenu();
  }
  if (ImGui::BeginMenu("Chunk borders (F6)")) {
    std::array<char const *, 3> labels = {"Off", "On (hidden by the terrain)", "See-through"};
    for (int mode = 0; mode < 3; ++mode) {
      if (ImGui::MenuItem(labels[static_cast<std::size_t>(mode)], nullptr, engine.getChunkBorderMode() == mode)) {
        engine.setChunkBorderMode(mode);
      }
    }
    ImGui::EndMenu();
  }
  ImGui::Separator();

  bool paused = engine.isPaused();
  if (ImGui::Checkbox("Pause the simulation (F7)", &paused)) {
    engine.setPaused(paused);
  }
  if (ImGui::BeginMenu("Simulation speed (F8)")) {
    for (float speed : {0.5f, 1.0f, 2.0f, 4.0f, 8.0f}) {
      char label[16];
      std::snprintf(label, sizeof(label), "%gx", static_cast<double>(speed));
      if (ImGui::MenuItem(label, nullptr, std::abs(engine.getTimeScale() - speed) < 1e-3f)) {
        engine.setTimeScale(speed);
      }
    }
    ImGui::EndMenu();
  }
}

void MainMenu::drawHelpMenu() {
  ImGui::SeparatorText("Camera");
  ImGui::TextUnformatted("WASD / arrows: move    Shift faster, Ctrl slower");
  ImGui::TextUnformatted("Q / E: turn    R / F: raise / lower, and look up at the sky");
  ImGui::TextUnformatted("Wheel: zoom to the cursor");
  ImGui::TextUnformatted("Middle drag: orbit, and up to look at the sky");
  ImGui::TextUnformatted("Shift + middle drag: grab the ground");
  ImGui::SeparatorText("Building");
  ImGui::TextUnformatted("Left click: break a block    Right click: place one");
  ImGui::TextUnformatted("1 - 9: choose the block to place");
  ImGui::TextUnformatted("[ and ]: how wide a click is    - and =: how deep    Tab: round or square");
  ImGui::TextUnformatted("Build menu > Models: put a model anywhere (right click); , and . turn it (shift: a quarter turn)");
  ImGui::TextUnformatted("Left click on a model: take it away (what a chest or machine held comes with you)");
  ImGui::SeparatorText("Factory");
  ImGui::TextUnformatted("World > Factory demo here: a small working factory on flat ground where the camera looks");
  ImGui::TextUnformatted("Right click on a chest or machine: see what is in it, take items out and put some in");
  ImGui::TextUnformatted("I: what you carry");
  ImGui::TextUnformatted("Build > Free building: off, placing a model costs items from what you carry (and taking it away gives them back)");
  ImGui::SeparatorText("Keys");
  ImGui::TextUnformatted("F9 quick save    F11 quick load");
  ImGui::TextUnformatted("F1 wireframe    F2 performance log    F3 performance windows");
  ImGui::TextUnformatted("F4 skip what is outside the view    F5 shadows    F6 chunk borders");
  ImGui::TextUnformatted("F7 pause    F8 simulation speed");
}

void MainMenu::drawStatus() {
  // The result of the last save or load shows for a few seconds; what is chosen to place and what the cursor points at
  // always does.
  std::string const &saveStatus = engine.getSaveStatus();
  double now = ImGui::GetTime();
  if (saveStatus != shownSaveStatus) {
    shownSaveStatus = saveStatus;
    saveStatusSince = now;
  }
  std::string text = build.getStatus();
  if (!shownSaveStatus.empty() && now - saveStatusSince < STATUS_SECONDS) {
    text = shownSaveStatus + (text.empty() ? "" : "   |   ") + text;
  }
  if (text.empty()) {
    return;
  }
  float width = ImGui::CalcTextSize(text.c_str()).x;
  ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowWidth() - width - 16.0f));
  ImGui::TextUnformatted(text.c_str());
}

void MainMenu::drawNewWorldPopup() {
  // Every change made to this world is lost, so it asks first (like deleting a save).
  if (askNewWorld) {
    ImGui::OpenPopup("New world");
    askNewWorld = false;
  }
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (ImGui::BeginPopupModal("New world", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::TextUnformatted("Start a new world with a random seed?");
    ImGui::TextUnformatted("Everything that isn't saved in this one is lost.");
    ImGui::Spacing();
    if (ImGui::Button("Start")) {
      onNewWorld();
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) {
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
}
