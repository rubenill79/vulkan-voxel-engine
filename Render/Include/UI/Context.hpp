#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

#include <imgui.h>

#include "Input/InputState.hpp"

struct GLFWwindow;

/**
 * @file
 * Dear ImGui's context and platform side (Docs/adr/012-input-ui-and-gpu-timing.md, section D): the context, its layout file in the state
 * folder, docking, and (when there is a window) the GLFW platform backend that feeds the keyboard and the mouse to it. Drawing is
 * `ImGuiRenderer`'s. The engine's own `InputState` is told what the UI wants (`setUiCapture`) once a frame, so the game leaves the keyboard or
 * the mouse alone while a text box or a panel has it.
 */
namespace ui {

struct ContextOptions {
  /** The layout file (`imgui.ini`): read at the start and written, through a temporary file renamed over it, when ImGui says its layout changed. Empty: none. */
  std::filesystem::path layoutFile;
  /** The window whose events the GLFW backend takes; null for a headless context (tests), which is told its size and the time by `newFrame`. */
  GLFWwindow *window = nullptr;
};

/**
 * @brief Owns the ImGui context for its life and makes it current. One at a time (ImGui's own limit here: the engine uses one context).
 * Destroy it after the `ImGuiRenderer` made for it.
 */
class Context {
public:
  static std::unique_ptr<Context> create(ContextOptions const &options);

  ~Context();
  Context(Context const &) = delete;
  Context &operator=(Context const &) = delete;

  /**
   * @brief Begin the UI frame: the platform backend reads the window (its size, the cursor, the time), a headless context takes `size` and
   * `deltaSeconds`. Then `input` is told whether the UI wants the keyboard and the mouse, as of the last frame's widgets (ImGui decides during
   * the frame it builds, so the game sees the answer of the frame before: the usual one frame of latency, and the same as ImGui's own).
   */
  void newFrame(ImVec2 size, float deltaSeconds, input::InputState *input);

  /** @brief End the frame's widgets and make the draw data (`ImGui::Render`); writes the layout file when it changed. */
  void render();

  /** @brief The draw data of the last `render`; valid until the next `newFrame`. */
  ImDrawData *drawData() const { return ImGui::GetDrawData(); }

  bool wantsKeyboard() const;
  bool wantsMouse() const;

private:
  explicit Context(ContextOptions options) : options_(std::move(options)) {}

  void saveLayout();

  ContextOptions options_;
  ImGuiContext *context_ = nullptr;
  bool platformStarted_ = false;
  /** The layout text kept for ImGui while it holds a pointer to it (`io.IniFilename` is null: the file is read and written here). */
  std::string layoutText_;
};

} // namespace ui
