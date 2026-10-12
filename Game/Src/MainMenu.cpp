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
#include "Engine/Localization.hpp"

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
    if (ImGui::BeginMenu(tr("File"))) {
      drawFileMenu();
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("World"))) {
      drawWorldMenu();
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Build"))) {
      build.drawMenu();
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Camera"))) {
      drawCameraMenu();
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Environment"))) {
      lighting.drawMenu();
      if (ImGui::BeginMenu(tr("Weather"))) {
        weather.drawMenu();
        ImGui::EndMenu();
      }
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Graphics"))) {
      drawGraphicsMenu();
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Performance"))) {
      drawPerformanceMenu();
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Debug"))) {
      drawDebugMenu();
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Help"))) {
      drawHelpMenu();
      ImGui::EndMenu();
    }
    drawStatus();
    ImGui::EndMainMenuBar();
  }
  drawNewWorldPopup();
}

void MainMenu::drawFileMenu() {
  if (ImGui::MenuItem(tr("Save"), "F9")) {
    engine.requestSave("quicksave");
  }
  if (ImGui::MenuItem(tr("Load"), "F11")) {
    engine.requestLoad("quicksave");
  }
  ImGui::MenuItem(tr("Saves..."), nullptr, &saves.visible());
  ImGui::Separator();
  if (ImGui::MenuItem(tr("Quit"), "Alt+F4")) {
    engine.requestQuit();
  }
}

void MainMenu::drawWorldMenu() {
  if (ImGui::MenuItem(tr("New world..."))) {
    askNewWorld = true;
  }
  // A small factory that works, on flat ground where the camera looks: to see what the models with a role do, and to try the chests and machines by hand.
  if (ImGui::MenuItem(tr("Factory demo here"))) {
    onFactoryDemo();
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("%s", tr("Builds a flat platform with miners, belts, a splitter, mergers, smelters and chests\nwhere the camera looks (what stood there is taken away)."));
  }
  ImGui::Separator();
  ImGui::TextDisabled(tr("Seed %u (infinite, generated as you go)"), seed);

  // How much of each frame may go to adding what the worker threads made: less is smoother while moving, more loads faster.
  float budget = engine.getStreamingBudget();
  if (ImGui::SliderFloat(tr("Streaming budget"), &budget, 0.5f, 10.0f, tr("%.1f ms/frame"))) {
    engine.setStreamingBudget(budget);
  }
  ImGui::TextDisabled("%s", tr("Lower = smoother frames while chunks load, higher = loads faster"));
  StreamingStats stats = engine.getStreamer().getStats();
  ImGui::TextDisabled(tr("%zu columns loaded, %zu being generated"), stats.loadedColumns, stats.generatingColumns);
}

void MainMenu::drawCameraMenu() {
  if (ImGui::MenuItem(tr("Look at the sun"))) {
    lighting.lookAtSun();
  }
  if (ImGui::MenuItem(tr("Look at the moon"))) {
    lighting.lookAtMoon();
  }
  ImGui::Separator();
  camera.drawMenu();
}

void MainMenu::drawGraphicsMenu() {
  // The options are in the settings window; here are the way to it, the presets, and what is skipped when drawing.
  ImGui::MenuItem(tr("Settings..."), "F10", &settings.visible());
  if (ImGui::BeginMenu(tr("Quality preset"))) {
    int const current = settings.currentPreset();
    for (int i = 0; i < SettingsWindow::presetCount(); ++i) {
      if (ImGui::MenuItem(tr(SettingsWindow::presetName(i)), nullptr, i == current)) {
        settings.applyPreset(i);
      }
    }
    if (current < 0) {
      ImGui::MenuItem(tr("Custom"), nullptr, true, false);
    }
    ImGui::EndMenu();
  }
  ImGui::Separator();

  bool shadows = engine.isShadowsEnabled();
  if (ImGui::Checkbox(tr("Shadows (F5)"), &shadows)) {
    engine.setShadowsEnabled(shadows);
  }
  bool pbr = engine.getRenderer().isTerrainPbr();
  if (ImGui::Checkbox(tr("PBR materials"), &pbr)) {
    engine.getRenderer().setTerrainPbr(pbr);
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("%s", tr("Off: the world's surfaces are flat colors lit by diffuse light alone (a little faster)."));
  }
  ImGui::Separator();

  // What is skipped when drawing, because it can't be seen.
  if (ImGui::BeginMenu(tr("Culling"))) {
    SettingsWindow::drawCullingControls(engine);
    ImGui::EndMenu();
  }
}

void MainMenu::drawPerformanceMenu() {
  float framesPerSecond = ImGui::GetIO().Framerate;
  ImGui::TextDisabled(tr("%.0f FPS  (%.2f ms)"), static_cast<double>(framesPerSecond),
                      framesPerSecond > 0.0f ? static_cast<double>(1000.0f / framesPerSecond) : 0.0);
  ImGui::Separator();

  // The two windows with the detailed numbers (F3 shows or hides both).
  bool performance = engine.isPerformanceWindowShown();
  if (ImGui::Checkbox(tr("Performance window (F3)"), &performance)) {
    engine.setPerformanceWindowShown(performance);
  }
  bool threads = engine.isThreadsWindowShown();
  if (ImGui::Checkbox(tr("Threads window (F3)"), &threads)) {
    engine.setThreadsWindowShown(threads);
  }
  ImGui::Separator();

  // Writes the numbers in those windows to files, frame by frame, so that they can be read afterwards.
  PerformanceLog const &log = engine.getPerformanceLog();
  bool recording = log.isRecording();
  if (ImGui::MenuItem(recording ? tr("Stop recording the performance log") : tr("Record a performance log"), "F2")) {
    engine.requestPerformanceLogToggle();
  }
  if (recording) {
    ImGui::TextDisabled(tr("Recording: %llu frames, %.0f s"), static_cast<unsigned long long>(log.getFrameCount()),
                        log.getSeconds());
  }
  if (!engine.getPerformanceLogPath().empty()) {
    ImGui::TextDisabled("%s %s", recording ? tr("Writing") : tr("Last log:"), engine.getPerformanceLogPath().c_str());
  }
}

void MainMenu::drawDebugMenu() {
  // Shows the triangles the GPU is given: how the mesher cut the chunks up (merged quads, one color per chunk).
  Renderer &renderer = engine.getRenderer();
  if (ImGui::BeginMenu(tr("Wireframe (F1)"), renderer.isWireframeSupported())) {
    struct Choice {
      WireframeMode mode;
      char const *label;
    };
    for (Choice choice : {Choice{WireframeMode::Off, "Off"}, Choice{WireframeMode::Overlay, "Outlines over the scene"},
                          Choice{WireframeMode::Only, "Outlines only (every triangle drawn)"}}) {
      if (ImGui::MenuItem(tr(choice.label), nullptr, renderer.getWireframeMode() == choice.mode)) {
        renderer.setWireframeMode(choice.mode);
      }
    }
    ImGui::EndMenu();
  }
  if (ImGui::BeginMenu(tr("Chunk borders (F6)"))) {
    std::array<char const *, 3> labels = {"Off", "On (hidden by the terrain)", "See-through"};
    for (int mode = 0; mode < 3; ++mode) {
      if (ImGui::MenuItem(tr(labels[static_cast<std::size_t>(mode)]), nullptr, engine.getChunkBorderMode() == mode)) {
        engine.setChunkBorderMode(mode);
      }
    }
    ImGui::EndMenu();
  }
  ImGui::Separator();

  bool paused = engine.isPaused();
  if (ImGui::Checkbox(tr("Pause the simulation (F7)"), &paused)) {
    engine.setPaused(paused);
  }
  if (ImGui::BeginMenu(tr("Simulation speed (F8)"))) {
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
  ImGui::SeparatorText(tr("Camera"));
  ImGui::TextUnformatted(tr("WASD / arrows: move    Shift faster, Ctrl slower"));
  ImGui::TextUnformatted(tr("Q / E: turn    R / F: raise / lower, and look up at the sky"));
  ImGui::TextUnformatted(tr("Wheel: zoom to the cursor"));
  ImGui::TextUnformatted(tr("Middle drag: orbit, and up to look at the sky"));
  ImGui::TextUnformatted(tr("Shift + middle drag: grab the ground"));
  ImGui::SeparatorText(tr("Building"));
  ImGui::TextUnformatted(tr("Left click: break a block    Right click: place one"));
  ImGui::TextUnformatted(tr("1 - 9: choose the block to place"));
  ImGui::TextUnformatted(tr("[ and ]: how wide a click is    - and =: how deep    Tab: round or square"));
  ImGui::TextUnformatted(tr("Build menu > Models: put a model anywhere (right click); , and . turn it (shift: a quarter turn)"));
  ImGui::TextUnformatted(tr("Left click on a model: take it away (what a chest or machine held comes with you)"));
  ImGui::SeparatorText(tr("Factory"));
  ImGui::TextUnformatted(tr("World > Factory demo here: a small working factory on flat ground where the camera looks"));
  ImGui::TextUnformatted(tr("Right click on a chest or machine: see what is in it, take items out and put some in"));
  ImGui::TextUnformatted(tr("I: what you carry"));
  ImGui::TextUnformatted(tr("Build > Free building: off, placing a model costs items from what you carry (and taking it away gives them back)"));
  ImGui::SeparatorText(tr("Keys"));
  ImGui::TextUnformatted(tr("F9 quick save    F11 quick load"));
  ImGui::TextUnformatted(tr("F1 wireframe    F2 performance log    F3 performance windows"));
  ImGui::TextUnformatted(tr("F4 skip what is outside the view    F5 shadows    F6 chunk borders"));
  ImGui::TextUnformatted(tr("F7 pause    F8 simulation speed"));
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
    ImGui::OpenPopup(tr("New world"));
    askNewWorld = false;
  }
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (ImGui::BeginPopupModal(tr("New world"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::TextUnformatted(tr("Start a new world with a random seed?"));
    ImGui::TextUnformatted(tr("Everything that isn't saved in this one is lost."));
    ImGui::Spacing();
    if (ImGui::Button(tr("Start"))) {
      onNewWorld();
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("Cancel"))) {
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
}
