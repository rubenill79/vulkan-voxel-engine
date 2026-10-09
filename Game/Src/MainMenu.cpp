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

namespace {

// How long the result of a save or load stays in the menu bar.
constexpr double STATUS_SECONDS = 6.0;

char const *presentModeLabel(vk::PresentModeKHR mode) {
  switch (mode) {
  case vk::PresentModeKHR::eFifo:
    return "VSync (FIFO)";
  case vk::PresentModeKHR::eMailbox:
    return "Mailbox (newest frame, no tearing)";
  case vk::PresentModeKHR::eImmediate:
    return "Off (immediate, may tear)";
  case vk::PresentModeKHR::eFifoRelaxed:
    return "VSync unless late (FIFO relaxed)";
  default:
    return "Other";
  }
}

char const *shadowCullLabel(vk::CullModeFlagBits mode) {
  return mode == vk::CullModeFlagBits::eFront  ? "Skip faces turned away from the sun"
         : mode == vk::CullModeFlagBits::eBack ? "Skip faces turned toward the sun"
                                               : "Draw every face";
}

} // namespace

MainMenu::MainMenu(Engine &engine, uint32_t const &seed, BuildController &build, CameraController &camera,
                   LightingController &lighting, WeatherController &weather, SaveWindow &saves, std::function<void(int)> onViewDistanceChanged,
                   std::function<void()> onNewWorld, std::function<void()> onFactoryDemo)
    : engine(engine), seed(seed), build(build), camera(camera), lighting(lighting), weather(weather), saves(saves),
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
  // The picture: fullscreen (at the monitor's own resolution), and the resolution of the window or of the fullscreen mode.
  bool fullscreen = engine.isFullscreen();
  if (ImGui::Checkbox("Fullscreen", &fullscreen)) {
    engine.requestDisplay(fullscreen, fullscreen ? engine.getDesktopMode() : DisplayMode{});
  }
  // The world's surfaces as materials: each tile has a roughness, a metalness and a normal map, so the sun shines on them and the sky is mirrored in them (wet ground most).
  bool pbr = engine.getRenderer().isTerrainPbr();
  if (ImGui::Checkbox("PBR materials", &pbr)) {
    engine.getRenderer().setTerrainPbr(pbr);
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Off: the world's surfaces are flat colors lit by diffuse light alone (a little faster).");
  }
  if (ImGui::BeginMenu("Resolution")) {
    DisplayMode current = engine.getDisplayMode();
    ImGui::TextDisabled("Now %d x %d", current.width, current.height);
    ImGui::Separator();
    for (DisplayMode const &mode : engine.getVideoModes()) {
      char label[64];
      if (mode.refreshRate > 0) {
        std::snprintf(label, sizeof(label), "%d x %d  (%d Hz)", mode.width, mode.height, mode.refreshRate);
      } else {
        std::snprintf(label, sizeof(label), "%d x %d", mode.width, mode.height);
      }
      if (ImGui::MenuItem(label, nullptr, mode == current)) {
        engine.requestDisplay(fullscreen, mode);
      }
    }
    ImGui::EndMenu();
  }

  // How finished frames reach the screen: it decides how long the GPU and the CPU wait for the display.
  Renderer &renderer = engine.getRenderer();
  if (ImGui::BeginMenu("VSync")) {
    std::vector<vk::PresentModeKHR> const modes = renderer.getSupportedPresentModes();
    for (vk::PresentModeKHR mode : modes) {
      if (ImGui::MenuItem(presentModeLabel(mode), nullptr, mode == renderer.getPresentMode())) {
        renderer.setPresentMode(mode);
      }
    }
    ImGui::Separator();
    ImGui::TextDisabled("Off shows the real speed: no waiting for the display.");
    ImGui::EndMenu();
  }
  drawAntiAliasingMenu();
  ImGui::Separator();

  bool shadows = engine.isShadowsEnabled();
  if (ImGui::Checkbox("Shadows (F5)", &shadows)) {
    engine.setShadowsEnabled(shadows);
  }
  // The sun only casts shadows this far from what the camera looks at: closer means sharper shadows and much less GPU work
  // when a lot of world is loaded.
  float shadowDistance = engine.getShadowDistance();
  if (ImGui::SliderFloat("Shadow distance", &shadowDistance, 0.0f, 2048.0f,
                         shadowDistance > 0.0f ? "%.0f blocks" : "unlimited")) {
    engine.setShadowDistance(shadowDistance);
  }
  // The shadow pass draws every chunk that could cast a shadow; skipping the faces turned away from the sun halves its
  // triangles without changing the shadow. If the shadows look wrong with one mode, try another.
  if (ImGui::BeginMenu("Shadow pass culling")) {
    for (vk::CullModeFlagBits mode :
         {vk::CullModeFlagBits::eFront, vk::CullModeFlagBits::eBack, vk::CullModeFlagBits::eNone}) {
      if (ImGui::MenuItem(shadowCullLabel(mode), nullptr, mode == renderer.getShadowCullMode())) {
        renderer.setShadowCullMode(mode);
      }
    }
    ImGui::EndMenu();
  }
  ImGui::Separator();

  // How far around the camera the world is loaded and drawn; it also decides how far the camera can zoom out and see.
  ChunkStreamer &streamer = engine.getStreamer();
  int radius = streamer.getViewRadius();
  if (ImGui::SliderInt("View distance", &radius, 4, ChunkStreamer::MAX_VIEW_RADIUS, "%d chunks")) {
    onViewDistanceChanged(radius);
  }
  ImGui::TextDisabled("= %d blocks in every direction", radius * CHUNK_SIZE);

  // The coarse tiles that cover the land beyond the chunks, out to about 4 km.
  FarTerrain &farTerrain = engine.getFarTerrain();
  bool farEnabled = farTerrain.isEnabled();
  if (ImGui::Checkbox("Far terrain (beyond the chunks)", &farEnabled)) {
    farTerrain.setEnabled(farEnabled);
  }
  if (farEnabled) {
    // The chunks dissolve into the far terrain under them at the edge of the loaded world, instead of ending in a line.
    bool blend = engine.isChunkFadeEnabled();
    if (ImGui::Checkbox("Blend the chunks into it at their edge", &blend)) {
      engine.setChunkFadeEnabled(blend);
    }
    if (blend) {
      float width = engine.getChunkFadeWidth();
      if (ImGui::SliderFloat("Blend width", &width, 0.0f, 256.0f, width > 0.0f ? "%.0f blocks" : "automatic")) {
        engine.setChunkFadeWidth(width);
      }
    }
  }
  // The plants (grass, ferns, flowers) are many and small: past this distance they are left out.
  float plantDistance = engine.getWorld().getPlantDistance();
  if (ImGui::SliderFloat("Plants drawn out to", &plantDistance, 0.0f, 1024.0f, plantDistance > 0.0f ? "%.0f blocks" : "none")) {
    engine.getWorld().setPlantDistance(plantDistance);
  }
  ImGui::Separator();

  // What is skipped when drawing, because it can't be seen.
  if (ImGui::BeginMenu("Culling")) {
    bool frustum = engine.isCullingEnabled();
    if (ImGui::Checkbox("Skip what is outside the view (F4)", &frustum)) {
      engine.setCullingEnabled(frustum);
    }
    World &world = engine.getWorld();
    // Chunks nothing can be seen into from the camera (closed-off caves, the rock under a hill) are not drawn.
    bool caveCulling = world.isCaveCullingEnabled();
    if (ImGui::Checkbox("Skip chunks that can't be seen (caves)", &caveCulling)) {
      world.setCaveCulling(caveCulling);
    }
    // Chunks that a recent frame showed hidden behind nearer ground are not drawn either (a chunk that comes out from
    // behind something can take a few frames to appear).
    bool occlusionCulling = world.isOcclusionCullingEnabled();
    if (ImGui::Checkbox("Skip chunks hidden behind the ground", &occlusionCulling)) {
      world.setOcclusionCulling(occlusionCulling);
    }
    // The far terrain is drawn under the chunks too (it is what shows where chunks aren't ready yet): where the chunks are all there, none of it
    // can be seen, so it is not drawn. (A chunk that is left out for a moment shows the sky there, not the far terrain.)
    FarTerrain &farUnderChunks = engine.getFarTerrain();
    bool skipCovered = farUnderChunks.isSkippingCovered();
    if (ImGui::Checkbox("Skip the far terrain under the chunks", &skipCovered)) {
      farUnderChunks.setSkipCovered(skipCovered);
    }
    // The same for the sun's shadow map: what the sun sees behind nearer ground changes no shadow.
    bool shadowOcclusionCulling = world.isShadowOcclusionCullingEnabled();
    if (ImGui::Checkbox("Leave chunks hidden from the sun out of the shadows", &shadowOcclusionCulling)) {
      world.setShadowOcclusionCulling(shadowOcclusionCulling);
    }
    // The faces of a chunk that look away from the camera (or the sun, or a reflection) are culled after the vertex shader anyway:
    // not sending them saves the GPU about half its triangles, and changes nothing on the screen.
    // The sun's shadow map is fitted around a bigger area than what is seen: what lies outside the outline of what is seen (along
    // the sun's rays) shadows nothing that is seen, so it is left out of the map.
    bool shadowOutline = world.isShadowOutlineCullingEnabled();
    if (ImGui::Checkbox("Leave out what can't shadow anything seen", &shadowOutline)) {
      world.setShadowOutlineCulling(shadowOutline);
    }
    // Drawing the nearest chunks first lets the depth test stop what is behind them before it is shaded: same picture, less
    // shading.
    bool nearestFirst = world.isNearestFirstEnabled();
    if (ImGui::Checkbox("Draw the nearest chunks first", &nearestFirst)) {
      world.setNearestFirst(nearestFirst);
    }
    bool directionCulling = world.isDirectionCullingEnabled();
    if (ImGui::Checkbox("Leave out the faces that look away", &directionCulling)) {
      world.setDirectionCulling(directionCulling);
    }
    if (directionCulling) {
      // Each stretch of a chunk's faces that is drawn is a draw command; a small group between two that are drawn is drawn too.
      int gap = static_cast<int>(world.getDirectionRunGap());
      if (ImGui::SliderInt("Join runs across gaps under", &gap, 0, 4096, "%d indices")) {
        world.setDirectionRunGap(static_cast<uint32_t>(gap));
      }
    }
    ImGui::EndMenu();
  }
}

void MainMenu::drawAntiAliasingMenu() {
  // The samples per pixel are built into the pipelines and the images the scene is drawn into, so a change is kept with
  // the settings and takes effect the next time the game starts.
  Device const &device = engine.getDevice();
  std::vector<uint32_t> const supported = device.getSupportedSampleCounts();
  uint32_t const inUse = static_cast<uint32_t>(device.getMsaaSamples());
  if (supported.empty()) {
    ImGui::TextDisabled("Anti-aliasing %ux", inUse);
    return;
  }
  if (!ImGui::BeginMenu("Anti-aliasing")) {
    return;
  }
  uint32_t const requested = engine.getRequestedMsaaSamples();
  ImGui::TextDisabled("Now %ux", inUse);
  ImGui::Separator();
  if (ImGui::MenuItem("Most the GPU has", nullptr, requested == 0)) {
    engine.setRequestedMsaaSamples(0);
  }
  for (uint32_t samples : supported) {
    char label[16];
    std::snprintf(label, sizeof(label), "%ux", samples);
    if (ImGui::MenuItem(label, nullptr, requested == samples)) {
      engine.setRequestedMsaaSamples(samples);
    }
  }
  // What the next start will use (the most the GPU has that is within what was asked for: see Device), if it is not what
  // is in use now.
  uint32_t next = supported.front();
  for (uint32_t samples : supported) {
    if (requested == 0 || samples <= std::max(requested, 2u)) {
      next = samples;
    }
  }
  if (next != inUse) {
    ImGui::Separator();
    ImGui::TextDisabled("%ux from the next start of the game", next);
  }
  ImGui::EndMenu();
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
