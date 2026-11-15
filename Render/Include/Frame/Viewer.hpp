#pragma once

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include <vulkan/vulkan_raii.hpp>

#include "App/Application.hpp"
#include "Assets/AssetResources.hpp"
#include "Debug/DebugWindows.hpp"
#include "Events/Subscription.hpp"
#include "Frame/FrameInput.hpp"
#include "Graph/Execute.hpp"
#include "Graph/Graph.hpp"
#include "RHI/Bindless.hpp"
#include "RHI/Device.hpp"
#include "RHI/Frames.hpp"
#include "RHI/Instance.hpp"
#include "RHI/Pipelines.hpp"
#include "RHI/RenderCvars.hpp"
#include "RHI/Swapchain.hpp"
#include "RHI/Timestamps.hpp"
#include "RHI/Upload.hpp"
#include "RHI/Validation.hpp"
#include "Shaders/ShaderBinary.hpp"
#include "UI/Context.hpp"
#include "UI/ImGuiRenderer.hpp"
#include "Window/Window.hpp"

/**
 * @file
 * The windowed frame loop and its owner (Docs/adr/012-input-ui-and-gpu-timing.md, section G). The loop was `runWindowed` in `Game/main.cpp`;
 * it is per-frame orchestration, so it is a class in the layer that has what it needs, and a program gives it the one thing that is its own:
 * the function that fills the frame's render graph.
 */
namespace frame {

class Viewer;

/** @brief Where the loop stands, for the hooks (and what a scripted run counts its schedule in). A hook may change it. */
struct LoopState {
  /** Frames drawn and presented. */
  std::uint64_t drawn = 0;
  /** Frames not drawn: a minimized window, an out-of-date swapchain. */
  std::uint64_t skipped = 0;
};

struct ViewerOptions {
  window::WindowOptions window;
  /**
   * Load the validation layer and its synchronization checks whatever the cvars say, and refuse to start when the layer cannot be loaded: a
   * scripted run passes when the layer said nothing, which means something only if the layer is there (`--stress`).
   */
  bool requireValidation = false;
  /**
   * The UI (ADR 012, sections D and E): ImGui's context with its layout file in the state folder, its renderer as the last pass of every
   * frame and the debug windows. It needs the engine's `shaders/ui.slang` in the file system (`app::Options::engineDirectory`); without it the
   * viewer says so on the log and runs without a UI.
   */
  bool ui = true;
  /** Show the Frame, Render graph and Console windows from the first frame (the action `debug.windows`, F1, shows and hides them). */
  bool showDebugWindows = false;
};

/** @brief What a run of the loop did, for its last log line and for the exit code of a scripted run. */
struct RunSummary {
  std::uint64_t drawn = 0;
  std::uint64_t skipped = 0;
  double seconds = 0.0;
  /** The CPU's milliseconds for a frame, from after the swapchain's `prepare` to after the present. */
  double cpuMilliseconds = 0.0;
  std::uint64_t swapchainsMade = 0;
  /** Warnings and errors the validation layer wrote during the run. */
  std::uint64_t validationMessages = 0;
  bool validationEnabled = false;
};

struct ViewerHooks {
  /** What the program draws: adds its passes to the frame's graph. Required. */
  FrameFunction draw;
  /**
   * The program's own widgets: ImGui calls, made once a frame between the start of the UI frame and its end, after the debug windows. Only
   * called for a frame that is drawn and only when the viewer has a UI. Optional.
   */
  std::function<void()> widgets;
  /** Called every turn of the loop after the window was polled and the application ticked, before the swapchain is prepared. Optional. */
  std::function<void(Viewer &, LoopState &)> beforeFrame;
  /** Called after a frame was skipped because the window has no area (not for a swapchain that was out of date), after `skipped` counted it. Optional. */
  std::function<void(Viewer &, LoopState &)> afterSkip;
};

/**
 * @brief Owns the window, the Vulkan instance, the surface, the device, the swapchain, the frame loop and the render graph's executor, the
 * services that passes need (the bindless set, the uploader, the pipeline library and the shaders as resources) and the UI, and runs frames:
 * poll the window, tick the application (which opens the input frame and delivers the events), prepare the swapchain, begin a frame, acquire an
 * image, build the UI's widgets, let the program fill the graph, add the UI's pass last, record, submit, present.
 *
 * The first `run` logs the graph's plan on the first frame. The console command `render graph [text | dot]` shows the last frame's plan.
 * One thread: the one that made the application. A frame is never begun for a window with no area.
 */
class Viewer {
public:
  /**
   * @brief Open the window and make the graphics. The reason for a failure is a sentence (and a line on the log).
   * @param application Outlives the viewer; its bus carries the window's events, its memory tracker counts the GPU heaps, its console gets the
   * `render` command, its asset database holds the shaders (add `shaders::SlangImporter` and scan before this).
   * @param render The graphics cvars, read now.
   */
  static std::expected<std::unique_ptr<Viewer>, std::string> create(app::Application &application, rhi::RenderCvars const &render,
                                                                    ViewerOptions const &options);

  ~Viewer();
  Viewer(Viewer const &) = delete;
  Viewer &operator=(Viewer const &) = delete;

  /**
   * @brief Run frames until the window is asked to close or `maxFrames` have been drawn (0: no limit).
   * @return What happened. The graphics are waited for before it returns.
   */
  RunSummary run(ViewerHooks const &hooks, std::uint64_t maxFrames);

  window::Window &window() noexcept { return *window_; }
  rhi::Instance &instance() noexcept { return *instance_; }
  rhi::Device &device() noexcept { return *device_; }
  rhi::Swapchain &swapchain() noexcept { return *swapchain_; }
  rhi::FrameLoop &frames() noexcept { return *loop_; }
  rhi::graph::Executor &executor() noexcept { return *executor_; }
  app::Application &application() noexcept { return application_; }

  /** @name What the program's passes need. @{ */
  rhi::BindlessSet &bindless() noexcept { return *bindless_; }
  rhi::Uploader &uploader() noexcept { return *uploader_; }
  rhi::PipelineLibrary &pipelines() noexcept { return *pipelines_; }
  /** @brief The GPU's timestamps; null when the queue has none. */
  rhi::TimestampPool *timestamps() noexcept { return timestamps_.get(); }
  assets::AssetResources<shaders::ShaderBinary> &shaders() noexcept { return *shaders_; }
  /** @} */

  /** @brief Whether there is a UI (the option, and the engine's UI shader being in the file system). */
  bool hasUi() const noexcept { return context_ != nullptr; }
  /** @brief The debug windows, or null when there is no UI. */
  debugui::DebugWindows *debugWindows() noexcept { return debug_.get(); }

private:
  Viewer(app::Application &application, rhi::RenderCvars const &render) : application_(application), render_(render) {}

  /**
   * Build this frame's widgets and the draw data (when there is a UI); returns what the UI pass is to draw, or null. It reads the plan of the
   * frame before this one, which is still in `graph_`: `recordFrame` clears it after.
   */
  ImDrawData *buildUi(ViewerHooks const &hooks, double deltaSeconds, LoopState const &state);

  app::Application &application_;
  rhi::RenderCvars const &render_;

  // Members are destroyed in reverse order: the UI goes first, then the graph and the executor (they hold images), the services, the frame
  // loop (it waits for the GPU), the swapchain, the device, the surface, the instance and the window last.
  std::unique_ptr<window::Window> window_;
  std::unique_ptr<rhi::Instance> instance_;
  std::optional<vk::raii::SurfaceKHR> surface_;
  std::unique_ptr<rhi::Device> device_;
  std::unique_ptr<rhi::Swapchain> swapchain_;
  std::unique_ptr<rhi::FrameLoop> loop_;
  std::unique_ptr<rhi::BindlessSet> bindless_;
  std::unique_ptr<rhi::Uploader> uploader_;
  std::unique_ptr<assets::AssetResources<shaders::ShaderBinary>> shaders_;
  std::unique_ptr<rhi::PipelineLibrary> pipelines_;
  /** Null when the queue cannot write timestamps; the executor holds a pointer to it, so it is declared before the executor (destroyed after it). */
  std::unique_ptr<rhi::TimestampPool> timestamps_;
  std::unique_ptr<rhi::graph::Executor> executor_;
  rhi::graph::Graph graph_;
  /** What the console's `render` command reads; it outlives the viewer's graph and is emptied by the destructor. */
  std::shared_ptr<rhi::graph::Graph const *> shownGraph_ = std::make_shared<rhi::graph::Graph const *>(nullptr);
  // The ImGui context outlives its renderer, which outlives nothing that it holds slots of.
  std::unique_ptr<ui::Context> context_;
  std::unique_ptr<ui::ImGuiRenderer> uiRenderer_;
  std::unique_ptr<debugui::DebugWindows> debug_;
  /** What the UI pass drew in the last frame, for the Frame window; the pass fills it while the frame is recorded. */
  ui::UiStats uiStats_;
  /** Where the validation layer's counts stood when `run` began, a smoothed frame time for the frames-per-second line, and the last frame's CPU time. */
  rhi::ValidationCounts validationBefore_;
  double smoothedDelta_ = 0.0;
  std::uint64_t lastGpuFrame_ = 0;
  double lastCpuMilliseconds_ = 0.0;
  // What the window tells the engine arrives on the bus; a debug line each shows that the path works end to end.
  events::Subscription onResized_;
  events::Subscription onIconified_;
};

} // namespace frame
