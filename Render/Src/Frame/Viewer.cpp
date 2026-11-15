#include "Frame/Viewer.hpp"

#include <chrono>
#include <span>
#include <utility>
#include <vector>

#include "Assert/Assert.hpp"
#include "Graph/GraphCommand.hpp"
#include "Logging/Log.hpp"
#include "Profiler/Profiler.hpp"
#include "RHI/Validation.hpp"

namespace frame {

namespace {

logging::Channel const channel{"frame"};

double secondsBetween(std::chrono::steady_clock::time_point from, std::chrono::steady_clock::time_point to) {
  return std::chrono::duration<double>(to - from).count();
}

} // namespace

std::expected<std::unique_ptr<Viewer>, std::string> Viewer::create(app::Application &application, rhi::RenderCvars const &render,
                                                                   ViewerOptions const &options) {
  std::unique_ptr<Viewer> viewer(new Viewer(application, render));

  auto window = window::Window::create(options.window, &application.bus());
  if (!window) {
    logging::error(channel, "{}", window.error());
    return std::unexpected(std::move(window.error()));
  }
  viewer->window_ = std::move(*window);

  std::vector<char const *> const extensions = window::Window::requiredInstanceExtensions();
  rhi::InstanceOptions instanceOptions;
  instanceOptions.application = application.options().application;
  // A scripted run passes when the layer said nothing, which means something only if the layer is there: `requireValidation` turns it on
  // whatever the cvar says (a Release build has it off) and fails if the machine cannot load it. It asks for the layer's synchronization
  // validation too (`render.sync_validation`), so a hazard between two commands fails the run as well.
  instanceOptions.validation = render.validation.get() || options.requireValidation;
  instanceOptions.syncValidation = render.syncValidation.get() || options.requireValidation;
  instanceOptions.extensions = extensions;
  auto instance = rhi::Instance::create(instanceOptions);
  if (!instance) {
    logging::error(channel, "{}", instance.error());
    return std::unexpected(std::move(instance.error()));
  }
  viewer->instance_ = std::move(*instance);
  if (options.requireValidation && !viewer->instance_->validationEnabled()) {
    std::string message =
        "the run checks that the validation layer is silent, and it could not be loaded (install the Vulkan SDK): a run without it would pass for nothing";
    logging::error(channel, "{}", message);
    return std::unexpected(std::move(message));
  }

  auto surface = viewer->window_->createSurface(*viewer->instance_);
  if (!surface) {
    logging::error(channel, "{}", surface.error());
    return std::unexpected(std::move(surface.error()));
  }
  viewer->surface_.emplace(std::move(*surface));

  rhi::DeviceOptions deviceOptions;
  deviceOptions.surface = **viewer->surface_;
  deviceOptions.preferredGpu = render.gpu.get();
  deviceOptions.tracker = &application.memory();
  auto device = rhi::Device::create(*viewer->instance_, deviceOptions);
  if (!device) {
    logging::error(channel, "{}", device.error());
    return std::unexpected(std::move(device.error()));
  }
  viewer->device_ = std::move(*device);

  auto const [width, height] = viewer->window_->framebufferSize();
  auto swapchain = rhi::Swapchain::create(*viewer->device_, **viewer->surface_, render.presentMode.get(), width, height);
  if (!swapchain) {
    logging::error(channel, "{}", swapchain.error());
    return std::unexpected(std::move(swapchain.error()));
  }
  viewer->swapchain_ = std::move(*swapchain);

  viewer->loop_ = std::make_unique<rhi::FrameLoop>(*viewer->device_, render.framesInFlight.get());

  // What the passes need: the bindless set, the uploader, the shaders as resources of the asset database and the pipelines built from them.
  auto bindless = rhi::BindlessSet::create(*viewer->device_, {.maxTextures = render.maxTextures.get(), .anisotropy = render.anisotropy.get()});
  if (!bindless) {
    logging::error(channel, "{}", bindless.error());
    return std::unexpected(std::move(bindless.error()));
  }
  viewer->bindless_ = std::move(*bindless);
  auto uploader = rhi::Uploader::create(*viewer->device_, {.stagingBytes = vk::DeviceSize{render.stagingMb.get()} << 20,
                                                           .budgetBytes = vk::DeviceSize{render.uploadBudgetMb.get()} << 20});
  if (!uploader) {
    logging::error(channel, "{}", uploader.error());
    return std::unexpected(std::move(uploader.error()));
  }
  viewer->uploader_ = std::move(*uploader);
  viewer->shaders_ = std::make_unique<assets::AssetResources<shaders::ShaderBinary>>(application.assets(), application.bus(), shaders::shaderDecoder());
  auto pipelines = rhi::PipelineLibrary::create(*viewer->device_, viewer->bindless_->pipelineLayout(), application.jobs(), *viewer->shaders_,
                                                {.cacheFile = application.stateDirectory() / "cache" / "pipelines.bin"});
  if (!pipelines) {
    logging::error(channel, "{}", pipelines.error());
    return std::unexpected(std::move(pipelines.error()));
  }
  viewer->pipelines_ = std::move(*pipelines);
  // The GPU's timestamps: a queue that cannot write them is no reason to refuse to run, only a line on the log and no GPU time.
  auto timestamps = rhi::TimestampPool::create(*viewer->device_, {.framesInFlight = render.framesInFlight.get()});
  if (timestamps) {
    viewer->timestamps_ = std::move(*timestamps);
    viewer->timestamps_->setEnabled(render.gpuTiming.get());
    logging::info(channel, "GPU timing: {} valid bits, {} ns a tick, {}", viewer->device_->caps().timestampValidBits,
                  viewer->device_->caps().timestampPeriod,
                  viewer->device_->caps().calibratedTimestamps ? "calibrated against the profiler's clock" : "uncalibrated (frames are placed by when they were recorded)");
  } else {
    logging::warning(channel, "no GPU timing: {}", timestamps.error());
  }
  viewer->executor_ = std::make_unique<rhi::graph::Executor>(
      *viewer->device_, viewer->bindless_.get(),
      rhi::graph::ExecutorOptions{.framesInFlight = render.framesInFlight.get(),
                                  .keepFrames = render.transientKeepFrames.get(),
                                  .timestamps = viewer->timestamps_.get()});

  if (options.ui) {
    if (!application.files().exists("shaders/ui.slang")) {
      logging::warning(channel, "the UI's shader shaders/ui.slang is not in the file system (the engine's resources are mounted by app::Options::engineDirectory): no UI");
    } else {
      ui::ContextOptions contextOptions;
      contextOptions.layoutFile = application.stateDirectory() / "imgui.ini";
      contextOptions.window = viewer->window_->handle();
      viewer->context_ = ui::Context::create(contextOptions);
      if (viewer->context_) {
        auto renderer = ui::ImGuiRenderer::create(*viewer->device_, *viewer->bindless_, *viewer->pipelines_, *viewer->uploader_,
                                                  viewer->loop_->framesInFlight(), {});
        if (renderer) {
          viewer->uiRenderer_ = std::move(*renderer);
          viewer->debug_ = std::make_unique<debugui::DebugWindows>(application);
          viewer->debug_->setVisible(options.showDebugWindows);
        } else {
          logging::error(channel, "no UI: {}", renderer.error());
          viewer->context_.reset();
        }
      }
    }
  }

  // `render graph` shows the last frame's plan; the console outlives this viewer's graph, so it reads it through a pointer that the
  // destructor takes away.
  *viewer->shownGraph_ = &viewer->graph_;
  application.console().addCommand("render", rhi::graph::renderUsage, "Show the render graph of the last frame, as text or as Graphviz.",
                                   [shown = viewer->shownGraph_](std::span<std::string const> arguments) {
                                     rhi::graph::Graph const *const graph = *shown;
                                     return rhi::graph::renderCommand(arguments, graph != nullptr && graph->compiled() ? &graph->plan() : nullptr);
                                   });

  viewer->onResized_ = application.bus().subscribe<window::Resized>(
      [](window::Resized const &event) { logging::debug(channel, "framebuffer {}x{}", event.width, event.height); });
  viewer->onIconified_ = application.bus().subscribe<window::Iconified>(
      [](window::Iconified const &event) { logging::debug(channel, "{}", event.iconified ? "minimized" : "restored"); });
  return viewer;
}

Viewer::~Viewer() {
  *shownGraph_ = nullptr;
  if (loop_) {
    loop_->waitIdle();
  }
}

ImDrawData *Viewer::buildUi(ViewerHooks const &hooks, double deltaSeconds, LoopState const &state) {
  if (context_ == nullptr) {
    return nullptr;
  }
  smoothedDelta_ = smoothedDelta_ == 0.0 ? deltaSeconds : smoothedDelta_ * 0.95 + deltaSeconds * 0.05;
  auto const [width, height] = window_->framebufferSize();
  context_->newFrame(ImVec2(static_cast<float>(width), static_cast<float>(height)), static_cast<float>(deltaSeconds), &application_.input());

  debugui::FrameWindowData data;
  rhi::GpuFrameTimes const *const gpu = timestamps_ != nullptr ? timestamps_->latest() : nullptr;
  if (gpu != nullptr && timestamps_->enabled()) {
    data.gpuMilliseconds = gpu->milliseconds;
    if (gpu->frame != lastGpuFrame_) {
      lastGpuFrame_ = gpu->frame;
      debug_->gpuHistory().push(static_cast<float>(gpu->milliseconds));
    }
  }
  data.cpuHistory = &debug_->cpuHistory();
  data.gpuHistory = &debug_->gpuHistory();
  data.framesPerSecond = smoothedDelta_ > 0.0 ? 1.0 / smoothedDelta_ : 0.0;
  data.cpuMilliseconds = lastCpuMilliseconds_;
  data.presentMode = vk::to_string(swapchain_->presentMode());
  data.framesInFlight = loop_->framesInFlight();
  data.pool = executor_->pool().stats();
  data.execute = executor_->lastStats();
  data.ui = uiStats_;
  data.framesDrawn = state.drawn;
  data.framesSkipped = state.skipped;
  data.validationMessages = rhi::validationCounts().total() - validationBefore_.total();
  // The plan of the frame before this one: `recordFrame` clears the graph when it starts this frame's.
  debug_->draw(application_.input(), data, graph_.compiled() ? &graph_.plan() : nullptr,
               [this](std::string const &pass) -> std::optional<double> {
                 return timestamps_ != nullptr && timestamps_->enabled() ? timestamps_->passMilliseconds(pass) : std::nullopt;
               });
  if (hooks.widgets) {
    hooks.widgets();
  }
  context_->render();
  ImDrawData *const drawData = context_->drawData();
  uiRenderer_->updateTextures(*drawData);
  return drawData;
}

RunSummary Viewer::run(ViewerHooks const &hooks, std::uint64_t maxFrames) {
  ENGINE_CHECK(static_cast<bool>(hooks.draw), "a viewer needs a function that draws the frame");
  validationBefore_ = rhi::validationCounts();
  rhi::ValidationCounts const validationBefore = validationBefore_;
  LoopState state;
  // The UI's pass goes last, after the program's: one function for the whole run, so that no frame makes a closure.
  ImDrawData *pendingUi = nullptr;
  FrameFunction const fill = [this, &hooks, &pendingUi](FrameInput const &given) {
    hooks.draw(given);
    if (pendingUi != nullptr) {
      uiRenderer_->addUi(given.graph, given.backbuffer, given.format, pendingUi, &uiStats_);
    }
  };
  auto const start = std::chrono::steady_clock::now();
  auto previousFrame = start;
  std::chrono::nanoseconds cpuTime{0};

  while (!window_->shouldClose() && (maxFrames == 0 || state.drawn < maxFrames)) {
    window_->pollEvents();
    application_.tick(); // installs finished imports, opens the input frame and delivers the window's events
    if (hooks.beforeFrame) {
      hooks.beforeFrame(*this, state);
    }

    auto const [framebufferWidth, framebufferHeight] = window_->framebufferSize();
    if (swapchain_->prepare(framebufferWidth, framebufferHeight, render_.presentMode.get()) == rhi::SwapchainAction::Skip) {
      ++state.skipped;
      if (hooks.afterSkip) {
        hooks.afterSkip(*this, state);
      }
      window_->waitEvents(0.01);
      continue;
    }

    auto const frameStart = std::chrono::steady_clock::now();
    rhi::Frame frame = loop_->begin();
    uploader_->collect(loop_->completed());
    pipelines_->update();
    if (timestamps_ != nullptr) {
      // Off by default (its cost is measured in ADR 012): on for whoever looks, which is the debug windows and the profiler's capture.
      timestamps_->setEnabled(render_.gpuTiming.get() || profiler::enabled() || (debug_ != nullptr && debug_->visible()));
    }
    std::optional<rhi::Swapchain::Target> target = swapchain_->acquire(frame.imageAvailable);
    if (!target) {
      loop_->skip(frame);
      ++state.skipped;
      continue;
    }

    Target drawTarget;
    drawTarget.image = target->image;
    drawTarget.view = target->view;
    drawTarget.format = swapchain_->format();
    drawTarget.extent = swapchain_->extent();
    drawTarget.startsIn = std::nullopt; // an acquired image has no contents
    drawTarget.endsIn = rhi::graph::Usage::Present;
    double const seconds = secondsBetween(start, frameStart);
    double const delta = state.drawn == 0 ? 0.0 : secondsBetween(previousFrame, frameStart);
    previousFrame = frameStart;

    pendingUi = buildUi(hooks, delta, state);
    Recorded const recorded =
        recordFrame(*executor_, graph_, frame, drawTarget, state.drawn, seconds, delta, application_.input(), fill, uploader_.get());
    if (state.drawn == 0 && recorded.stats.recorded) {
      logging::info(channel, "the render graph of the first frame:\n{}", application_.console().execute("render graph").text);
    }
    // A graph with a problem is a mistake of the program, said on the log, and not a frame to skip (the acquire's semaphore is already
    // signalled, and only a submit that waits on it can give it back).
    ENGINE_CHECK(recorded.stats.recorded, "the frame's render graph has a problem: the log says which pass and what");
    rhi::SubmitSync sync;
    sync.wait = frame.imageAvailable;
    // The semaphore of the acquire must be waited at the stage that first uses the image, which the plan knows.
    sync.waitStage = recorded.backbufferFirstStage;
    sync.signal = target->renderFinished;
    loop_->submit(frame, sync);
    swapchain_->present(*target);
    auto const frameTime = std::chrono::steady_clock::now() - frameStart;
    cpuTime += frameTime;
    lastCpuMilliseconds_ = std::chrono::duration<double, std::milli>(frameTime).count();
    if (debug_) {
      debug_->cpuHistory().push(static_cast<float>(lastCpuMilliseconds_));
    }
    ++state.drawn;
  }

  loop_->waitIdle();
  RunSummary summary;
  summary.drawn = state.drawn;
  summary.skipped = state.skipped;
  summary.seconds = secondsBetween(start, std::chrono::steady_clock::now());
  summary.cpuMilliseconds = state.drawn == 0 ? 0.0 : std::chrono::duration<double, std::milli>(cpuTime).count() / static_cast<double>(state.drawn);
  summary.swapchainsMade = swapchain_->generation();
  summary.validationMessages = rhi::validationCounts().total() - validationBefore.total();
  summary.validationEnabled = instance_->validationEnabled();
  return summary;
}

} // namespace frame
