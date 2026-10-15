#include "Engine/Engine.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <shared_mutex>
#include <span>
#include <string>
#include <vector>
#include <glm/glm.hpp>

#include "Engine/FaceDirections.hpp"
#include "Engine/Localization.hpp"
#include "Engine/MeshComponent.hpp"
#include "Engine/SaveFile.hpp"
#include "Engine/ShadowFit.hpp"
#include "Engine/TransformComponent.hpp"

Engine::Engine(EngineConfig const &config)
    : window(config.appName, config.width, config.height, config.windowVisible), context(window, config.appName, config.enableValidation),
      device(context, config.msaaSamples, config.rayTracing, config.gpuOverride.empty() ? config.gpu : config.gpuOverride), renderer(window, context, device, config.shaderDirectory, config.shadowMapSize),
      workers(std::make_unique<ThreadPool>(config.workerThreads > 0 ? config.workerThreads
                                                                    : ThreadPool::recommendedThreadCount())),
      world(renderer.getMeshPool(), *workers), streamer(world, *workers), farTerrain(renderer.getMeshPool(), *workers),
      gui(window, context, device, renderer) {
  setCurrentThreadName("Main");
  renderer.setWorkers(workers.get());
  std::cout << "GPU: " << device.getDeviceName() << ", " << static_cast<uint32_t>(device.getMsaaSamples()) << "x MSAA, "
            << (device.supportsRayTracing() ? "ray queries available" : "no ray queries") << std::endl;
  maxChunkMeshesPerFrame = config.maxChunkMeshesPerFrame;
  setStreamingBudget(config.streamingBudgetMs);
  window.setIcon(config.windowIcons);
  shadowMapSize = config.shadowMapSize;
  requestedMsaaSamples = config.msaaSamples;
  renderer.setInitialMsaaSamples(config.msaaSamples);
  // The language of the text: the system's, until the settings say another.
  Localization::setLanguage(Localization::systemLanguage());
  requestedGpu = config.gpu;
  gpuOverride = config.gpuOverride;
  setShadowDistance(config.shadowDistance);
  farTerrain.setCoverQuery([this](glm::vec2 low, glm::vec2 high) { return world.chunksMeshedOver(low, high); });
  chunkBorderRadius = config.chunkBorderRadius;
  ticksPerSecond = std::max(1u, config.ticksPerSecond);
  saveDirectory = config.saveDirectory;
  logDirectory = config.logDirectory;

  // What the engine itself saves: the world's chunks and the simulation clock.
  // Version 1 held every chunk of a fixed-size world, version 2 only the modified ones (the terrain around them is
  // generated again), and version 3 is the same as 2 but may store chunks compressed with zstd; the layout is
  // the same, and all are read the same way.
  addSaveSection(
      "CHNK", 3, [this](BinaryWriter &out) { world.save(out); },
      [this](BinaryReader &in, uint32_t version) {
        if (version < 1 || version > 3) {
          throw std::runtime_error("the saved world has an unknown format!");
        }
        world.load(in);
      });
  addSaveSection(
      "SIMU", 1, [this](BinaryWriter &out) { out.writeU64(tickCount); },
      [this](BinaryReader &in, uint32_t version) {
        if (version != 1) {
          throw std::runtime_error("the saved clock has an unknown format!");
        }
        tickCount = in.readU64();
        tickAccumulator = 0.0;
      });
  maxTicksPerFrame = std::max(1u, config.maxTicksPerFrame);
  renderer.setOverlay([this](auto commandBuffer) { gui.render(commandBuffer); });
  debugOverlay.setBindings(&input.getBindings());
  // The GPU culls the chunks' opaque meshes and makes their draw commands (see GpuDraws), when it can; GAME_NO_GPU_DRAWS leaves it to the CPU, and
  // GAME_GPU_DRAW_CHECK=1 has both cull and compares them (the CPU draws; mismatches are printed).
  if (std::getenv("GAME_NO_GPU_DRAWS") == nullptr) {
    world.setGpuDraws(&renderer.getGpuDraws());
  } else {
    world.setGpuCulling(false);
  }
  world.setGpuCheck(std::getenv("GAME_GPU_DRAW_CHECK") != nullptr);

  window.setResizeCallback([this](int, int) { renderer.notifyResized(); });
  window.setKeyCallback([this](int key, bool pressed) {
    // Typing into a text field (a save's name, a search) is not for the game: W is a letter then, not a step forward. (Releases always go through, so no
    // key is left stuck down.)
    if (pressed && gui.wantsTextInput()) {
      return;
    }
    input.onKey(key, pressed);
    // The engine's own keys are actions like the game's: whichever keys the player gave them (Settings > Controls). (Not while a key is being chosen for one.)
    if (pressed && !input.isCapturingKey()) {
      for (Action action : input.getBindings().actionsFor(key)) {
        performAction(action);
      }
    }
  });
  // Presses over an ImGui window belong to the GUI, not the game. Releases always go through so no
  // button is left stuck down.
  window.setMouseButtonCallback([this](int button, bool pressed) {
    if (!pressed || !gui.wantsMouse()) {
      input.onMouseButton(button, pressed);
    }
  });
  window.setCursorPosCallback([this](double x, double y) { input.onCursorPos(x, y); });
  window.setScrollCallback([this](double xOffset, double yOffset) {
    if (!gui.wantsMouse()) {
      input.onScroll(xOffset, yOffset);
    }
  });
}

// What the engine itself does for an action (the game's own ones are read by game code from Input).
void Engine::performAction(Action action) {
  switch (action) {
  case Action::PerformanceWindows: {
    // Hides both diagnostic windows if either is shown, and shows both otherwise.
    bool const anyShown = showPerformanceWindow || showThreadsWindow;
    showPerformanceWindow = !anyShown;
    showThreadsWindow = !anyShown;
    break;
  }
  case Action::FrustumCulling:
    cullingEnabled = !cullingEnabled;
    break;
  case Action::Shadows:
    shadowsEnabled = !shadowsEnabled;
    break;
  case Action::ChunkBorders:
    chunkBorderMode = (chunkBorderMode + 1) % 3;
    break;
  case Action::Pause:
    paused = !paused;
    break;
  case Action::QuickSave:
    pendingSave = "quicksave";
    break;
  case Action::QuickLoad:
    pendingLoad = "quicksave";
    break;
  case Action::Wireframe:
    if (renderer.isWireframeSupported()) {
      // Off, outlines over the scene, outlines only, and around again.
      renderer.setWireframeMode(static_cast<WireframeMode>((static_cast<int>(renderer.getWireframeMode()) + 1) % 3));
    }
    break;
  case Action::PerformanceLog:
    logToggleRequested = true; // (by default F2, not F12: on Windows that key belongs to the debugger and breaks into it)
    break;
  case Action::SimulationSpeed: {
    // Cycle through the speeds; from the fastest, back to the slowest.
    constexpr std::array<float, 5> SPEEDS = {0.5f, 1.0f, 2.0f, 4.0f, 8.0f};
    auto next = std::ranges::find_if(SPEEDS, [this](float speed) { return speed > timeScale + 1e-3f; });
    timeScale = next != SPEEDS.end() ? *next : SPEEDS.front();
    break;
  }
  default:
    break;
  }
}

// A game controller plays the game by making what a mouse and a keyboard would (see Gamepad). It is looked for twice a second until one is found; GLFW lists the ones it has
// a mapping for as gamepads, with the buttons and axes of an Xbox controller whatever they are.
void Engine::pollGamepad(float deltaTime) {
  GamepadState raw;
  if (gamepadId >= 0 && !glfwJoystickIsGamepad(gamepadId)) {
    gamepadId = -1;
    gamepadName.clear();
  }
  if (gamepadId < 0) {
    gamepadSearchTimer -= deltaTime;
    if (gamepadSearchTimer <= 0.0f) {
      gamepadSearchTimer = 0.5f;
      for (int id = GLFW_JOYSTICK_1; id <= GLFW_JOYSTICK_LAST; ++id) {
        if (glfwJoystickIsGamepad(id)) {
          gamepadId = id;
          char const *name = glfwGetGamepadName(id);
          gamepadName = name ? name : "Game controller";
          std::cout << "Game controller: " << gamepadName << std::endl;
          break;
        }
      }
    }
  }
  // (A window that is not in front does not play: the controller may be somebody else's, in another program.)
  if (gamepadId >= 0 && window.isFocused()) {
    GLFWgamepadstate state;
    if (glfwGetGamepadState(gamepadId, &state)) {
      raw.connected = true;
      for (size_t i = 0; i < PAD_BUTTON_COUNT; ++i) {
        raw.buttons[i] = state.buttons[i] == GLFW_PRESS;
      }
      raw.leftStick = {state.axes[GLFW_GAMEPAD_AXIS_LEFT_X], -state.axes[GLFW_GAMEPAD_AXIS_LEFT_Y]};
      raw.rightStick = {state.axes[GLFW_GAMEPAD_AXIS_RIGHT_X], -state.axes[GLFW_GAMEPAD_AXIS_RIGHT_Y]};
      // (GLFW gives the triggers from -1, at rest, to 1.)
      raw.leftTrigger = std::clamp(0.5f * (state.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER] + 1.0f), 0.0f, 1.0f);
      raw.rightTrigger = std::clamp(0.5f * (state.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] + 1.0f), 0.0f, 1.0f);
    }
  }

  // With a controller connected the cursor is drawn by the game: a machine whose mouse is gone shows none of its own.
  // (ImGui's backend hides the system's cursor only when it had shown one before, which is not so when the controller is there from the first frame: the window is
  // told here, and the cursor is drawn once.)
  bool const wantSoftwareCursor = gamepadId >= 0 && gamepadSettings.enabled;
  if (wantSoftwareCursor != softwareCursor) {
    softwareCursor = wantSoftwareCursor;
    window.setCursorHidden(softwareCursor);
  }
  gui.setSoftwareCursor(softwareCursor);
  GamepadFrame const frame = gamepad.update(raw, gamepadSettings, deltaTime, input.getCursorPosition(), window.getClientSize());
  input.onGamepad(frame.state);
  if (frame.cursorMoved) {
    // The window's cursor moves (the GUI follows it by its own callbacks, as it would a mouse); the game's copy is brought up to date at once.
    window.setCursorPosition(frame.cursor.x, frame.cursor.y);
    input.onCursorPos(frame.cursor.x, frame.cursor.y);
  }
  for (auto const &[button, pressed] : frame.mouseEvents) {
    // (Presses over a window of the GUI are the GUI's, as for a mouse; the GUI is told too.)
    gui.addMouseButton(button, pressed);
    window.injectMouseButton(button, pressed);
  }
  for (auto const &[key, pressed] : frame.keyEvents) {
    window.injectKey(key, pressed);
  }
  for (auto const &[action, started] : frame.actionEvents) {
    // (As a key would be: not while a text field has the keyboard, and not while a key is being chosen.)
    if (started && gui.wantsTextInput()) {
      continue;
    }
    input.onAction(action, started);
    if (started && !input.isCapturingKey()) {
      performAction(action);
    }
  }
  if (frame.wheel != 0.0f) {
    if (gui.wantsMouse()) {
      gui.addMouseWheel(frame.wheel);
    } else {
      window.injectScroll(frame.wheel);
    }
  }
}

void Engine::refreshSystemReport() {
  using Clock = std::chrono::steady_clock;
  auto now = Clock::now();
  // The present mode changes when the user picks one, so it is always current; the rest a few times a second.
  systemReport.presentMode = renderer.getPresentMode();
  systemReport.shadowCullMode = renderer.getShadowCullMode();
  systemReport.occlusion = &renderer.getOcclusion();
  systemReport.wireframeMode = renderer.getWireframeMode();
  systemReport.wireframeSupported = renderer.isWireframeSupported();
  systemReport.msaaSamples = static_cast<uint32_t>(device.getMsaaSamples());
  systemReport.debuggerAttached = isDebuggerAttached();
  systemReport.streamingBudgetMs = streamingBudgetMs;
  systemReport.logRecording = performanceLog.isRecording();
  systemReport.logFrames = performanceLog.getFrameCount();
  systemReport.logSeconds = performanceLog.getSeconds();
  if (systemReport.sequence != 0 && now - lastSystemReport < std::chrono::milliseconds(250)) {
    return;
  }
  lastSystemReport = now;
  threadMonitor.update();
  ++systemReport.sequence;
  systemReport.sampledAt = now;
  systemReport.pool = workers->sampleStats();
  systemReport.threads = threadMonitor.getThreads();
  systemReport.processCpuPercent = threadMonitor.getProcessCpuPercent();
  systemReport.logicalCores = ThreadMonitor::getLogicalCores();
  systemReport.presentModes = renderer.getSupportedPresentModes();
  systemReport.swapchainImages = renderer.getImageCount();
  systemReport.framesInFlight = renderer.getFramesInFlight();
}

void Engine::togglePerformanceLog() {
  if (performanceLog.isRecording()) {
    performanceLog.stop();
    return;
  }

  // What the summary says about the setup, so that its numbers can be read in context.
  auto [width, height] = window.getSize();
  std::string context = "Build: ";
#ifdef NDEBUG
  context += "Release";
#else
  context += "Debug (much slower than Release; validation layers on)";
#endif
  context += std::format("\nDebugger: {}\n", isDebuggerAttached()
                                             ? "ATTACHED (on Windows this slows every memory allocation a lot: the "
                                               "timings are pessimistic; use Run Without Debugging)"
                                             : "not attached");
  context += std::format("Machine: {} logical cores; {} worker threads (below normal priority)\n",
                         ThreadMonitor::getLogicalCores(), workers->getThreadCount());
  context += std::format("World: view distance {} chunks, streaming budget {:.1f} ms per frame, at most {} meshes "
                         "applied per frame\n",
                         streamer.getViewRadius(), static_cast<double>(streamingBudgetMs), maxChunkMeshesPerFrame);
  context += std::format("Display: {}x{} window, present mode {}, {} swap chain images, {} frames in flight, {}x MSAA\n",
                         width, height, vk::to_string(renderer.getPresentMode()), renderer.getImageCount(),
                         renderer.getFramesInFlight(), static_cast<uint32_t>(device.getMsaaSamples()));
  context += std::format("Shadows: {}, map {}x{}, distance {} blocks, pass culling {}\n", shadowsEnabled ? "on" : "off",
                         shadowMapSize, shadowMapSize, shadowDistance > 0.0f ? std::to_string(static_cast<int>(shadowDistance)) : "unlimited",
                         vk::to_string(renderer.getShadowCullMode()));
  context += std::format("Culling: caves {}, occlusion {}, shadow outline {}, nearest chunks first {}, faces that look away {}{}\n",
                         world.isCaveCullingEnabled() ? "on" : "off", world.isOcclusionCullingEnabled() ? "on" : "off",
                         world.isShadowOutlineCullingEnabled() ? "on" : "off", world.isNearestFirstEnabled() ? "on" : "off",
                         world.isDirectionCullingEnabled() ? "left out" : "drawn",
                         world.isDirectionCullingEnabled()
                             ? std::format(" (runs joined across gaps under {} indices)", world.getDirectionRunGap())
                             : std::string());
  context += std::format("Far terrain: {}, chunks blended into it at their edge: {}\n", farTerrain.isEnabled() ? "on" : "off",
                         !chunkFadeEnabled       ? std::string("off")
                         : chunkFadeWidth > 0.0f ? std::format("over {:.0f} blocks", static_cast<double>(chunkFadeWidth))
                                                 : std::string("automatic"));
  context += std::format("Plants: drawn out to {:.0f} blocks\n", static_cast<double>(world.getPlantDistance()));
  if (performanceLog.start(logDirectory, context)) {
    systemReport.logPath = performanceLog.getPath();
  } else {
    systemReport.logPath = "(could not create the log files in " + logDirectory.string() + ")";
  }
}

Engine::~Engine() {
  renderer.setWorkers(nullptr);
  // The workers' jobs use the world and the streamer, which are destroyed before the pool would be (it was made
  // before them): stop it while they are alive.
  workers.reset();
}

void Engine::run() {
  try {
    runFrames();
  } catch (vk::DeviceLostError const &error) {
    // (The destructors that wait for the device throw it again while this one unwinds, and then only the last of them is told: say what there is to say now.)
    std::cerr << "The device was lost: " << error.what() << std::endl;
    device.reportFault();
    throw;
  }
}

void Engine::runFrames() {
  auto lastFrameTime = std::chrono::steady_clock::now();

  while (!window.shouldClose()) {
    Window::pollEvents();

    auto currentFrameTime = std::chrono::steady_clock::now();
    float deltaTime = std::chrono::duration<float>(currentFrameTime - lastFrameTime).count();
    lastFrameTime = currentFrameTime;
    pollGamepad(deltaTime);

    processPendingRemovals();
    handleSaveRequests();
    handleNewWorldRequest();
    handleDisplayRequest();

    // The simulation runs first, in fixed steps of simulated time.
    auto tickStart = std::chrono::steady_clock::now();
    lastTicksRun = runTicks(deltaTime);
    lastTickMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - tickStart).count();

    auto updateStart = std::chrono::steady_clock::now();
    update(deltaTime);
    float updateMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - updateStart).count();

    // The GUI's time includes rendering and presenting any windows dragged out of the game window, so
    // the overlay shows the previous frame's value, like the renderer's stats.
    using Clock = std::chrono::steady_clock;
    auto millisecondsBetween = [](Clock::time_point from, Clock::time_point to) {
      return std::chrono::duration<float, std::milli>(to - from).count();
    };
    auto guiStart = Clock::now();
    // Windows of the GUI may leave the game's window only when it is a window: in a fullscreen or borderless one they would be behind it, where nothing can click them.
    gui.setViewportsAllowed(window.getMode() == WindowMode::Windowed);
    gui.beginFrame();
    // What the game's controllers asked of the cursor while they updated: the shape, and a note next to it. Over a window of the GUI the GUI's own cursor is the right one.
    if (!gui.wantsMouse()) {
      gui.setCursorShape(cursorShape);
      if (cursorHintsShown) {
        gui.showCursorHint(cursorHint);
      }
    }
    cursorShape = CursorShape::Default;
    cursorHint.clear();
    auto beginDone = Clock::now();
    FrameTimings frameTimings{.frameMs = deltaTime * 1000.0f,
                              .updateMs = updateMs,
                              .meshMs = lastMeshMs,
                              .tickMs = lastTickMs,
                              .buildMs = lastBuildMs,
                              .guiMs = lastGuiMs,
                              .streamMs = lastStreamMs,
                              .guiBeginMs = lastGuiBeginMs,
                              .systemReportMs = lastSystemReportMs,
                              .logMs = lastLogMs,
                              .overlayGuiMs = lastOverlayGuiMs,
                              .gameGuiMs = lastGameGuiMs,
                              .guiEndMs = lastGuiEndMs,
                              .entityItemsMs = lastEntityItemsMs,
                              .shadowFitMs = lastShadowFitMs,
                              .cullMs = lastCullMs};
    bool recording = performanceLog.isRecording();
    bool const overlayShown = showPerformanceWindow || showThreadsWindow;
    threadMonitor.setEnabled(overlayShown || recording);
    if (overlayShown || recording) {
      refreshSystemReport();
    }
    auto overlayStart = Clock::now();
    if (overlayShown) {
      debugOverlay.draw(frameTimings, renderer.getStats(), lastSceneCounts, systemReport, showPerformanceWindow,
                        showThreadsWindow);
    }
    if (logToggleRequested) {
      logToggleRequested = false;
      togglePerformanceLog();
    }
    auto overlayDone = Clock::now();
    performanceLog.recordFrame(frameTimings, renderer.getStats(), lastSceneCounts, systemReport);
    auto gameGuiStart = Clock::now();
    if (guiFunction) {
      guiFunction();
    }
    // (The frame's input lives until the game's GUI has run: its shortcuts, F10 for the settings, read "pressed this frame" there. It was cleared before, so they never saw it.)
    input.endFrame();
    auto guiEndStart = Clock::now();
    gui.endFrame();
    auto guiDone = Clock::now();
    lastGuiBeginMs = millisecondsBetween(guiStart, beginDone);
    lastSystemReportMs = millisecondsBetween(beginDone, overlayStart);
    lastOverlayGuiMs = millisecondsBetween(overlayStart, overlayDone);
    lastLogMs = millisecondsBetween(overlayDone, gameGuiStart);
    lastGameGuiMs = millisecondsBetween(gameGuiStart, guiEndStart);
    lastGuiEndMs = millisecondsBetween(guiEndStart, guiDone);
    lastGuiMs = millisecondsBetween(guiStart, guiDone);

    updateDynamicResolution(deltaTime);
    render();
    // A game in the background is not looked at: it draws few frames (the machine stays cooler and quieter), whatever the limit says.
    int frameLimit = frameLimiter.getLimit();
    if (backgroundThrottle && backgroundThrottleAllowed && !window.isFocused()) {
      frameLimit = frameLimit > 0 ? std::min(frameLimit, BACKGROUND_FRAME_RATE) : BACKGROUND_FRAME_RATE;
    }
    frameLimiter.wait(frameLimit);
  }

  device.waitIdle();
}

void Engine::updateDynamicResolution(float deltaTime) {
  if (!dynamicResolution || !renderer.isRenderScaleSupported()) {
    return;
  }
  // What the GPU worked for in the frames just drawn, without the time it waited for the picture to show: the work is what the scale changes.
  RenderStats const &stats = renderer.getStats();
  if (stats.gpuMs < 0.0f) {
    return;
  }
  float const busy = std::max(0.0f, stats.gpuMs - stats.gpuImageWaitMs);
  dynamicSmoothedMs = dynamicSmoothedMs > 0.0f ? 0.97f * dynamicSmoothedMs + 0.03f * busy : busy;
  dynamicCooldown -= deltaTime;
  if (dynamicCooldown > 0.0f) {
    return;
  }
  float const budget = 1000.0f / static_cast<float>(dynamicTargetFps);
  float const scale = renderer.getRenderScale();
  // The GPU's work goes with the picture's area, which is the scale squared: the scale that would bring the time to a little under the budget.
  float wanted = scale * std::sqrt(0.92f * budget / std::max(dynamicSmoothedMs, 0.1f));
  float const highest = std::max(dynamicMaxScale, dynamicMinScale);
  bool const tooSlow = dynamicSmoothedMs > 1.03f * budget && scale > dynamicMinScale + 1e-3f;
  bool const roomToSpare = dynamicSmoothedMs < 0.78f * budget && scale < highest - 1e-3f;
  bool const aboveLimit = scale > highest + 1e-3f; // (the limit was lowered, or the scale was set by hand above it)
  if (!tooSlow && !roomToSpare && !aboveLimit) {
    return;
  }
  // (Steps of a twentieth, and at most three at a time.)
  wanted = std::clamp(wanted, scale - 0.15f, scale + 0.10f);
  if (aboveLimit) {
    wanted = highest;
  }
  float next = std::round(wanted / 0.05f) * 0.05f;
  next = std::clamp(next, dynamicMinScale, highest);
  if (std::abs(next - scale) < 0.025f) {
    return;
  }
  renderer.setRenderScale(next);
  dynamicSmoothedMs = 0.0f;
  dynamicCooldown = 1.5f;
}

std::optional<Ray> Engine::getCursorRay() const {
  auto [width, height] = window.getSize();
  if (!activeCamera || width <= 0 || height <= 0) {
    return std::nullopt;
  }
  // The cursor is in screen coordinates from the window's top-left corner; normalized device coordinates
  // run from the bottom-left (-1, -1) to the top-right (1, 1).
  glm::dvec2 const &cursor = input.getCursorPosition();
  glm::vec2 ndc(static_cast<float>(2.0 * cursor.x / width - 1.0), static_cast<float>(1.0 - 2.0 * cursor.y / height));
  return activeCamera->getRay(ndc);
}

Entity *Engine::createEntity(std::string const &name) {
  std::unique_lock lock(entitiesMutex);
  entities.push_back(std::make_unique<Entity>(name));
  return entities.back().get();
}

void Engine::destroyEntity(Entity *entity) {
  std::lock_guard lock(pendingRemovalsMutex);
  pendingRemovals.push_back(entity);
}

void Engine::processPendingRemovals() {
  std::vector<Entity *> removals;
  {
    std::lock_guard lock(pendingRemovalsMutex);
    removals.swap(pendingRemovals);
  }
  if (removals.empty()) {
    return;
  }

  std::unique_lock lock(entitiesMutex);
  std::erase_if(entities, [&removals](std::unique_ptr<Entity> const &entity) {
    return std::ranges::find(removals, entity.get()) != removals.end();
  });
}

std::vector<Entity *> Engine::snapshotEntities() const {
  // Take the list under a short shared lock and release it before touching the entities, so
  // background threads that need to create entities are never starved.
  std::shared_lock lock(entitiesMutex);
  std::vector<Entity *> snapshot;
  snapshot.reserve(entities.size());
  for (auto const &entity : entities) {
    snapshot.push_back(entity.get());
  }
  return snapshot;
}

namespace {

// A name that is safe to use as a file name: letters, digits, spaces, dashes and underscores.
std::string sanitizeSaveName(std::string const &name) {
  std::string result;
  for (char c : name) {
    bool allowed = std::isalnum(static_cast<unsigned char>(c)) || c == ' ' || c == '-' || c == '_';
    result += allowed ? c : '_';
  }
  // No leading or trailing spaces, and not too long.
  std::size_t first = result.find_first_not_of(' ');
  std::size_t last = result.find_last_not_of(' ');
  result = first == std::string::npos ? "" : result.substr(first, last - first + 1);
  if (result.size() > 64) {
    result.resize(64);
  }
  return result.empty() ? "save" : result;
}

std::string formatMegabytes(uint64_t bytes) {
  char text[32];
  std::snprintf(text, sizeof(text), "%.2f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
  return text;
}

} // namespace

std::filesystem::path Engine::getSavePath(std::string const &name) const {
  return saveDirectory / (sanitizeSaveName(name) + ".vxs");
}

std::vector<SaveInfo> Engine::listSaves() const {
  std::vector<SaveInfo> saves;
  std::error_code error;
  for (auto const &entry : std::filesystem::directory_iterator(saveDirectory, error)) {
    if (!entry.is_regular_file() || entry.path().extension() != ".vxs") {
      continue;
    }
    SaveInfo info;
    info.name = entry.path().stem().string();
    info.sizeBytes = entry.file_size();
    info.modified = std::chrono::system_clock::to_time_t(
        std::chrono::clock_cast<std::chrono::system_clock>(entry.last_write_time()));
    saves.push_back(std::move(info));
  }
  std::ranges::sort(saves, [](SaveInfo const &a, SaveInfo const &b) { return a.modified > b.modified; });
  return saves;
}

bool Engine::deleteSave(std::string const &name) const {
  std::error_code error;
  return std::filesystem::remove(getSavePath(name), error);
}

void Engine::handleSaveRequests() {
  if (pendingSave) {
    std::string name = sanitizeSaveName(*pendingSave);
    pendingSave.reset();
    try {
      auto start = std::chrono::steady_clock::now();
      SaveWriter writer;
      for (SaveSection const &section : saveSections) {
        BinaryWriter payload;
        section.save(payload);
        writer.addSection(section.tag, section.version, payload.takeBytes());
      }
      std::filesystem::create_directories(saveDirectory);
      std::filesystem::path path = getSavePath(name);
      writer.writeToFile(path);
      float ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
      char text[512];
      std::snprintf(text, sizeof(text), tr("Saved \"%s\" (%s, %d ms)"), name.c_str(), formatMegabytes(std::filesystem::file_size(path)).c_str(), static_cast<int>(ms));
      saveStatus = text;
    } catch (std::exception const &e) {
      saveStatus = std::string(tr("Saving failed: ")) + e.what();
    }
  }

  if (pendingLoad) {
    std::string name = sanitizeSaveName(*pendingLoad);
    pendingLoad.reset();
    try {
      auto start = std::chrono::steady_clock::now();
      SaveReader reader = SaveReader::fromFile(getSavePath(name));
      for (SaveSection const &section : saveSections) {
        if (std::optional<SaveReader::Section> found = reader.findSection(section.tag)) {
          BinaryReader in(found->data);
          section.load(in, found->version);
        }
      }
      float ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
      char text[512];
      std::snprintf(text, sizeof(text), tr("Loaded \"%s\" (%s, %d ms)"), name.c_str(), formatMegabytes(reader.getSize()).c_str(), static_cast<int>(ms));
      saveStatus = text;
    } catch (std::exception const &e) {
      saveStatus = std::string(tr("Loading failed: ")) + e.what();
    }
  }
}

void Engine::handleNewWorldRequest() {
  if (!pendingNewWorld) {
    return;
  }
  std::function<void()> setUp = std::move(pendingNewWorld);
  pendingNewWorld = nullptr;
  world.clear();
  setUp();
}

void Engine::handleDisplayRequest() {
  if (!pendingDisplay) {
    return;
  }
  DisplayRequest request = *pendingDisplay;
  pendingDisplay.reset();
  // The window's resize callback tells the renderer, which makes a swap chain of the new size.
  switch (request.windowMode) {
  case WindowMode::Fullscreen:
    window.enterFullscreen(request.mode);
    break;
  case WindowMode::Borderless:
    window.enterBorderless();
    break;
  case WindowMode::Windowed:
    if (window.isFullscreen()) {
      window.leaveFullscreen(request.mode.width, request.mode.height);
    } else if (window.getMode() == WindowMode::Borderless) {
      window.leaveBorderless(request.mode.width, request.mode.height);
    } else {
      window.setWindowedSize(request.mode.width, request.mode.height);
    }
    break;
  }
}

void Engine::applyStartupSettings(Settings const &in, EngineConfig &config) {
  // A size the window can't sensibly have (an edited file) is ignored.
  int width = in.getInt("display.width", static_cast<int>(config.width));
  int height = in.getInt("display.height", static_cast<int>(config.height));
  if (width >= 320 && width <= 16384 && height >= 240 && height <= 16384) {
    config.width = static_cast<uint32_t>(width);
    config.height = static_cast<uint32_t>(height);
  }
  config.msaaSamples = static_cast<uint32_t>(std::clamp(in.getInt("graphics.msaa", static_cast<int>(config.msaaSamples)), 0, 64));
  // (A name that no GPU has is not an error: the device picks the best one then, see Device::Device().)
  config.gpu = in.getString("graphics.gpu", config.gpu);
}

void Engine::saveSettings(Settings &out) const {
  // The window's size is kept while it is a window, and the fullscreen mode apart from it, so that leaving fullscreen
  // brings back the size the window had.
  DisplayMode const mode = window.getDisplayMode();
  bool const fullscreen = window.isFullscreen();
  WindowMode const windowMode = window.getMode();
  out.setBool("display.fullscreen", fullscreen);
  out.setString("display.windowMode", windowMode == WindowMode::Fullscreen ? "fullscreen" : windowMode == WindowMode::Borderless ? "borderless" : "windowed");
  if (fullscreen && mode.width > 0 && mode.height > 0) { // (a minimized window has no size)
    out.setInt("display.modeWidth", mode.width);
    out.setInt("display.modeHeight", mode.height);
    out.setInt("display.modeRefreshRate", mode.refreshRate);
  }
  // (The size of the window is what it is on the desktop, also while it covers the monitor.)
  auto const [windowWidth, windowHeight] = window.getWindowedSize();
  if (windowWidth > 0 && windowHeight > 0) {
    out.setInt("display.width", windowWidth);
    out.setInt("display.height", windowHeight);
  }
  out.setInt("display.frameLimit", frameLimiter.getLimit());
  out.setBool("display.backgroundThrottle", backgroundThrottle);
  // (What was asked for: the mode only runs on a monitor that is in HDR mode.)
  out.setBool("display.hdr", renderer.isHdrRequested());
  out.setFloat("display.hdrPaperWhite", renderer.getHdrPaperWhite());
  out.setFloat("display.hdrPeak", renderer.getHdrPeak());
  out.setFloat("display.hdrHighlights", renderer.getHdrHighlights());
  out.setInt("graphics.shadowMapSize", static_cast<int>(shadowMapSize));
  out.setFloat("graphics.anisotropy", renderer.getAnisotropy());
  out.setFloat("graphics.renderScale", renderer.getRenderScale());
  {
    // (What was asked for is saved, not what runs: a device without what a mode needs gets another one for now.)
    UpscaleMode const mode = renderer.getRequestedUpscaleMode();
    out.setString("graphics.upscaler", mode == UpscaleMode::Dlss   ? "dlss"
                                       : mode == UpscaleMode::Xess ? "xess"
                                       : mode == UpscaleMode::Fsr3 ? "fsr3"
                                       : mode == UpscaleMode::Taau ? "taau"
                                       : mode == UpscaleMode::Fsr1 ? "fsr1"
                                                                   : "bilinear");
  }
  out.setString("ui.language", Localization::languageCode(Localization::getLanguage()));
  out.setBool("ui.cursorHints", cursorHintsShown);
  input.getBindings().save(out);
  out.setBool("controller.enabled", gamepadSettings.enabled);
  out.setFloat("controller.cursorSpeed", gamepadSettings.cursorSpeed);
  out.setFloat("controller.deadzone", gamepadSettings.deadzone);
  out.setFloat("graphics.upscaleSharpness", renderer.getUpscaleSharpness());
  out.setInt("graphics.dlssPreset", renderer.getDlssPreset());
  out.setBool("graphics.dynamicResolution", dynamicResolution);
  out.setInt("graphics.dynamicTargetFps", dynamicTargetFps);
  out.setFloat("graphics.dynamicMinScale", dynamicMinScale);
  out.setFloat("graphics.dynamicMaxScale", dynamicMaxScale);
  out.setString("display.presentMode", vk::to_string(renderer.getPresentMode()));

  out.setInt("graphics.msaa", static_cast<int>(requestedMsaaSamples));
  out.setString("graphics.gpu", requestedGpu);
  out.setBool("graphics.shadows", shadowsEnabled);
  out.setBool("graphics.pbr", renderer.isTerrainPbr());
  RayTracingOptions const &rays = renderer.getRayTracing();
  out.setBool("rt.shadows", rays.shadows);
  out.setFloat("rt.sunSize", rays.sunSize);
  out.setInt("rt.shadowRays", rays.shadowRays);
  out.setFloat("rt.distance", rays.distance);
  out.setBool("rt.lightShadows", rays.lightShadows);
  out.setBool("rt.reflections", rays.reflections);
  out.setFloat("rt.reflectionDistance", rays.reflectionDistance);
  out.setFloat("rt.buildBudgetMs", rays.buildBudgetMs);
  out.setInt("rt.memoryMegabytes", rays.memoryMegabytes);
  out.setFloat("graphics.shadowDistance", shadowDistance);
  vk::CullModeFlagBits const shadowCull = renderer.getShadowCullMode();
  out.setString("graphics.shadowPassCulling", shadowCull == vk::CullModeFlagBits::eFront  ? "front"
                                              : shadowCull == vk::CullModeFlagBits::eBack ? "back"
                                                                                          : "none");
  out.setBool("graphics.farTerrain", farTerrain.isEnabled());
  out.setBool("graphics.chunkFade", chunkFadeEnabled);
  out.setFloat("graphics.chunkFadeWidth", chunkFadeWidth);
  out.setFloat("graphics.plantDistance", world.getPlantDistance());
  out.setFloat("graphics.plantSway", renderer.getPlantSway());
  out.setFloat("graphics.lampGlow", renderer.getLampGlow());
  out.setFloat("graphics.particles", renderer.getParticles());
  out.setBool("culling.caves", world.isCaveCullingEnabled());
  out.setBool("culling.occlusion", world.isOcclusionCullingEnabled());
  out.setBool("culling.gpu", world.isGpuCullingEnabled());
  out.setBool("culling.mirrorArea", mirrorCropping);
  out.setBool("culling.farTerrainUnderChunks", farTerrain.isSkippingCovered());
  out.setBool("culling.shadowOcclusion", world.isShadowOcclusionCullingEnabled());
  out.setBool("culling.directions", world.isDirectionCullingEnabled());
  out.setBool("culling.nearestFirst", world.isNearestFirstEnabled());
  out.setBool("culling.shadowOutline", world.isShadowOutlineCullingEnabled());
  out.setInt("culling.directionRunGap", static_cast<int>(world.getDirectionRunGap()));
  out.setBool("culling.frustum", cullingEnabled);
  out.setBool("ui.performanceWindow", showPerformanceWindow);
  out.setBool("ui.threadsWindow", showThreadsWindow);
  out.setFloat("world.streamingBudget", streamingBudgetMs);
}

void Engine::loadSettings(Settings const &in) {
  shadowsEnabled = in.getBool("graphics.shadows", shadowsEnabled);
  renderer.setTerrainPbr(in.getBool("graphics.pbr", renderer.isTerrainPbr()));
  {
    RayTracingOptions rays = renderer.getRayTracing();
    rays.shadows = in.getBool("rt.shadows", rays.shadows);
    rays.sunSize = in.getFloat("rt.sunSize", rays.sunSize);
    rays.shadowRays = in.getInt("rt.shadowRays", rays.shadowRays);
    rays.distance = in.getFloat("rt.distance", rays.distance);
    rays.lightShadows = in.getBool("rt.lightShadows", rays.lightShadows);
    rays.reflections = in.getBool("rt.reflections", rays.reflections);
    rays.reflectionDistance = in.getFloat("rt.reflectionDistance", rays.reflectionDistance);
    rays.buildBudgetMs = in.getFloat("rt.buildBudgetMs", rays.buildBudgetMs);
    rays.memoryMegabytes = in.getInt("rt.memoryMegabytes", rays.memoryMegabytes);
    renderer.setRayTracing(rays);
  }
  setShadowDistance(std::min(in.getFloat("graphics.shadowDistance", shadowDistance), 8192.0f));
  std::string const shadowCull = in.getString("graphics.shadowPassCulling", "");
  if (shadowCull == "front") {
    renderer.setShadowCullMode(vk::CullModeFlagBits::eFront);
  } else if (shadowCull == "back") {
    renderer.setShadowCullMode(vk::CullModeFlagBits::eBack);
  } else if (shadowCull == "none") {
    renderer.setShadowCullMode(vk::CullModeFlagBits::eNone);
  }
  farTerrain.setEnabled(in.getBool("graphics.farTerrain", farTerrain.isEnabled()));
  chunkFadeEnabled = in.getBool("graphics.chunkFade", chunkFadeEnabled);
  chunkFadeWidth = std::clamp(in.getFloat("graphics.chunkFadeWidth", chunkFadeWidth), 0.0f, 1024.0f);
  world.setPlantDistance(std::clamp(in.getFloat("graphics.plantDistance", world.getPlantDistance()), 0.0f, 2048.0f));
  renderer.setPlantSway(std::clamp(in.getFloat("graphics.plantSway", renderer.getPlantSway()), 0.0f, 1.0f));
  renderer.setLampGlow(std::clamp(in.getFloat("graphics.lampGlow", renderer.getLampGlow()), 0.0f, 1.0f));
  renderer.setParticles(std::clamp(in.getFloat("graphics.particles", renderer.getParticles()), 0.0f, 1.0f));
  world.setCaveCulling(in.getBool("culling.caves", world.isCaveCullingEnabled()));
  world.setOcclusionCulling(in.getBool("culling.occlusion", world.isOcclusionCullingEnabled()));
  world.setGpuCulling(in.getBool("culling.gpu", world.isGpuCullingEnabled()));
  mirrorCropping = in.getBool("culling.mirrorArea", mirrorCropping);
  farTerrain.setSkipCovered(in.getBool("culling.farTerrainUnderChunks", farTerrain.isSkippingCovered()));
  world.setShadowOcclusionCulling(in.getBool("culling.shadowOcclusion", world.isShadowOcclusionCullingEnabled()));
  world.setDirectionCulling(in.getBool("culling.directions", world.isDirectionCullingEnabled()));
  world.setNearestFirst(in.getBool("culling.nearestFirst", world.isNearestFirstEnabled()));
  world.setShadowOutlineCulling(in.getBool("culling.shadowOutline", world.isShadowOutlineCullingEnabled()));
  world.setDirectionRunGap(static_cast<uint32_t>(
      std::clamp(in.getInt("culling.directionRunGap", static_cast<int>(world.getDirectionRunGap())), 0, 100000)));
  cullingEnabled = in.getBool("culling.frustum", cullingEnabled);
  showPerformanceWindow = in.getBool("ui.performanceWindow", showPerformanceWindow);
  showThreadsWindow = in.getBool("ui.threadsWindow", showThreadsWindow);
  setStreamingBudget(in.getFloat("world.streamingBudget", streamingBudgetMs));

  // The present mode only if this display offers it.
  std::string const presentMode = in.getString("display.presentMode", "");
  for (vk::PresentModeKHR supported : renderer.getSupportedPresentModes()) {
    if (vk::to_string(supported) == presentMode) {
      if (supported != renderer.getPresentMode()) {
        renderer.setPresentMode(supported);
      }
      break;
    }
  }

  frameLimiter.setLimit(std::clamp(in.getInt("display.frameLimit", frameLimiter.getLimit()), 0, 1000));
  backgroundThrottle = in.getBool("display.backgroundThrottle", backgroundThrottle);
  renderer.setHdrRequested(in.getBool("display.hdr", renderer.isHdrRequested()));
  renderer.setHdrPaperWhite(in.getFloat("display.hdrPaperWhite", renderer.getHdrPaperWhite()));
  renderer.setHdrPeak(in.getFloat("display.hdrPeak", renderer.getHdrPeak()));
  renderer.setHdrHighlights(in.getFloat("display.hdrHighlights", renderer.getHdrHighlights()));
  setShadowMapSize(static_cast<uint32_t>(std::clamp(in.getInt("graphics.shadowMapSize", static_cast<int>(shadowMapSize)), 512, 8192)));
  setAnisotropy(std::clamp(in.getFloat("graphics.anisotropy", renderer.getAnisotropy()), 1.0f, 16.0f));
  setRenderScale(std::clamp(in.getFloat("graphics.renderScale", renderer.getRenderScale()), 0.25f, 1.0f));
  {
    std::string const upscaler = in.getString("graphics.upscaler", "bilinear");
    setUpscaleMode(upscaler == "dlss"   ? UpscaleMode::Dlss
                   : upscaler == "xess" ? UpscaleMode::Xess
                   : upscaler == "fsr3" ? UpscaleMode::Fsr3
                   : upscaler == "taau" ? UpscaleMode::Taau
                   : upscaler == "fsr1" ? UpscaleMode::Fsr1
                                        : UpscaleMode::Bilinear);
  }
  Localization::setLanguage(Localization::languageFromCode(in.getString("ui.language", ""), Localization::systemLanguage()));
  cursorHintsShown = in.getBool("ui.cursorHints", cursorHintsShown);
  input.getBindings().load(in);
  gamepadSettings.enabled = in.getBool("controller.enabled", gamepadSettings.enabled);
  gamepadSettings.cursorSpeed = std::clamp(in.getFloat("controller.cursorSpeed", gamepadSettings.cursorSpeed), 100.0f, 3000.0f);
  gamepadSettings.deadzone = std::clamp(in.getFloat("controller.deadzone", gamepadSettings.deadzone), 0.05f, 0.6f);
  setUpscaleSharpness(in.getFloat("graphics.upscaleSharpness", renderer.getUpscaleSharpness()));
  renderer.setDlssPreset(std::clamp(in.getInt("graphics.dlssPreset", renderer.getDlssPreset()), 0, 15));
  setDynamicTargetFps(in.getInt("graphics.dynamicTargetFps", dynamicTargetFps));
  setDynamicMinScale(in.getFloat("graphics.dynamicMinScale", dynamicMinScale));
  setDynamicMaxScale(in.getFloat("graphics.dynamicMaxScale", dynamicMaxScale));
  setDynamicResolution(in.getBool("graphics.dynamicResolution", dynamicResolution));

  // How the window sits (an older file has only whether it is fullscreen).
  std::string const savedMode = in.getString("display.windowMode", in.getBool("display.fullscreen", false) ? "fullscreen" : "windowed");
  if (savedMode == "borderless") {
    requestWindowMode(WindowMode::Borderless, DisplayMode{});
  }
  // Fullscreen at the saved resolution if the monitor still has it, else at its own. (The window's size was already used
  // to create it, see applyStartupSettings().)
  if (savedMode == "fullscreen") {
    DisplayMode mode{in.getInt("display.modeWidth", 0), in.getInt("display.modeHeight", 0),
                     in.getInt("display.modeRefreshRate", 0)};
    std::vector<DisplayMode> const modes = window.getVideoModes();
    DisplayMode const *found = nullptr;
    for (DisplayMode const &candidate : modes) {
      if (candidate == mode && (found == nullptr || candidate.refreshRate == mode.refreshRate)) {
        found = &candidate;
      }
    }
    requestDisplay(true, found != nullptr ? *found : window.getDesktopMode());
  }
}

uint32_t Engine::runTicks(float deltaTime) {
  if (paused) {
    return 0;
  }
  // A very long frame (a breakpoint, dragging the window) shouldn't make the simulation try to catch up on all
  // of it.
  constexpr double LONGEST_FRAME = 0.25;
  tickAccumulator += std::min(static_cast<double>(deltaTime), LONGEST_FRAME) * static_cast<double>(timeScale);

  double interval = 1.0 / static_cast<double>(ticksPerSecond);
  uint32_t ticks = 0;
  while (tickAccumulator >= interval && ticks < maxTicksPerFrame) {
    fixedUpdate(static_cast<float>(interval));
    tickAccumulator -= interval;
    ++tickCount;
    ++ticks;
  }
  if (tickAccumulator >= interval) {
    // Too slow to keep up: forget the backlog instead of falling ever further behind.
    tickAccumulator = std::fmod(tickAccumulator, interval);
  }
  tickAlpha = static_cast<float>(tickAccumulator / interval);
  return ticks;
}

void Engine::fixedUpdate(float fixedDeltaTime) {
  for (TickFunction const &system : tickSystems) {
    system(tickCount, fixedDeltaTime);
  }
  for (Entity *entity : snapshotEntities()) {
    entity->fixedUpdate(fixedDeltaTime);
  }
}

void Engine::update(float deltaTime) {
  for (Entity *entity : snapshotEntities()) {
    entity->update(deltaTime);
  }

  // Load and unload the chunks around where the camera looks, then mesh what arrived. Both only get a slice of the
  // frame (see setStreamingBudget()): the generating and meshing are on the workers, this is adding their results.
  using Clock = std::chrono::steady_clock;
  auto millisecondsSince = [](Clock::time_point since) {
    return std::chrono::duration<float, std::milli>(Clock::now() - since).count();
  };
  auto streamStart = Clock::now();
  if (activeCamera) {
    streamer.update(activeCamera->getTarget(), 0.3f * streamingBudgetMs);
    // The far terrain covers the ground under the chunks too (the chunks are drawn over it), so that wherever chunks
    // haven't been generated or meshed yet (the start, a loaded save, moving fast, a long view distance) there is
    // low-poly terrain to see instead of the sky.
    farTerrain.setInnerRadius(0.0f);
    farTerrain.update(activeCamera->getTarget(), 0.2f * streamingBudgetMs);
  }
  lastStreamMs = millisecondsSince(streamStart);

  auto meshStart = Clock::now();
  world.update(maxChunkMeshesPerFrame, streamingBudgetMs);
  lastMeshMs = millisecondsSince(meshStart);
}

namespace {

// The twelve edges of a box.
void addWireBox(Renderer &renderer, glm::vec3 const &min, glm::vec3 const &max, glm::vec3 const &color) {
  auto corner = [&](int i) {
    return glm::vec3(i & 1 ? max.x : min.x, i & 2 ? max.y : min.y, i & 4 ? max.z : min.z);
  };
  // Two corners are joined by an edge if they differ in exactly one of the three bits.
  for (int i = 0; i < 8; ++i) {
    for (int bit = 1; bit < 8; bit <<= 1) {
      if (!(i & bit)) {
        renderer.addDebugLine(corner(i), corner(i | bit), color);
      }
    }
  }
}

} // namespace

void Engine::addChunkBorders() {
  auto bounds = world.getBounds();
  if (!bounds || !activeCamera) {
    return;
  }

  // Colors are linear RGB. The chunks in the column under the camera's focus are yellow (as the chunk you
  // stand in is in Minecraft's), chunks waiting to be re-meshed are orange, the rest blue.
  constexpr glm::vec3 FOCUS_COLOR{1.0f, 0.85f, 0.1f};
  constexpr glm::vec3 PENDING_COLOR{1.0f, 0.3f, 0.02f};
  constexpr glm::vec3 OTHER_COLOR{0.03f, 0.2f, 1.0f};

  glm::ivec3 focus = chunkCoordOf(glm::ivec3(glm::floor(activeCamera->getTarget())));
  glm::ivec3 lowest = glm::ivec3(bounds->first) / CHUNK_SIZE;
  glm::ivec3 highest = glm::ivec3(bounds->second) / CHUNK_SIZE - 1;
  for (int z = lowest.z; z <= highest.z; ++z) {
    for (int y = focus.y - chunkBorderRadius; y <= focus.y + chunkBorderRadius; ++y) {
      for (int x = focus.x - chunkBorderRadius; x <= focus.x + chunkBorderRadius; ++x) {
        glm::ivec3 coord{x, y, z};
        if (!world.getChunk(coord)) {
          continue;
        }
        glm::vec3 color = world.isPending(coord)              ? PENDING_COLOR
                          : (x == focus.x && y == focus.y) ? FOCUS_COLOR
                                                           : OTHER_COLOR;
        glm::vec3 origin = glm::vec3(coord * CHUNK_SIZE);
        addWireBox(renderer, origin, origin + glm::vec3(CHUNK_SIZE), color);
      }
    }
  }
}

void Engine::render() {
  auto const &extent = renderer.getExtent();
  if (!activeCamera || extent.width == 0 || extent.height == 0) {
    renderer.discardPending(); // (nothing is drawn this frame: the lines and models that were added for it are not kept for the next)
    return;
  }
  activeCamera->setAspectRatio(static_cast<float>(extent.width) / static_cast<float>(extent.height));

  using Clock = std::chrono::steady_clock;
  auto elapsedMs = [](Clock::time_point from, Clock::time_point to) {
    return std::chrono::duration<float, std::milli>(to - from).count();
  };

  auto buildStart = Clock::now();
  // The same vector every frame, so nothing is allocated here once it has grown.
  drawList.clear();
  bool entitiesCast = false;
  for (Entity *entity : snapshotEntities()) {
    if (!entity->isActive()) {
      continue;
    }
    auto *meshComponent = entity->getComponent<MeshComponent>();
    auto *transform = entity->getComponent<TransformComponent>();
    if (!meshComponent || !transform || !meshComponent->getMesh() || !meshComponent->getMaterial()) {
      continue;
    }
    entitiesCast = entitiesCast || meshComponent->getCastsShadow();
    drawList.push_back(DrawItem{transform->getModelMatrix(), meshComponent->getMaterial().get(),
                                meshComponent->getMesh()->getRange(),
                                static_cast<uint8_t>(DRAW_MAIN | (meshComponent->getCastsShadow() ? DRAW_SHADOW : 0))});
  }
  auto entitiesDone = Clock::now();
  lastEntityItemsMs = elapsedMs(buildStart, entitiesDone);

  glm::mat4 view = activeCamera->getViewMatrix();
  glm::mat4 projection = activeCamera->getProjectionMatrix();
  Frustum frustum(projection * view);

  // The reflections of the water. Which heights get one is decided from the water that was in view a frame ago (the
  // culling below is what finds out which water is in view, and it needs the mirrored cameras to cull for them).
  Water const &water = renderer.getWater();
  MirrorCulling mirrors;
  // (The water mirrors the world by rays when they are on: no picture of the world seen from below the water is drawn.)
  if (water.reflections && water.terrain && !renderer.isTracingReflections()) {
    std::array<float, MAX_MIRRORS> heights{};
    for (int i = 0; i < lastMirrorCount; ++i) {
      waterLevels.scale(lastMirrorHeights[static_cast<std::size_t>(i)], 1.25f);
    }
    mirrors.count = chooseMirrorHeights(waterLevels, view, projection, std::clamp(water.planes, 1, MAX_MIRRORS), heights);
    lastMirrorHeights = heights;
    for (int i = 0; i < mirrors.count; ++i) {
      mirrors.views[static_cast<std::size_t>(i)] = makeMirrorView(view, projection, heights[static_cast<std::size_t>(i)]);
    }
    glm::vec3 const target = activeCamera->getTarget();
    mirrors.center = glm::vec2(target.x, target.y);
    mirrors.radius = std::max(water.distance, 0.0f);
  }
  lastMirrorCount = mirrors.count;
  if (mirrors.count > 0 && mirrorCropping) {
    // What reads each reflection's picture is the water that is seen: the part of the picture that it is (turned left to right) is all that is drawn of it, with
    // what a ripple moves the reflection by (a quarter of the picture for a surface that leans one unit; the ripples lean a third of one at most), the blur of the
    // ice and the filtering round it.
    WaterScreen screen(mirrors, projection * view);
    world.addWaterSurfaces(screen, frustum);
    farTerrain.addWaterSurfaces(screen, frustum);
    float const ripples = std::min(water.ripples + 0.1f, 1.0f);
    screen.apply(mirrors, 0.115f * ripples + 12.0f / static_cast<float>(extent.width) + 0.01f,
                 0.115f * ripples + 12.0f / static_cast<float>(extent.height) + 0.01f);
    // (GAME_MIRROR_DEBUG: what was found for each reflection, about once a second, for finding out why a picture is drawn whole.)
    static bool const debug = std::getenv("GAME_MIRROR_DEBUG") != nullptr;
    static uint32_t debugFrame = 0;
    if (debug && ++debugFrame % 120 == 0) {
      for (int i = 0; i < mirrors.count; ++i) {
        bool found = false;
        bool whole = false;
        glm::vec4 const rect = screen.describe(i, found, whole);
        glm::vec4 const area = mirrors.views[static_cast<std::size_t>(i)].area;
        std::cerr << "mirror " << i << " at " << mirrors.views[static_cast<std::size_t>(i)].height << ": " << (found ? "found" : "none") << (whole ? ", reaches behind the camera" : "")
                  << ", screen (" << rect.x << ", " << rect.y << ")-(" << rect.z << ", " << rect.w << "), picture (" << area.x << ", " << area.y << ")-(" << area.z << ", "
                  << area.w << ")" << std::endl;
      }
    }
  }

  // The sun's shadow map is fitted to what the camera sees of the world. There is no shadow while the sun is
  // off or below the horizon, or when shadows are switched off.
  SunShadow shadow;
  std::optional<Frustum> sunFrustum;
  Lighting const &lighting = renderer.getLighting();
  auto bounds = world.getBounds();
  bool sunIsUp = lighting.sunDirection.z > 0.02f && glm::dot(lighting.sunColor, glm::vec3(1.0f)) > 0.001f;
  if (shadowsEnabled && sunIsUp && bounds) {
    // Shadows are only made within the shadow distance of what the camera looks at: the map covers less, so it is
    // sharper, and far fewer chunks have to be drawn into it.
    glm::vec3 low = bounds->first;
    glm::vec3 high = bounds->second;
    // (Traced shadows reach as far as the rays' range: what casts them is the same chunks, but they are put in the acceleration structure, not drawn.)
    float limit = shadowDistance;
    RayTracingOptions const &rays = renderer.getRayTracing();
    if (rays.shadows && renderer.isRayTracingAvailable()) {
      limit = limit > 0.0f ? std::min(limit, rays.distance) : rays.distance;
    }
    if (limit > 0.0f) {
      glm::vec3 target = activeCamera->getTarget();
      glm::vec3 limitedLow = glm::max(low, glm::vec3(target.x - limit, target.y - limit, low.z));
      glm::vec3 limitedHigh = glm::min(high, glm::vec3(target.x + limit, target.y + limit, high.z));
      if (limitedLow.x < limitedHigh.x && limitedLow.y < limitedHigh.y) {
        low = limitedLow;
        high = limitedHigh;
      }
    }
    // What the reflections see is looked up in the map too: their views are told to the fit for the outline of what is seen.
    std::array<glm::mat4, MAX_MIRRORS> mirrorViews;
    for (int i = 0; i < mirrors.count; ++i) {
      mirrorViews[static_cast<std::size_t>(i)] = mirrors.views[static_cast<std::size_t>(i)].proj * mirrors.views[static_cast<std::size_t>(i)].view;
    }
    shadow = fitSunShadow(projection * view, lighting.sunDirection, low, high, shadowMapSize,
                          std::span<glm::mat4 const>(mirrorViews.data(), static_cast<std::size_t>(mirrors.count)));
    sunFrustum.emplace(shadow.viewProjection);
  }
  auto shadowFitDone = Clock::now();
  lastShadowFitMs = elapsedMs(entitiesDone, shadowFitDone);

  glm::vec3 eye(glm::inverse(view)[3]);
  // What a recent frame showed hidden is only used if the camera hasn't moved too much since (and widened by how much).
  OcclusionBuffer const &occlusionPicture = renderer.getOcclusion();
  int occlusionMargin = occlusionPicture.motion(view, projection);
  // The same for the sun's shadow map, which is fitted anew every frame.
  OcclusionBuffer const &shadowPicture = renderer.getShadowOcclusion();
  int shadowMargin = sunFrustum ? shadowPicture.sunMotion(shadow.viewProjection) : -1;
  // The chunks at the edge of the loaded world dissolve into the far terrain, which is under them: from a way inside the edge (the chunks
  // are loaded a little beyond the view distance, and what the camera looks at moves in steps) to where they end. It needs the far
  // terrain to dissolve into.
  ChunkFade chunkFade;
  if (chunkFadeEnabled && farTerrain.isEnabled() && world.isStreaming()) {
    float const end = static_cast<float>(streamer.getViewRadius() * CHUNK_SIZE) - 8.0f;
    float const width = chunkFadeWidth > 0.0f ? chunkFadeWidth : std::clamp(0.2f * end, 48.0f, 192.0f);
    glm::vec3 const target = activeCamera->getTarget();
    chunkFade = ChunkFade{.enabled = end > 16.0f, .center = {target.x, target.y}, .start = std::max(end - width, 0.0f), .end = end};
  }
  world.setChunkFade(chunkFade);
  renderer.setChunkFade(chunkFade);
  WaterLevels seenWater;
  // The faces the shadow map's pass draws are the ones that its projection and its culling let through (the rest are culled
  // by the pipeline anyway, so the world leaves them out of what it adds to the pass).
  uint8_t shadowDirections = ALL_FACE_DIRECTIONS;
  if (sunFrustum) {
    vk::CullModeFlagBits const shadowCull = renderer.getShadowCullMode();
    shadowDirections = directionsDrawnAlong(shadow.viewProjection, false,
                                            shadowCull == vk::CullModeFlagBits::eFront || shadowCull == vk::CullModeFlagBits::eFrontAndBack,
                                            shadowCull == vk::CullModeFlagBits::eBack || shadowCull == vk::CullModeFlagBits::eFrontAndBack);
  }
  world.setGpuDrawing(renderer.canDrawOnGpu());
  world.setRayReach(renderer.getRayShadowReach(), renderer.isShadowMapUnused(), renderer.getTracedSetConfig());
  world.setRayKeepAllowed(!entitiesCast);
  rayItems.clear();
  ChunkDrawCounts chunkCounts = world.appendDrawItems(drawList, cullingEnabled ? &frustum : nullptr,
                                                      sunFrustum ? &*sunFrustum : nullptr, eye,
                                                      occlusionMargin >= 0 ? &occlusionPicture : nullptr, occlusionMargin,
                                                      shadowMargin >= 0 ? &shadowPicture : nullptr, shadowMargin,
                                                      mirrors.count > 0 ? &mirrors : nullptr, &seenWater, shadowDirections,
                                                      sunFrustum ? &shadow : nullptr,
                                                      renderer.getTracedSurfaceDistance(), &rayItems);
  {
    // What the GPU culled (it counts as the frame is drawn: these are a frame or two old).
    GpuDrawStats const &gpuStats = renderer.getGpuDrawStats();
    chunkCounts.seen += gpuStats.seenChunks;
    chunkCounts.hidden += gpuStats.hiddenChunks;
    chunkCounts.occluded += gpuStats.occludedChunks;
    chunkCounts.shadowOccluded += gpuStats.shadowOccludedChunks;
    chunkCounts.shadowCasters += gpuStats.shadowCasters;
  }
  // (The rays' structures keep the meshes they hold while they stay the same: see World::isTracedSetKept(). GAME_NO_RT_KEEP gives them every frame, to compare.)
  static bool const giveTracedSetAlways = std::getenv("GAME_NO_RT_KEEP") != nullptr;
  renderer.setTracedSetKept(world.isTracedSetKept() && !giveTracedSetAlways);
  if (world.getEpoch() != farCoverEpoch) {
    farCoverEpoch = world.getEpoch(); // (a world was loaded: what the chunks covered before is not there)
    farTerrain.forgetCover();
  }
  farTerrain.appendDrawItems(drawList, cullingEnabled ? &frustum : nullptr, mirrors.count > 0 ? &mirrors : nullptr,
                             &seenWater, &chunkFade);
  waterLevels = seenWater;
  lastCullMs = elapsedMs(shadowFitDone, Clock::now());
  lastSceneCounts = SceneCounts{.simulation = {.tickCount = tickCount,
                                               .ticksPerSecond = ticksPerSecond,
                                               .ticksThisFrame = lastTicksRun,
                                               .timeScale = timeScale,
                                               .paused = paused},
                                .streaming = streamer.getStats(),
                                .world = world.getStats(),
                                .chunksDrawn = static_cast<uint32_t>(chunkCounts.seen),
                                .chunksHidden = static_cast<uint32_t>(chunkCounts.hidden),
                                .chunksOccluded = static_cast<uint32_t>(chunkCounts.occluded),
                                .searchKind = chunkCounts.search,
                                .chunksShadowOccluded = static_cast<uint32_t>(chunkCounts.shadowOccluded),
                                .chunksCastingShadows = static_cast<uint32_t>(chunkCounts.shadowCasters),
                                .shadows = shadow.enabled,
                                .chunkBorderMode = chunkBorderMode,
                                .pool = renderer.getMeshPool().getStats(),
                                .culling = cullingEnabled,
                                .farTerrain = farTerrain.getStats()};
  lastBuildMs = elapsedMs(buildStart, Clock::now());

  // The far terrain fades into the sky towards its edge, measured from where the camera looks; the clouds drift with
  // simulated time (so they pause and speed up with the simulation).
  Fog fog;
  fog.center = glm::vec2(activeCamera->getTarget().x, activeCamera->getTarget().y);
  if (farTerrain.isEnabled()) {
    fog.fadeStart = FarTerrain::REACH * 0.62f;
    fog.fadeEnd = FarTerrain::REACH * 0.97f;
  }
  renderer.setFog(fog);
  Clouds clouds = renderer.getClouds();
  clouds.time = static_cast<float>((static_cast<double>(tickCount) + static_cast<double>(tickAlpha)) /
                                   static_cast<double>(ticksPerSecond));
  renderer.setClouds(clouds);
  renderer.setSwayTiles(world.getSwayTiles());

  renderer.setDebugLineDepthTest(chunkBorderMode != 2);
  if (chunkBorderMode != 0) {
    addChunkBorders();
  }

  renderer.setRayItems(&rayItems);
  renderer.render(drawList, view, projection, shadow, mirrors);
  if (renderer.wasTracedSetLacking() || giveTracedSetAlways) {
    world.forgetTracedSet();
  } else if (renderer.wasTracedSetBuilt()) {
    world.confirmTracedSet(renderer.getTracedListEye(), renderer.getTracedListReach2());
  }
}
