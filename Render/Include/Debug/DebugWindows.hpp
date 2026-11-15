#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "App/Application.hpp"
#include "Graph/Execute.hpp"
#include "Graph/Graph.hpp"
#include "Input/Actions.hpp"
#include "Input/InputState.hpp"
#include "Logging/Log.hpp"
#include "UI/ImGuiRenderer.hpp"

/**
 * @file
 * The three debug windows (Docs/adr/012-input-ui-and-gpu-timing.md, section E): **Frame**, **Render graph** and **Console**, each a function of
 * data that exists, toggled together by the action `debug.windows` (F1). Nothing here is a game's UI, and the editor (phase 3) is its own record.
 */
namespace debugui {

/** @brief The action that shows and hides the debug windows, with its default binding. */
inline constexpr char const *toggleAction = "debug.windows";

/** @brief The last `capacity` values of a number that is read once a frame, oldest first once read out. Pure. */
class FrameHistory {
public:
  explicit FrameHistory(std::size_t capacity = 240);

  void push(float value);
  /** @brief How many values are kept (at most `capacity`). */
  std::size_t size() const noexcept { return count_; }
  std::size_t capacity() const noexcept { return values_.size(); }
  /** @brief The kept values, the oldest first. */
  std::vector<float> ordered() const;
  /** @brief The largest and the mean of the kept values; 0 when there are none. */
  float maximum() const noexcept;
  float average() const noexcept;
  void clear() noexcept;

private:
  std::vector<float> values_;
  std::size_t next_ = 0;
  std::size_t count_ = 0;
};

/** @brief What the Frame window shows: numbers the viewer and the renderer already have. */
struct FrameWindowData {
  FrameHistory const *cpuHistory = nullptr;
  FrameHistory const *gpuHistory = nullptr;
  double framesPerSecond = 0.0;
  /** The CPU's milliseconds for the last frame (the frame loop's, from `prepare` to the present). */
  double cpuMilliseconds = 0.0;
  /** The GPU's, from the timestamps; negative when they are not measured (the cvar is off, or the device has none). */
  double gpuMilliseconds = -1.0;
  std::string presentMode;
  std::uint32_t framesInFlight = 0;
  rhi::graph::TransientPoolStats pool;
  rhi::graph::ExecuteStats execute;
  ui::UiStats ui;
  std::uint64_t framesDrawn = 0;
  std::uint64_t framesSkipped = 0;
  std::uint64_t validationMessages = 0;
};

/** @brief The text of the rows of the Frame window, for the tests (the widgets draw the same). */
std::vector<std::string> frameWindowLines(FrameWindowData const &data);

/** @brief The text of a barrier of a plan: `<from stages> / <from access> -> <to stages> / <to access>, <old layout> -> <new layout>`. Pure. */
std::string describeBarrier(rhi::graph::Barrier const &barrier);

/** @brief The GPU's milliseconds for a pass by name, or nothing when it is not measured. */
using PassTimes = std::function<std::optional<double>(std::string const &pass)>;

/**
 * @brief The debug windows and the state they keep (the history, the console's line and its history). Make one after the application and the
 * UI context; `draw` once a frame between `Context::newFrame` and `Context::render`.
 */
class DebugWindows {
public:
  /** @brief Registers the action `debug.windows` (F1) on the application's action map. */
  explicit DebugWindows(app::Application &application);

  /** @brief Show or hide all three; the viewer's `--debug-ui` starts them shown. */
  void setVisible(bool visible) noexcept { visible_ = visible; }
  bool visible() const noexcept { return visible_; }

  /**
   * @brief Draw the windows for this frame (nothing when hidden, apart from reading the action). `plan` is the last compiled plan or null.
   * @param input This frame's input, read for the toggle action.
   */
  void draw(input::InputState const &input, FrameWindowData const &frame, rhi::graph::Plan const *plan, PassTimes const &gpuTimes);

  FrameHistory &cpuHistory() noexcept { return cpuHistory_; }
  FrameHistory &gpuHistory() noexcept { return gpuHistory_; }

private:
  void drawFrameWindow(FrameWindowData const &frame);
  void drawGraphWindow(rhi::graph::Plan const *plan, PassTimes const &gpuTimes);
  void drawConsoleWindow();
  void runConsoleLine();

  app::Application &application_;
  input::ActionId toggle_;
  bool visible_ = false;
  bool showFrame_ = true;
  bool showGraph_ = true;
  bool showConsole_ = true;

  FrameHistory cpuHistory_;
  FrameHistory gpuHistory_;

  // The console's state.
  std::array<char, 512> line_{};
  std::vector<std::string> commandHistory_;
  int historyPosition_ = -1;
  std::vector<std::pair<bool, std::string>> output_; // an echoed command (true) or its result (false: error text is marked in the string)
  std::array<char, 64> filter_{};
  bool autoScroll_ = true;
  bool focusInput_ = false;
};

} // namespace debugui
