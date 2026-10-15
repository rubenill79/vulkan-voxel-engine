#include "SettingsWindow.hpp"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>

#include <imgui.h>

#include "CameraController.hpp"
#include "Engine/Chunk.hpp"
#include "Engine/Engine.hpp"
#include "LightingController.hpp"
#include "Engine/Localization.hpp"

namespace {

// How wide the column of labels is, and how long the box that asks whether to keep a display mode waits before it goes back.
constexpr float LABEL_WIDTH = 210.0f;
constexpr double KEEP_SECONDS = 15.0;

// What a quality preset sets. (The ray tracing is not part of one: it is its own tab.)
struct Preset {
  char const *name;
  uint32_t msaa;          // the most samples per pixel
  float anisotropy;       // texture filtering
  bool shadows;
  uint32_t shadowMapSize; // texels across
  float shadowDistance;   // blocks
  int viewDistance;       // chunks
  float plantDistance;    // blocks
  bool farTerrain;
  bool materials;         // PBR
  bool waterTerrain;      // the water mirrors the terrain too, not only the sky
  float waterResolution;  // of those reflections, compared with the screen's
  int waterLevels;        // how many heights of water get one
  bool shafts;            // shafts of light
};

constexpr std::array<Preset, 4> PRESETS = {{
    {"Low", 2, 2.0f, true, 1024, 96.0f, 12, 48.0f, true, false, false, 0.25f, 1, false},
    {"Medium", 4, 4.0f, true, 2048, 192.0f, 24, 96.0f, true, true, true, 0.5f, 1, false},
    {"High", 4, 8.0f, true, 4096, 512.0f, 48, 256.0f, true, true, true, 0.5f, 2, true},
    {"Ultra", 8, 16.0f, true, 4096, 2048.0f, 96, 1024.0f, true, true, true, 1.0f, 3, true},
}};

char const *presentModeLabel(vk::PresentModeKHR mode) {
  switch (mode) {
  case vk::PresentModeKHR::eFifo:
    return "On (VSync)";
  case vk::PresentModeKHR::eMailbox:
    return "Triple buffered (newest frame, no tearing)";
  case vk::PresentModeKHR::eImmediate:
    return "Off (may tear)";
  case vk::PresentModeKHR::eFifoRelaxed:
    return "Adaptive (VSync unless late)";
  default:
    return "Other";
  }
}

// The label of a row, with the control that follows it filling the rest of the line.
void row(char const *label, char const *help = nullptr) {
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(label);
  if (help && ImGui::IsItemHovered()) {
    ImGui::SetTooltip("%s", help);
  }
  ImGui::SameLine(LABEL_WIDTH);
  ImGui::SetNextItemWidth(-FLT_MIN);
}

void hint(char const *text) {
  ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
  ImGui::TextWrapped("%s", text);
  ImGui::PopStyleColor();
}

// The GLFW key code of an ImGui key (KEY_NONE for the ones that are not keys of a keyboard: the mouse's, a controller's).
int glfwKeyOf(ImGuiKey key) {
  auto range = [key](ImGuiKey first, ImGuiKey last, int glfwFirst) { return key >= first && key <= last ? glfwFirst + static_cast<int>(key - first) : KEY_NONE; };
  for (int found : {range(ImGuiKey_A, ImGuiKey_Z, GLFW_KEY_A), range(ImGuiKey_0, ImGuiKey_9, GLFW_KEY_0), range(ImGuiKey_F1, ImGuiKey_F12, GLFW_KEY_F1),
                    range(ImGuiKey_F13, ImGuiKey_F24, GLFW_KEY_F13), range(ImGuiKey_Keypad0, ImGuiKey_Keypad9, GLFW_KEY_KP_0)}) {
    if (found != KEY_NONE) {
      return found;
    }
  }
  switch (key) {
  case ImGuiKey_Tab: return GLFW_KEY_TAB;
  case ImGuiKey_LeftArrow: return GLFW_KEY_LEFT;
  case ImGuiKey_RightArrow: return GLFW_KEY_RIGHT;
  case ImGuiKey_UpArrow: return GLFW_KEY_UP;
  case ImGuiKey_DownArrow: return GLFW_KEY_DOWN;
  case ImGuiKey_PageUp: return GLFW_KEY_PAGE_UP;
  case ImGuiKey_PageDown: return GLFW_KEY_PAGE_DOWN;
  case ImGuiKey_Home: return GLFW_KEY_HOME;
  case ImGuiKey_End: return GLFW_KEY_END;
  case ImGuiKey_Insert: return GLFW_KEY_INSERT;
  case ImGuiKey_Delete: return GLFW_KEY_DELETE;
  case ImGuiKey_Backspace: return GLFW_KEY_BACKSPACE;
  case ImGuiKey_Space: return GLFW_KEY_SPACE;
  case ImGuiKey_Enter: return GLFW_KEY_ENTER;
  case ImGuiKey_Escape: return GLFW_KEY_ESCAPE;
  case ImGuiKey_LeftCtrl: return GLFW_KEY_LEFT_CONTROL;
  case ImGuiKey_LeftShift: return GLFW_KEY_LEFT_SHIFT;
  case ImGuiKey_LeftAlt: return GLFW_KEY_LEFT_ALT;
  case ImGuiKey_LeftSuper: return GLFW_KEY_LEFT_SUPER;
  case ImGuiKey_RightCtrl: return GLFW_KEY_RIGHT_CONTROL;
  case ImGuiKey_RightShift: return GLFW_KEY_RIGHT_SHIFT;
  case ImGuiKey_RightAlt: return GLFW_KEY_RIGHT_ALT;
  case ImGuiKey_RightSuper: return GLFW_KEY_RIGHT_SUPER;
  case ImGuiKey_Menu: return GLFW_KEY_MENU;
  case ImGuiKey_Apostrophe: return GLFW_KEY_APOSTROPHE;
  case ImGuiKey_Comma: return GLFW_KEY_COMMA;
  case ImGuiKey_Minus: return GLFW_KEY_MINUS;
  case ImGuiKey_Period: return GLFW_KEY_PERIOD;
  case ImGuiKey_Slash: return GLFW_KEY_SLASH;
  case ImGuiKey_Semicolon: return GLFW_KEY_SEMICOLON;
  case ImGuiKey_Equal: return GLFW_KEY_EQUAL;
  case ImGuiKey_LeftBracket: return GLFW_KEY_LEFT_BRACKET;
  case ImGuiKey_Backslash: return GLFW_KEY_BACKSLASH;
  case ImGuiKey_RightBracket: return GLFW_KEY_RIGHT_BRACKET;
  case ImGuiKey_GraveAccent: return GLFW_KEY_GRAVE_ACCENT;
  case ImGuiKey_Oem102: return GLFW_KEY_WORLD_1;
  case ImGuiKey_CapsLock: return GLFW_KEY_CAPS_LOCK;
  case ImGuiKey_ScrollLock: return GLFW_KEY_SCROLL_LOCK;
  case ImGuiKey_NumLock: return GLFW_KEY_NUM_LOCK;
  case ImGuiKey_PrintScreen: return GLFW_KEY_PRINT_SCREEN;
  case ImGuiKey_Pause: return GLFW_KEY_PAUSE;
  case ImGuiKey_KeypadDecimal: return GLFW_KEY_KP_DECIMAL;
  case ImGuiKey_KeypadDivide: return GLFW_KEY_KP_DIVIDE;
  case ImGuiKey_KeypadMultiply: return GLFW_KEY_KP_MULTIPLY;
  case ImGuiKey_KeypadSubtract: return GLFW_KEY_KP_SUBTRACT;
  case ImGuiKey_KeypadAdd: return GLFW_KEY_KP_ADD;
  case ImGuiKey_KeypadEnter: return GLFW_KEY_KP_ENTER;
  case ImGuiKey_KeypadEqual: return GLFW_KEY_KP_EQUAL;
  default: return KEY_NONE;
  }
}

// The key that went down in this frame according to ImGui: for when the settings window has been dragged out of the game's window, whose keys the game's window never
// sees (they go to the window that is in front).
int keyPressedInImGui() {
  for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_NamedKey_END; ++key) {
    if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(key), false)) {
      if (int const found = glfwKeyOf(static_cast<ImGuiKey>(key)); found != KEY_NONE) {
        return found;
      }
    }
  }
  return KEY_NONE;
}

// A combo box over a list of labels; true if another was chosen (written to `index`).
bool combo(char const *id, int &index, char const *const *labels, int count) {
  bool changed = false;
  index = std::clamp(index, 0, count - 1);
  if (ImGui::BeginCombo(id, tr(labels[index]))) {
    for (int i = 0; i < count; ++i) {
      if (ImGui::Selectable(tr(labels[i]), i == index)) {
        index = i;
        changed = true;
      }
    }
    ImGui::EndCombo();
  }
  return changed;
}

constexpr std::array<uint32_t, 4> SHADOW_MAP_SIZES = {1024, 2048, 4096, 8192};
constexpr std::array<char const *, 4> SHADOW_MAP_LABELS = {"Low (1024)", "Medium (2048)", "High (4096)", "Ultra (8192, 512 MB)"};
constexpr std::array<float, 5> ANISOTROPY_LEVELS = {1.0f, 2.0f, 4.0f, 8.0f, 16.0f};
constexpr std::array<char const *, 5> ANISOTROPY_LABELS = {"Trilinear (off)", "Anisotropic 2x", "Anisotropic 4x", "Anisotropic 8x", "Anisotropic 16x"};
constexpr std::array<float, 4> REFLECTION_SIZES = {0.25f, 0.5f, 0.75f, 1.0f};
constexpr std::array<char const *, 4> REFLECTION_LABELS = {"Quarter of the screen", "Half", "Three quarters", "Full"};

char const *gpuKindName(vk::PhysicalDeviceType type) {
  switch (type) {
  case vk::PhysicalDeviceType::eDiscreteGpu:
    return "discrete";
  case vk::PhysicalDeviceType::eIntegratedGpu:
    return "integrated";
  case vk::PhysicalDeviceType::eVirtualGpu:
    return "virtual";
  case vk::PhysicalDeviceType::eCpu:
    return "software";
  default:
    return "other";
  }
}

int nearestIndex(float value, float const *values, int count) {
  int best = 0;
  for (int i = 1; i < count; ++i) {
    if (std::abs(values[i] - value) < std::abs(values[best] - value)) {
      best = i;
    }
  }
  return best;
}

} // namespace

SettingsWindow::SettingsWindow(Engine &engine, CameraController &camera, LightingController &lighting, std::function<void(int)> onViewDistanceChanged)
    : engine(engine), camera(camera), lighting(lighting), onViewDistanceChanged(std::move(onViewDistanceChanged)) {}

int SettingsWindow::presetCount() {
  return static_cast<int>(PRESETS.size());
}

char const *SettingsWindow::presetName(int index) {
  return PRESETS[static_cast<std::size_t>(std::clamp(index, 0, presetCount() - 1))].name;
}

void SettingsWindow::applyPreset(int index) {
  if (index < 0 || index >= presetCount()) {
    return;
  }
  Preset const &preset = PRESETS[static_cast<std::size_t>(index)];
  engine.setRequestedMsaaSamples(preset.msaa);
  engine.setAnisotropy(preset.anisotropy);
  engine.setShadowsEnabled(preset.shadows);
  engine.setShadowMapSize(preset.shadowMapSize);
  engine.setShadowDistance(preset.shadowDistance);
  if (engine.getStreamer().getViewRadius() != preset.viewDistance) {
    onViewDistanceChanged(preset.viewDistance);
  }
  engine.getWorld().setPlantDistance(preset.plantDistance);
  engine.getFarTerrain().setEnabled(preset.farTerrain);
  engine.getRenderer().setTerrainPbr(preset.materials);
  Water &water = lighting.getWater();
  water.reflections = true;
  water.terrain = preset.waterTerrain;
  water.resolution = preset.waterResolution;
  water.planes = preset.waterLevels;
  lighting.getAtmosphere().shafts = preset.shafts;
}

int SettingsWindow::currentPreset() const {
  Water const &water = lighting.getWater();
  for (int i = 0; i < presetCount(); ++i) {
    Preset const &preset = PRESETS[static_cast<std::size_t>(i)];
    bool same = engine.getRequestedMsaaSamples() == preset.msaa && std::abs(engine.getAnisotropy() - preset.anisotropy) < 0.01f &&
                engine.isShadowsEnabled() == preset.shadows && engine.getShadowMapSize() == preset.shadowMapSize &&
                std::abs(engine.getShadowDistance() - preset.shadowDistance) < 0.5f && engine.getStreamer().getViewRadius() == preset.viewDistance &&
                std::abs(engine.getWorld().getPlantDistance() - preset.plantDistance) < 0.5f && engine.getFarTerrain().isEnabled() == preset.farTerrain &&
                engine.getRenderer().isTerrainPbr() == preset.materials && water.reflections && water.terrain == preset.waterTerrain &&
                std::abs(water.resolution - preset.waterResolution) < 0.01f && water.planes == preset.waterLevels &&
                lighting.getAtmosphere().shafts == preset.shafts;
    if (same) {
      return i;
    }
  }
  return -1;
}

void SettingsWindow::drawGui() {
  drawKeepDisplayBox();
  if (!shown) {
    staged = false;
    stopCapture();
    return;
  }
  controlsDrawn = false;
  ImGui::SetNextWindowSize(ImVec2(640.0f, 600.0f), ImGuiCond_FirstUseEver);
  if (ImGui::Begin(trWindow("Settings", "settings").c_str(), &shown)) {
    if (ImGui::BeginTabBar("settingsTabs")) {
      auto tab = [this](char const *name) {
        return ImGui::BeginTabItem(tr(name), nullptr, pendingTab == name ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None);
      };
      if (tab("Display")) {
        drawDisplayTab();
        ImGui::EndTabItem();
      }
      if (tab("Controls")) {
        drawControlsTab();
        ImGui::EndTabItem();
      }
      if (tab("Graphics")) {
        drawGraphicsTab();
        ImGui::EndTabItem();
      }
      if (tab("Ray tracing")) {
        drawRayTracingTab();
        ImGui::EndTabItem();
      }
      if (tab("Advanced")) {
        drawAdvancedTab();
        ImGui::EndTabItem();
      }
      ImGui::EndTabBar();
      pendingTab.clear();
    }
  }
  ImGui::End();
  if (!controlsDrawn) {
    stopCapture();
  }
}

void SettingsWindow::stopCapture() {
  if (capturing) {
    capturing.reset();
    engine.getInputForBindings().setKeyCapture(false);
  }
}

// Which key does what. A key is for one action only: giving it to another takes it from the one that had it. The controller's buttons make the same actions, so they follow.
void SettingsWindow::drawControlsTab() {
  controlsDrawn = true;
  Input &input = engine.getInputForBindings();
  KeyBindings &bindings = input.getBindings();

  // The key that was pressed while one was being waited for.
  if (capturing) {
    int key = input.takeCapturedKey();
    if (key == KEY_NONE && ImGui::GetWindowViewport() != ImGui::GetMainViewport()) {
      key = keyPressedInImGui();
    }
    if (key == GLFW_KEY_ESCAPE) {
      stopCapture();
    } else if (key != KEY_NONE) {
      auto const [action, slot] = *capturing;
      if (KeyBindings::isBindable(key)) {
        std::optional<KeyBindings::Displaced> const lost = bindings.assign(action, slot, key);
        bindingNotice.clear();
        if (lost) {
          char text[256];
          std::snprintf(text, sizeof(text), tr("%s was %s's: it has no key in that place now."), KeyBindings::keyName(lost->key).c_str(), tr(KeyBindings::info(lost->action).label));
          bindingNotice = text;
        }
        stopCapture();
      } else {
        bindingNotice = tr("That key can't be used for this.");
      }
    }
  }

  hint(tr("Click a key, then press the one you want. Right click empties it, Escape cancels. A key does one thing, so it is taken from what had it."));
  hint(tr("A game controller's buttons make the same things (Camera menu > Use a game controller), so they follow these keys."));
  if (!bindingNotice.empty()) {
    ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "%s", bindingNotice.c_str());
  }

  char const *group = nullptr;
  bool open = false;
  for (std::size_t i = 0; i < ACTION_COUNT; ++i) {
    Action const action = static_cast<Action>(i);
    ActionInfo const &info = KeyBindings::info(action);
    if (group == nullptr || std::strcmp(group, info.group) != 0) {
      if (open) {
        ImGui::EndTable();
      }
      group = info.group;
      ImGui::SeparatorText(tr(group));
      open = ImGui::BeginTable((std::string("##keys") + info.id).c_str(), 4, ImGuiTableFlags_SizingFixedFit);
      if (open) {
        ImGui::TableSetupColumn("##action", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("##first", ImGuiTableColumnFlags_WidthFixed, 130.0f);
        ImGui::TableSetupColumn("##second", ImGuiTableColumnFlags_WidthFixed, 130.0f);
        ImGui::TableSetupColumn("##reset", ImGuiTableColumnFlags_WidthFixed, 60.0f);
      }
    }
    if (!open) {
      continue;
    }
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(tr(info.label));
    if (info.help && ImGui::IsItemHovered()) {
      ImGui::SetTooltip("%s", tr(info.help));
    }
    for (int slot = 0; slot < KEY_SLOTS; ++slot) {
      ImGui::TableSetColumnIndex(1 + slot);
      bool const waiting = capturing && capturing->first == action && capturing->second == slot;
      std::string const name = bindings.describeSlot(action, slot);
      std::string label = waiting ? tr("Press a key...") : name.empty() ? tr("(none)") : name;
      label += "##key" + std::to_string(i) + "_" + std::to_string(slot);
      if (waiting) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
      }
      if (ImGui::Button(label.c_str(), ImVec2(-FLT_MIN, 0.0f))) {
        bindingNotice.clear();
        capturing = std::make_pair(action, slot);
        input.setKeyCapture(true);
      }
      if (waiting) {
        ImGui::PopStyleColor();
      }
      if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
        bindings.clear(action, slot);
        bindingNotice.clear();
      }
    }
    ImGui::TableSetColumnIndex(3);
    if (!bindings.isDefault(action) && ImGui::SmallButton((std::string(tr("Reset")) + "##reset" + std::to_string(i)).c_str())) {
      bindings.reset(action);
      bindingNotice.clear();
    }
  }
  if (open) {
    ImGui::EndTable();
  }
  ImGui::Spacing();
  if (ImGui::Button(tr("Reset all keys"))) {
    bindings.resetAll();
    bindingNotice.clear();
    stopCapture();
  }
}

// What the display tab starts from: how the window sits now.
void SettingsWindow::syncStaged() {
  stagedMode = engine.getWindowMode();
  videoModes = engine.getVideoModes();
  DisplayMode const current = stagedMode == WindowMode::Fullscreen ? engine.getDisplayMode() : engine.getDesktopMode();
  stagedModeIndex = 0;
  for (std::size_t i = 0; i < videoModes.size(); ++i) {
    if (videoModes[i] == current) {
      stagedModeIndex = static_cast<int>(i);
      break;
    }
  }
  auto const [width, height] = engine.getWindowedSize();
  stagedWidth = width;
  stagedHeight = height;
  staged = true;
}

void SettingsWindow::drawDisplayTab() {
  if (!staged) {
    syncStaged();
  }
  ImGui::SeparatorText(tr("Window"));

  static constexpr std::array<char const *, 3> MODES = {"Windowed", "Borderless window", "Fullscreen"};
  int mode = static_cast<int>(stagedMode);
  row(tr("Window mode"), tr("Borderless covers the monitor without changing its resolution (quick to leave, other windows can sit over it); Fullscreen takes the monitor over at\n"
                     "the resolution below."));
  if (combo("##windowMode", mode, MODES.data(), static_cast<int>(MODES.size()))) {
    stagedMode = static_cast<WindowMode>(mode);
  }

  if (stagedMode == WindowMode::Fullscreen && !videoModes.empty()) {
    row(tr("Resolution"));
    DisplayMode const &selected = videoModes[static_cast<std::size_t>(stagedModeIndex)];
    char text[64];
    std::snprintf(text, sizeof(text), "%d x %d  (%d Hz)", selected.width, selected.height, selected.refreshRate);
    if (ImGui::BeginCombo("##resolution", text)) {
      for (std::size_t i = 0; i < videoModes.size(); ++i) {
        std::snprintf(text, sizeof(text), "%d x %d  (%d Hz)", videoModes[i].width, videoModes[i].height, videoModes[i].refreshRate);
        if (ImGui::Selectable(text, static_cast<int>(i) == stagedModeIndex)) {
          stagedModeIndex = static_cast<int>(i);
        }
      }
      ImGui::EndCombo();
    }
  } else if (stagedMode == WindowMode::Windowed) {
    row(tr("Window size"));
    int size[2] = {stagedWidth, stagedHeight};
    if (ImGui::InputInt2("##windowSize", size)) {
      stagedWidth = std::clamp(size[0], 320, 16384);
      stagedHeight = std::clamp(size[1], 240, 16384);
    }
    row("");
    if (ImGui::BeginCombo("##commonSizes", tr("Pick a common size..."))) {
      for (DisplayMode const &candidate : videoModes) {
        if (candidate.width < 640 || candidate.height < 360) {
          continue;
        }
        char text[48];
        std::snprintf(text, sizeof(text), "%d x %d", candidate.width, candidate.height);
        if (ImGui::Selectable(text)) {
          stagedWidth = candidate.width;
          stagedHeight = candidate.height;
        }
      }
      ImGui::EndCombo();
    }
  } else {
    DisplayMode const desktop = engine.getDesktopMode();
    row(tr("Resolution"));
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled(tr("%d x %d (the desktop's)"), desktop.width, desktop.height);
  }

  bool differs = stagedMode != engine.getWindowMode();
  if (!differs && stagedMode == WindowMode::Fullscreen && !videoModes.empty()) {
    differs = !(videoModes[static_cast<std::size_t>(stagedModeIndex)] == engine.getDisplayMode());
  }
  if (!differs && stagedMode == WindowMode::Windowed) {
    differs = std::pair<int, int>(stagedWidth, stagedHeight) != engine.getWindowedSize();
  }
  ImGui::BeginDisabled(!differs || askKeep);
  if (ImGui::Button(tr("Apply window changes"))) {
    previous = Previous{engine.getWindowMode(), engine.getWindowMode() == WindowMode::Fullscreen ? engine.getDisplayMode() : DisplayMode{}, engine.getWindowedSize()};
    DisplayMode request = stagedMode == WindowMode::Fullscreen && !videoModes.empty() ? videoModes[static_cast<std::size_t>(stagedModeIndex)] : DisplayMode{stagedWidth, stagedHeight, 0};
    engine.requestWindowMode(stagedMode, request);
    askKeep = true;
    keepDeadline = ImGui::GetTime() + KEEP_SECONDS;
  }
  ImGui::EndDisabled();
  hint(tr("The picture asks whether to keep the new mode, and goes back after a few seconds if nobody answers."));

  ImGui::SeparatorText(tr("Frame rate"));
  Renderer &renderer = engine.getRenderer();
  std::vector<vk::PresentModeKHR> const modes = renderer.getSupportedPresentModes();
  vk::PresentModeKHR const present = renderer.getPresentMode();
  row(tr("VSync"), tr("Off shows the real speed (the picture may tear); On waits for the display, which keeps the frames even; triple buffered shows the newest finished frame at\n"
               "each refresh."));
  if (ImGui::BeginCombo("##vsync", tr(presentModeLabel(present)))) {
    for (vk::PresentModeKHR candidate : modes) {
      if (ImGui::Selectable(tr(presentModeLabel(candidate)), candidate == present)) {
        renderer.setPresentMode(candidate);
      }
    }
    ImGui::EndCombo();
  }
  int limit = engine.getFrameRateLimit();
  row(tr("Frame rate limit"), tr("The game waits at the end of a frame to keep to it: the GPU and the CPU idle meanwhile (a cooler, quieter machine). 0 is no limit."));
  if (ImGui::SliderInt("##frameLimit", &limit, 0, 360, limit > 0 ? "%d FPS" : tr("Unlimited"))) {
    engine.setFrameRateLimit(limit);
  }
  DisplayMode const desktop = engine.getDesktopMode();
  if (desktop.refreshRate > 0) {
    row("");
    if (ImGui::SmallButton(tr("Match the display's refresh rate"))) {
      engine.setFrameRateLimit(desktop.refreshRate);
    }
    ImGui::SameLine();
    ImGui::TextDisabled(tr("%d Hz"), desktop.refreshRate);
  }
  bool background = engine.isBackgroundThrottle();
  row(tr("In the background"), tr("While the game's window is not the one in front (another window is, or it is minimized) nobody is looking at it: it draws 20 frames a second at most, "
                                  "and the machine stays cooler and quieter. The simulation goes on."));
  if (ImGui::Checkbox(tr("Slow down (20 FPS at most)##background"), &background)) {
    engine.setBackgroundThrottle(background);
  }

  ImGui::SeparatorText(tr("HDR"));
  {
    bool hdr = renderer.isHdrRequested();
    bool const surfaceCan = renderer.isHdrSurfaceSupported();
    row(tr("HDR output"), tr("The scene is drawn in linear light and shown as HDR: the sun's glint, lamps and the water's sparkle go above white, as far as the monitor can\n"
                             "show them, and the rest is the same picture as without it. It needs a monitor that is in HDR mode (Windows: Settings > System > Display >\n"
                             "Use HDR); on one that is not, the picture stays SDR as it was."));
    ImGui::BeginDisabled(!surfaceCan);
    if (ImGui::Checkbox(tr("Use HDR##hdr"), &hdr)) {
      renderer.setHdrRequested(hdr);
    }
    ImGui::EndDisabled();
    if (!surfaceCan) {
      ImGui::TextDisabled("%s", tr("(The display driver offers no HDR format for this window.)"));
    } else if (hdr) {
      std::string const problem = renderer.getHdrProblem();
      if (!problem.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), tr("HDR is not running: %s"), problem.c_str());
      } else {
        int paperWhite = static_cast<int>(std::lround(renderer.getHdrPaperWhite()));
        row(tr("Paper white"), tr("How bright white is, in nits: the menus and everything that is not a highlight sit there. Automatic is 203 nits (the white that HDR video and\n"
                                  "graphics are made for), or the system's \"SDR content brightness\" (Windows: Settings > System > Display > HDR) when that is brighter."));
        if (ImGui::SliderInt("##hdrPaperWhite", &paperWhite, 0, 400, paperWhite > 0 ? tr("%d nits") : tr("Automatic"))) {
          renderer.setHdrPaperWhite(static_cast<float>(paperWhite));
        }
        int peak = static_cast<int>(std::lround(renderer.getHdrPeak()));
        row(tr("Peak brightness"), tr("The brightest a highlight may get, in nits. Automatic takes what the monitor says it can do; lower it if the highlights hurt or the monitor\n"
                                      "dims itself when much of the picture is bright."));
        if (ImGui::SliderInt("##hdrPeak", &peak, 0, 4000, peak > 0 ? tr("%d nits") : tr("From the monitor"))) {
          renderer.setHdrPeak(static_cast<float>(peak));
        }
        int highlights = static_cast<int>(std::lround(renderer.getHdrHighlights() * 100.0f));
        row(tr("Highlights"), tr("How far above white the lights go: the sun's disc and its glint on the water, the moon, the stars, the lamps and what glows. 0 keeps them\n"
                                 "at white, as without HDR; 100% uses all the room the monitor has above paper white."));
        if (ImGui::SliderInt("##hdrHighlights", &highlights, 0, 100, "%d%%")) {
          renderer.setHdrHighlights(static_cast<float>(highlights) / 100.0f);
        }
        ImGui::TextDisabled(tr("In use: paper white %.0f nits, peak %.0f nits"), renderer.getHdrPaperWhiteNits(), renderer.getHdrPeakNits());
      }
    }
  }

  ImGui::SeparatorText(tr("Camera"));
  float fieldOfView = camera.getFieldOfView();
  row(tr("Field of view"));
  if (ImGui::SliderFloat("##fov", &fieldOfView, 30.0f, 110.0f, tr("%.0f deg"))) {
    camera.setFieldOfView(fieldOfView);
  }

  ImGui::SeparatorText(tr("Interface"));
  row(tr("Language"), tr("The language of the menus and the messages. It changes at once and is kept in settings.ini; the first time, it is the one the system uses."));
  Language const language = Localization::getLanguage();
  if (ImGui::BeginCombo("##language", Localization::languageName(language))) {
    for (Language const candidate : {Language::English, Language::Spanish}) {
      if (ImGui::Selectable(Localization::languageName(candidate), candidate == language)) {
        Localization::setLanguage(candidate);
      }
    }
    ImGui::EndCombo();
  }
}

void SettingsWindow::drawKeepDisplayBox() {
  if (!askKeep) {
    return;
  }
  double const left = keepDeadline - ImGui::GetTime();
  bool keep = false;
  bool revert = left <= 0.0;
  ImGui::OpenPopup(tr("Keep these display settings?"));
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (ImGui::BeginPopupModal(tr("Keep these display settings?"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::Text(tr("Going back to the old settings in %d seconds."), static_cast<int>(std::ceil(std::max(left, 0.0))));
    ImGui::Spacing();
    if (ImGui::Button(tr("Keep"))) {
      keep = true;
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("Go back"))) {
      revert = true;
    }
    ImGui::EndPopup();
  }
  if (keep || revert) {
    if (revert && previous) {
      DisplayMode const request = previous->mode == WindowMode::Fullscreen ? previous->resolution : DisplayMode{previous->windowSize.first, previous->windowSize.second, 0};
      engine.requestWindowMode(previous->mode, request);
    }
    askKeep = false;
    previous.reset();
    staged = false;
  }
}

// The graphics card. The device is made once, with the window, so the choice is kept with the settings and takes effect the next time the game starts.
void SettingsWindow::drawGpuControls() {
  Device const &device = engine.getDevice();
  std::vector<GpuInfo> const &gpus = device.getGpus();
  if (gpus.empty()) {
    return;
  }
  auto describe = [&gpus](std::size_t index) { return gpus[index].name + " (" + tr(gpuKindName(gpus[index].type)) + ")"; };

  // Which one the choice means: the named one if this machine has it and it can run the game, else the best.
  std::string const &requested = engine.getRequestedGpu();
  std::size_t target = device.getAutomaticGpuIndex();
  bool named = false;
  for (std::size_t i = 0; i < gpus.size() && !requested.empty(); ++i) {
    if (gpus[i].suitable && gpus[i].name == requested) {
      target = i;
      named = true;
      break;
    }
  }
  // (without the kind, which "In use" below gives: the name alone fits the combo at the window's usual width)
  std::string const automatic = std::string(tr("Automatic: ")) + gpus[device.getAutomaticGpuIndex()].name;

  ImGui::SeparatorText(tr("Graphics card"));
  row(tr("GPU"), tr("The graphics card the game draws with. Automatic takes a discrete GPU over an integrated one (a laptop with two lists the integrated one first).\n"
             "The choice is used from the next start of the game: the window and everything drawn on it are made on one card."));
  if (ImGui::BeginCombo("##gpu", (named ? describe(target) : automatic).c_str())) {
    if (ImGui::Selectable((automatic + "##gpuAutomatic").c_str(), !named)) {
      engine.setRequestedGpu("");
    }
    for (std::size_t i = 0; i < gpus.size(); ++i) {
      std::string text = describe(i) + (gpus[i].suitable ? "" : tr(" - can't run the game")) + "##gpu" + std::to_string(i);
      ImGui::BeginDisabled(!gpus[i].suitable);
      if (ImGui::Selectable(text.c_str(), named && i == target)) {
        engine.setRequestedGpu(gpus[i].name);
      }
      ImGui::EndDisabled();
    }
    ImGui::EndCombo();
  }
  row("");
  ImGui::TextDisabled(tr("In use: %s"), describe(device.getGpuIndex()).c_str());
  if (!engine.getGpuOverride().empty()) {
    hint(tr("This run was started with GAME_GPU, which wins over the choice above (it is kept for the runs without it)."));
  } else if (target != device.getGpuIndex()) {
    hint(tr("The game has to be started again to draw with the card chosen."));
  }
}

void SettingsWindow::drawGraphicsTab() {
  drawGpuControls();

  // The quality preset: the settings below, all at once. What is set that is none of them is "Custom".
  ImGui::SeparatorText(tr("Quality"));
  int const preset = currentPreset();
  row(tr("Quality preset"), tr("Sets the anti-aliasing, the texture filtering, the shadows, the view distance, the plants, the materials, the water and the shafts of light\n"
                        "together. The settings below can still be changed one by one."));
  if (ImGui::BeginCombo("##preset", preset >= 0 ? tr(presetName(preset)) : tr("Custom"))) {
    for (int i = 0; i < presetCount(); ++i) {
      if (ImGui::Selectable(tr(presetName(i)), i == preset)) {
        applyPreset(i);
      }
    }
    if (preset < 0) {
      ImGui::Selectable(tr("Custom"), true);
    }
    ImGui::EndCombo();
  }

  ImGui::SeparatorText(tr("Image"));
  // Anti-aliasing: the counts the GPU can draw the scene with (it is always drawn into multisampled pictures, so there is no "off").
  std::vector<uint32_t> const counts = engine.getDevice().getSupportedSampleCounts();
  if (!counts.empty()) {
    uint32_t const inUse = static_cast<uint32_t>(engine.getDevice().getMsaaSamples());
    char label[16];
    std::snprintf(label, sizeof(label), "MSAA %ux", inUse);
    row(tr("Anti-aliasing"), tr("Samples per pixel at the edges of surfaces. More is smoother and costs the GPU more time and memory (the changes takes a moment: the pictures are made again)."));
    if (ImGui::BeginCombo("##msaa", label)) {
      for (uint32_t count : counts) {
        std::snprintf(label, sizeof(label), "MSAA %ux", count);
        if (ImGui::Selectable(label, count == inUse)) {
          engine.setRequestedMsaaSamples(count);
        }
      }
      ImGui::EndCombo();
    }
    UpscaleMode const active = engine.getUpscaleMode();
    if (usesTemporalHistory(active) && engine.getRequestedMsaaSamples() != 2) {
      ImGui::TextDisabled("%s", tr("(The temporal upscaler anti-aliases by itself: the scene is drawn with 2 samples while it is on.)"));
    }
  }
  if (engine.getRenderer().isRenderScaleSupported()) {
    float scale = engine.getRenderScale() * 100.0f;
    row(tr("Render scale"), tr("The size of the picture the scene is drawn in, compared with the window's. Less is a lot cheaper for the GPU (its work goes with the picture's area) and\n"
                        "blurrier, since the picture is stretched to the window's size; the menus stay sharp."));
    if (ImGui::SliderFloat("##renderScale", &scale, 33.0f, 100.0f, "%.0f %%")) {
      engine.setRenderScale(scale / 100.0f);
    }
    vk::Extent2D const drawn = engine.getRenderer().getRenderExtent();
    row("");
    ImGui::TextDisabled(tr("Drawn at %u x %u"), drawn.width, drawn.height);

    // How the smaller picture is stretched, and the usual steps of the scale (what FidelityFX calls its quality modes).
    row(tr("Upscaler"), tr("How the picture is stretched to the window's size when the render scale is below 100%.\n"
                    "Bilinear is the hardware's filter. FSR 1.0 is AMD's FidelityFX Super Resolution 1 (works on any GPU): an edge adaptive upsampling and a sharpening, a lot\n"
                    "crisper than bilinear at 50 to 77%. The temporal ones draw the picture with a jitter and keep the last frames: the built in one, DLSS\n"
                    "(NVIDIA RTX GPUs only), XeSS (Intel's) and FSR 3 (AMD's; both for any GPU)."));
    UpscaleMode const mode = engine.getRenderer().getRequestedUpscaleMode();
    char const *modeLabel = mode == UpscaleMode::Dlss   ? tr("DLSS (NVIDIA)")
                            : mode == UpscaleMode::Xess ? tr("XeSS (Intel)")
                            : mode == UpscaleMode::Fsr3 ? tr("FSR 3 (AMD)")
                            : mode == UpscaleMode::Taau ? tr("Temporal (built in)")
                            : mode == UpscaleMode::Fsr1 ? tr("FSR 1.0 (AMD, spatial)")
                                                        : tr("Bilinear");
    if (ImGui::BeginCombo("##upscaler", modeLabel)) {
      if (ImGui::Selectable(tr("Bilinear"), mode == UpscaleMode::Bilinear)) {
        engine.setUpscaleMode(UpscaleMode::Bilinear);
      }
      ImGui::BeginDisabled(!engine.getRenderer().isFsrSupported());
      if (ImGui::Selectable(tr("FSR 1.0 (AMD, spatial)"), mode == UpscaleMode::Fsr1)) {
        engine.setUpscaleMode(UpscaleMode::Fsr1);
      }
      ImGui::EndDisabled();
      ImGui::BeginDisabled(!engine.getRenderer().isTemporalSupported());
      if (ImGui::Selectable(tr("Temporal (built in)"), mode == UpscaleMode::Taau)) {
        engine.setUpscaleMode(UpscaleMode::Taau);
      }
      ImGui::EndDisabled();
      ImGui::BeginDisabled(!engine.getRenderer().isDlssSupported());
      if (ImGui::Selectable(tr("DLSS (NVIDIA)"), mode == UpscaleMode::Dlss)) {
        engine.setUpscaleMode(UpscaleMode::Dlss);
      }
      ImGui::EndDisabled();
      ImGui::BeginDisabled(!engine.getRenderer().isXessSupported());
      if (ImGui::Selectable(tr("XeSS (Intel)"), mode == UpscaleMode::Xess)) {
        engine.setUpscaleMode(UpscaleMode::Xess);
      }
      ImGui::EndDisabled();
      ImGui::BeginDisabled(!engine.getRenderer().isFsr3Supported());
      if (ImGui::Selectable(tr("FSR 3 (AMD)"), mode == UpscaleMode::Fsr3)) {
        engine.setUpscaleMode(UpscaleMode::Fsr3);
      }
      ImGui::EndDisabled();
      ImGui::EndCombo();
    }
    if (mode == UpscaleMode::Dlss) {
      // The network DLSS runs: NVIDIA's default is a transformer one, the best picture and a good deal dearer than the older convolutional one.
      row(tr("DLSS model"), tr("Transformer is NVIDIA's current network: the best picture, and it costs the GPU several times what the older convolutional one does (on a\n"
                        "laptop RTX 3050 Ti at 1080p with the rays traced: about 4.3 ms against 0.9 ms of every frame). Convolutional is the lighter choice for a weaker\n"
                        "card, and for a laptop that should stay cool."));
      int const preset = engine.getRenderer().getDlssPreset();
      char const *presetLabel = preset == 0 ? tr("Transformer (best picture)") : tr("Convolutional (lighter)");
      if (ImGui::BeginCombo("##dlssModel", presetLabel)) {
        if (ImGui::Selectable(tr("Transformer (best picture)"), preset == 0)) {
          engine.getRenderer().setDlssPreset(0);
        }
        if (ImGui::Selectable(tr("Convolutional (lighter)"), preset != 0)) {
          engine.getRenderer().setDlssPreset(5);
        }
        ImGui::EndCombo();
      }
    }
    if (mode == UpscaleMode::Dlss && !engine.getRenderer().getDlssProblem().empty()) {
      ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), tr("DLSS is not running: %s (the built in temporal upscaler is used)"), engine.getRenderer().getDlssProblem().c_str());
    }
    if (mode == UpscaleMode::Taau) {
      ImGui::TextDisabled("%s", tr("Jittered picture + motion vectors + history: sharper than FSR 1 once it has settled, and it anti-aliases. Things that move by themselves\n"
                          "(machines, items) can leave a short trail."));
    }
    if (mode == UpscaleMode::Xess && !engine.getRenderer().getXessProblem().empty()) {
      ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), tr("XeSS is not running: %s (the built in temporal upscaler is used)"), engine.getRenderer().getXessProblem().c_str());
    }
    if (mode == UpscaleMode::Fsr3 && !engine.getRenderer().getFsr3Problem().empty()) {
      ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), tr("FSR 3 is not running: %s (the built in temporal upscaler is used)"), engine.getRenderer().getFsr3Problem().c_str());
    }
    if (mode == UpscaleMode::Fsr1 || usesTemporalHistory(mode)) {
      float sharpness = engine.getUpscaleSharpness() * 100.0f;
      row(tr("Sharpness"), tr("How much FSR's sharpening pass (RCAS) brings back of what the upsampling softened. AMD's default is high."));
      if (ImGui::SliderFloat("##upscaleSharpness", &sharpness, 0.0f, 100.0f, "%.0f %%")) {
        engine.setUpscaleSharpness(sharpness / 100.0f);
      }
    }
    row(tr("Quality mode"), tr("Sets the render scale to one of FSR's steps: Ultra quality 77%, Quality 67%, Balanced 59%, Performance 50%, Ultra performance 33%."));
    struct Step {
      char const *label;
      float scale;
    };
    constexpr std::array<Step, 5> STEPS = {{{"Ultra quality", 0.77f}, {"Quality", 0.67f}, {"Balanced", 0.59f}, {"Performance", 0.50f}, {"Ultra perf.", 0.33f}}};
    for (std::size_t i = 0; i < STEPS.size(); ++i) {
      if (i > 0) {
        // (In a language with longer words the row does not fit: the buttons go on another line, under the first, instead of out of the window.)
        float const width = ImGui::CalcTextSize(tr(STEPS[i].label)).x + 2.0f * ImGui::GetStyle().FramePadding.x;
        float const right = ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x;
        if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= right) {
          ImGui::SameLine();
        } else {
          ImGui::SetCursorPosX(LABEL_WIDTH);
        }
      }
      if (ImGui::Button(tr(STEPS[i].label))) {
        engine.setRenderScale(STEPS[i].scale);
      }
    }
    bool dynamic = engine.isDynamicResolution();
    row(tr("Dynamic resolution"), tr("The render scale follows the GPU's time: it goes down when a frame takes longer than the frame rate below asks for, and back up when there is room.\n"
                              "Each change makes the pictures of the scene again, which takes a moment, so it is made in steps, a second or more apart."));
    if (ImGui::Checkbox(tr("On##dynamicResolution"), &dynamic)) {
      engine.setDynamicResolution(dynamic);
    }
    if (dynamic) {
      int target = engine.getDynamicTargetFps();
      row(tr("Target frame rate"), tr("The frame rate the GPU's time is kept to."));
      if (ImGui::SliderInt("##dynamicTarget", &target, 30, 240, tr("%d fps"))) {
        engine.setDynamicTargetFps(target);
      }
      float minimum = engine.getDynamicMinScale() * 100.0f;
      row(tr("Lowest scale"), tr("How far the render scale may go down."));
      if (ImGui::SliderFloat("##dynamicMinimum", &minimum, 33.0f, 100.0f, "%.0f %%")) {
        engine.setDynamicMinScale(minimum / 100.0f);
      }
      float maximum = engine.getDynamicMaxScale() * 100.0f;
      row(tr("Highest scale"), tr("How far the render scale may go up. With room to spare the game spends it on a sharper picture, which keeps the GPU busy and hot: a lower limit "
                                  "leaves the room as idle time, a cooler and quieter machine."));
      if (ImGui::SliderFloat("##dynamicMaximum", &maximum, 33.0f, 100.0f, "%.0f %%")) {
        engine.setDynamicMaxScale(maximum / 100.0f);
      }
    }
  }
  int filtering = nearestIndex(engine.getAnisotropy(), ANISOTROPY_LEVELS.data(), static_cast<int>(ANISOTROPY_LEVELS.size()));
  row(tr("Texture filtering"), tr("Keeps surfaces seen at a low angle (the ground ahead) sharp."));
  if (combo("##aniso", filtering, ANISOTROPY_LABELS.data(), static_cast<int>(ANISOTROPY_LABELS.size()))) {
    engine.setAnisotropy(ANISOTROPY_LEVELS[static_cast<std::size_t>(filtering)]);
  }
  bool materials = engine.getRenderer().isTerrainPbr();
  row(tr("Materials"), tr("Each tile has a roughness, a metalness and a relief of its own: the sun shines on them and the sky is mirrored in them (wet ground most). Off is flat colors\n"
                   "lit by diffuse light alone, a little faster."));
  if (ImGui::Checkbox(tr("PBR materials##materials"), &materials)) {
    engine.getRenderer().setTerrainPbr(materials);
  }

  ImGui::SeparatorText(tr("Shadows"));
  bool shadows = engine.isShadowsEnabled();
  row(tr("Sun shadows"));
  if (ImGui::Checkbox((engine.getInput().getBindings().labelWithKey(tr("On"), Action::Shadows) + "##shadows").c_str(), &shadows)) {
    engine.setShadowsEnabled(shadows);
  }
  bool const traced = engine.getRenderer().getRayTracing().shadows;
  ImGui::BeginDisabled(!shadows || traced);
  int mapSize = 0;
  for (std::size_t i = 0; i < SHADOW_MAP_SIZES.size(); ++i) {
    if (SHADOW_MAP_SIZES[i] <= engine.getShadowMapSize()) {
      mapSize = static_cast<int>(i);
    }
  }
  row(tr("Shadow quality"), tr("The size of the sun's shadow map: sharper shadows with a bigger one, at the cost of GPU memory (a map for each frame in flight)."));
  if (combo("##shadowSize", mapSize, SHADOW_MAP_LABELS.data(), static_cast<int>(SHADOW_MAP_LABELS.size()))) {
    engine.setShadowMapSize(SHADOW_MAP_SIZES[static_cast<std::size_t>(mapSize)]);
  }
  ImGui::EndDisabled();
  ImGui::BeginDisabled(!shadows);
  float shadowDistance = engine.getShadowDistance();
  row(tr("Shadow distance"), tr("The sun only casts shadows this far from what the camera looks at: closer is sharper and much less GPU work when a lot of world is loaded."));
  if (ImGui::SliderFloat("##shadowDistance", &shadowDistance, 0.0f, 2048.0f, shadowDistance > 0.0f ? tr("%.0f blocks") : tr("Unlimited"))) {
    engine.setShadowDistance(shadowDistance);
  }
  ImGui::EndDisabled();
  if (traced) {
    hint(tr("The shadows are ray traced (Ray tracing tab): the map is not drawn."));
  }

  ImGui::SeparatorText(tr("World"));
  ChunkStreamer &streamer = engine.getStreamer();
  int radius = streamer.getViewRadius();
  row(tr("View distance"), tr("How far around the camera the world is loaded and drawn; it also decides how far the camera can zoom out and see."));
  if (ImGui::SliderInt("##viewDistance", &radius, 4, ChunkStreamer::MAX_VIEW_RADIUS, tr("%d chunks"))) {
    onViewDistanceChanged(radius);
  }
  FarTerrain &farTerrain = engine.getFarTerrain();
  bool farEnabled = farTerrain.isEnabled();
  row(tr("Far terrain"), tr("Coarse tiles that cover the land beyond the chunks, out to about 4 km."));
  if (ImGui::Checkbox(tr("Show the land beyond the chunks##far"), &farEnabled)) {
    farTerrain.setEnabled(farEnabled);
  }
  if (farEnabled) {
    bool blend = engine.isChunkFadeEnabled();
    row("");
    if (ImGui::Checkbox(tr("Blend the chunks into it at their edge##blend"), &blend)) {
      engine.setChunkFadeEnabled(blend);
    }
  }
  float plantDistance = engine.getWorld().getPlantDistance();
  row(tr("Plants drawn out to"), tr("The plants (grass, ferns, flowers) are many and small: past this distance they are left out."));
  if (ImGui::SliderFloat("##plants", &plantDistance, 0.0f, 1024.0f, plantDistance > 0.0f ? tr("%.0f blocks") : tr("None"))) {
    engine.getWorld().setPlantDistance(plantDistance);
  }
  float plantSway = engine.getRenderer().getPlantSway();
  row(tr("Plants and trees in the wind"),
      tr("How much the plants lean and the leaves of the trees sway in the wind that drives the clouds (its speed and direction are in the Clouds menu)."));
  if (ImGui::SliderFloat("##plantSway", &plantSway, 0.0f, 1.0f, plantSway > 0.0f ? "%.2f" : tr("Still"))) {
    engine.getRenderer().setPlantSway(plantSway);
  }
  float lampGlow = engine.getRenderer().getLampGlow();
  row(tr("Lamp glow"), tr("A soft halo around each lamp (models with a light, like the Lamp): all of it at night and a little by day."));
  if (ImGui::SliderFloat("##lampGlow", &lampGlow, 0.0f, 1.0f, lampGlow > 0.0f ? "%.2f" : tr("Off"))) {
    engine.getRenderer().setLampGlow(lampGlow);
  }
  float particles = engine.getRenderer().getParticles();
  row(tr("Smoke and steam"), tr("The smoke, steam and sparks that machines give off while they work (chimneys, vents; see `emit` in models.ini)."));
  if (ImGui::SliderFloat("##particles", &particles, 0.0f, 1.0f, particles > 0.0f ? "%.2f" : tr("Off"))) {
    engine.getRenderer().setParticles(particles);
  }

  ImGui::SeparatorText(tr("Water and sky"));
  Water &water = lighting.getWater();
  static constexpr std::array<char const *, 3> WATER_MODES = {"Off", "Sky only", "Sky and terrain"};
  int waterMode = !water.reflections ? 0 : (water.terrain ? 2 : 1);
  row(tr("Water reflections"), tr("Sky only: the water mirrors the sky, the sun, the moon and the clouds. Sky and terrain: it also mirrors the land, by drawing the world again as the water\n"
                           "sees it (a pass for each height of water in view), or by rays (Ray tracing tab)."));
  if (combo("##waterMode", waterMode, WATER_MODES.data(), static_cast<int>(WATER_MODES.size()))) {
    water.reflections = waterMode > 0;
    water.terrain = waterMode == 2;
  }
  if (water.reflections && water.terrain) {
    int size = nearestIndex(water.resolution, REFLECTION_SIZES.data(), static_cast<int>(REFLECTION_SIZES.size()));
    row(tr("Reflection quality"));
    if (combo("##reflectionSize", size, REFLECTION_LABELS.data(), static_cast<int>(REFLECTION_LABELS.size()))) {
      water.resolution = REFLECTION_SIZES[static_cast<std::size_t>(size)];
    }
    row(tr("Water levels reflected"), tr("Each height of water in view costs a pass."));
    ImGui::SliderInt("##waterLevels", &water.planes, 1, MAX_MIRRORS);
    row(tr("Reflection detail distance"), tr("Beyond this distance only the far terrain is reflected."));
    ImGui::SliderFloat("##reflectionDistance", &water.distance, 0.0f, 640.0f, tr("%.0f blocks"));
  }
  Atmosphere &air = lighting.getAtmosphere();
  row(tr("Haze"));
  ImGui::Checkbox(tr("Haze and mist##haze"), &air.enabled);
  row(tr("Light shafts"), tr("The sun's light in the air between the clouds and the mountains' shadows."));
  ImGui::BeginDisabled(!air.enabled);
  ImGui::Checkbox(tr("Shafts of light##shafts"), &air.shafts);
  ImGui::EndDisabled();
  Clouds &clouds = lighting.getClouds();
  row(tr("Clouds"));
  ImGui::Checkbox(tr("Clouds##clouds"), &clouds.enabled);
}

void SettingsWindow::drawRayTracingTab() {
  Renderer &renderer = engine.getRenderer();
  Device const &device = engine.getDevice();
  ImGui::TextWrapped("%s", device.getDeviceName().c_str());
  if (!renderer.isRayTracingAvailable()) {
    ImGui::Spacing();
    ImGui::TextWrapped("%s", tr("This GPU (or its driver) cannot trace rays in a shader (VK_KHR_ray_query with VK_KHR_acceleration_structure), or the game was started with "
                       "GAME_NO_RT set. The shadows are drawn into a shadow map and the water mirrors the world by drawing it again; the game looks nearly the same."));
    return;
  }
  hint(tr("Ray queries are available."));
  ImGui::Spacing();
  ImGui::TextWrapped("%s", tr("The chunks and the models around the camera are kept in an acceleration structure, and a pixel finds out whether the sun reaches it by following a ray "
                     "to the sun through it (inside the same shaders that draw the scene)."));

  RayTracingOptions options = renderer.getRayTracing();
  bool changed = false;
  ImGui::SeparatorText(tr("Shadows"));
  row(tr("Ray traced shadows"), tr("Exact shadows with no map to run out of resolution, soft at the edge by the size of the sun. The shadow pass is not drawn."));
  changed |= ImGui::Checkbox(tr("On##rtShadows"), &options.shadows);
  ImGui::BeginDisabled(!options.shadows);
  static constexpr std::array<char const *, 3> QUALITY = {"Fast (1 ray, dithered edge)", "Smooth (2 rays)", "Best (rays only where a shadow's edge is)"};
  int quality = options.shadowRays <= 1 ? 0 : (options.shadowRays == 2 ? 1 : 2);
  row(tr("Soft edge quality"), tr("Fast costs about as much as a shadow map. The best takes 8 rays at the edges of shadows, which costs more where there are many of them."));
  if (combo("##rtQuality", quality, QUALITY.data(), static_cast<int>(QUALITY.size()))) {
    options.shadowRays = quality == 0 ? 1 : (quality == 1 ? 2 : 8);
    changed = true;
  }
  row(tr("Sun size"), tr("How big the sun looks, in degrees across: it makes the edge of a shadow as wide as the distance from what casts it, times this. The real sun is half a degree."));
  changed |= ImGui::SliderFloat("##rtSunSize", &options.sunSize, 0.0f, 5.0f, options.sunSize > 0.0f ? tr("%.1f deg") : tr("Hard"));
  row(tr("Range"), tr("What is farther than this from the camera does not cast shadows."));
  changed |= ImGui::SliderFloat("##rtRange", &options.distance, 64.0f, 1024.0f, tr("%.0f blocks"));
  ImGui::EndDisabled();

  ImGui::SeparatorText(tr("Reflections"));
  row(tr("Ray traced water"), tr("The water and the ice mirror what is around them by rays: the world is not drawn again for each height of water (a pass each, at the reflection quality),\n"
                          "what is behind the camera and the ripples are exact. They only reach as far as the range below; farther the sky is mirrored, not the far terrain."));
  changed |= ImGui::Checkbox(tr("On##rtReflections"), &options.reflections);
  ImGui::BeginDisabled(!options.reflections);
  row(tr("Reflection range"), tr("How far a reflection ray goes, and from how far the world is kept in the structure for it (it costs GPU memory): the far end fades into the sky."));
  changed |= ImGui::SliderFloat("##rtReflectionRange", &options.reflectionDistance, 64.0f, 1024.0f, tr("%.0f blocks"));
  ImGui::EndDisabled();

  ImGui::SeparatorText(tr("Structures"));
  row(tr("Build time per frame"), tr("How much CPU time a frame may spend making the structures that rays are traced against (one for each piece of land in range, made when it comes into\n"
                              "range). New land is waited for, nearest first, when it does not fit: less is a steadier frame (the recording of the scene) and shadows and reflections\n"
                              "that take longer to appear on land that has just come into range. 0 is no limit."));
  changed |= ImGui::SliderFloat("##rtBuildBudget", &options.buildBudgetMs, 0.0f, 8.0f, options.buildBudgetMs > 0.0f ? tr("%.1f ms") : tr("No limit"));
  row(tr("Memory for structures"), tr("How much of the card's memory the structures may take. When they are at it, the land farthest from the camera waits (its shadows and reflections are not\n"
                               "there) instead of the game running out of memory. Automatic is an eighth of the card's memory."));
  changed |= ImGui::SliderInt("##rtMemory", &options.memoryMegabytes, 0, 4096, options.memoryMegabytes > 0 ? tr("%d MB") : tr("Automatic"));

  ImGui::SeparatorText(tr("Lamps"));
  row(tr("Ray traced lamp shadows"), tr("The nearest lamps (models with a light, like the Lamp) cast shadows, found by a ray from every lit pixel to each of them, against what is within 96 blocks of the\n"
                                 "camera. Without it the light of a lamp goes through walls and under machines."));
  changed |= ImGui::Checkbox(tr("On##rtLamps"), &options.lightShadows);
  if (changed) {
    renderer.setRayTracing(options);
  }

  if (renderer.getRayTracing().shadows || renderer.getRayTracing().reflections || renderer.isTracingLightShadows()) {
    RenderStats const &stats = renderer.getStats();
    ImGui::Spacing();
    ImGui::TextDisabled(tr("%u instances in %u structures (%.1f MB); %u built in the last frame, %u waiting"), stats.rayTracing.instances, stats.rayTracing.geometries,
                        static_cast<double>(stats.rayTracing.bytes) / 1.0e6, stats.rayTracing.built, stats.rayTracing.waiting);
    ImGui::TextDisabled(tr("%.2f ms of the GPU's frame goes to building them"), static_cast<double>(stats.gpuShadowMs));
  }
}

void SettingsWindow::drawAdvancedTab() {
  ImGui::SeparatorText(tr("What is skipped when drawing"));
  hint(tr("What can't be seen is not drawn. The picture is the same; these are for finding out what each saves."));
  drawCullingControls(engine);
  ImGui::SeparatorText(tr("Loading the world"));
  float budget = engine.getStreamingBudget();
  row(tr("Streaming budget"), tr("How much of each frame may go to adding what the worker threads made: less is smoother while moving, more loads faster."));
  if (ImGui::SliderFloat("##streamingBudget", &budget, 0.5f, 10.0f, tr("%.1f ms/frame"))) {
    engine.setStreamingBudget(budget);
  }
  Renderer &renderer = engine.getRenderer();
  ImGui::SeparatorText(tr("Shadow pass"));
  static constexpr std::array<vk::CullModeFlagBits, 3> CULLS = {vk::CullModeFlagBits::eFront, vk::CullModeFlagBits::eBack, vk::CullModeFlagBits::eNone};
  static constexpr std::array<char const *, 3> CULL_LABELS = {"Skip faces turned away from the sun", "Skip faces turned toward the sun", "Draw every face"};
  int cull = 0;
  for (std::size_t i = 0; i < CULLS.size(); ++i) {
    if (CULLS[i] == renderer.getShadowCullMode()) {
      cull = static_cast<int>(i);
    }
  }
  row(tr("Shadow pass culling"), tr("Skipping the faces turned away from the sun halves the shadow pass's triangles without changing the shadow. If the shadows look wrong with one mode, try another."));
  if (combo("##shadowCull", cull, CULL_LABELS.data(), static_cast<int>(CULL_LABELS.size()))) {
    renderer.setShadowCullMode(CULLS[static_cast<std::size_t>(cull)]);
  }
}

void SettingsWindow::drawCullingControls(Engine &engine) {
  bool frustum = engine.isCullingEnabled();
  if (ImGui::Checkbox(engine.getInput().getBindings().labelWithKey(tr("Skip what is outside the view"), Action::FrustumCulling).c_str(), &frustum)) {
    engine.setCullingEnabled(frustum);
  }
  World &world = engine.getWorld();
  // Chunks nothing can be seen into from the camera (closed-off caves, the rock under a hill) are not drawn.
  bool caveCulling = world.isCaveCullingEnabled();
  if (ImGui::Checkbox(tr("Skip chunks that can't be seen (caves)"), &caveCulling)) {
    world.setCaveCulling(caveCulling);
  }
  // A reflection of the water is a picture of the world as the water's plane mirrors it, and the water reads only the part of it that is its own place on the screen:
  // the rest is not drawn (and the chunks that are only in that rest are not culled in).
  bool mirrorCropping = engine.isMirrorCropping();
  if (ImGui::Checkbox(tr("Draw the reflections only where there is water"), &mirrorCropping)) {
    engine.setMirrorCropping(mirrorCropping);
  }
  // The GPU does the culling of the chunks' opaque meshes and makes their draw commands (the CPU then only does what is see-through, the plants and the far terrain).
  bool gpuCulling = world.isGpuCullingEnabled();
  if (ImGui::Checkbox(tr("Cull and draw the chunks on the GPU"), &gpuCulling)) {
    world.setGpuCulling(gpuCulling);
  }
  // Chunks that a recent frame showed hidden behind nearer ground are not drawn either (a chunk that comes out from behind something can take a few frames to appear).
  bool occlusionCulling = world.isOcclusionCullingEnabled();
  if (ImGui::Checkbox(tr("Skip chunks hidden behind the ground"), &occlusionCulling)) {
    world.setOcclusionCulling(occlusionCulling);
  }
  // The far terrain is drawn under the chunks too (it is what shows where chunks aren't ready yet): where the chunks are all there, none of it can be seen, so it is not drawn.
  FarTerrain &farUnderChunks = engine.getFarTerrain();
  bool skipCovered = farUnderChunks.isSkippingCovered();
  if (ImGui::Checkbox(tr("Skip the far terrain under the chunks"), &skipCovered)) {
    farUnderChunks.setSkipCovered(skipCovered);
  }
  // The same for the sun's shadow map: what the sun sees behind nearer ground changes no shadow.
  bool shadowOcclusionCulling = world.isShadowOcclusionCullingEnabled();
  if (ImGui::Checkbox(tr("Leave chunks hidden from the sun out of the shadows"), &shadowOcclusionCulling)) {
    world.setShadowOcclusionCulling(shadowOcclusionCulling);
  }
  // The sun's shadow map is fitted around a bigger area than what is seen: what lies outside the outline of what is seen (along the sun's rays) shadows nothing that is
  // seen, so it is left out of the map.
  bool shadowOutline = world.isShadowOutlineCullingEnabled();
  if (ImGui::Checkbox(tr("Leave out what can't shadow anything seen"), &shadowOutline)) {
    world.setShadowOutlineCulling(shadowOutline);
  }
  // Drawing the nearest chunks first lets the depth test stop what is behind them before it is shaded: same picture, less shading.
  bool nearestFirst = world.isNearestFirstEnabled();
  if (ImGui::Checkbox(tr("Draw the nearest chunks first"), &nearestFirst)) {
    world.setNearestFirst(nearestFirst);
  }
  // The faces of a chunk that look away from the camera (or the sun, or a reflection) are culled after the vertex shader anyway: not sending them saves the GPU about half
  // its triangles, and changes nothing on the screen.
  bool directionCulling = world.isDirectionCullingEnabled();
  if (ImGui::Checkbox(tr("Leave out the faces that look away"), &directionCulling)) {
    world.setDirectionCulling(directionCulling);
  }
  if (directionCulling) {
    // Each stretch of a chunk's faces that is drawn is a draw command; a small group between two that are drawn is drawn too.
    int gap = static_cast<int>(world.getDirectionRunGap());
    if (ImGui::SliderInt(tr("Join runs across gaps under"), &gap, 0, 4096, tr("%d indices"))) {
      world.setDirectionRunGap(static_cast<uint32_t>(gap));
    }
  }
}
