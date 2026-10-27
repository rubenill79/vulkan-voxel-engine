// The entry point. Headless by default: it starts the engine's low-level pieces (the log, the crash handler, the cvars, the job
// system, the file system) through `app::Application` and, with `--console`, reads commands from standard input. With `--window`
// it also opens a window, makes the graphics device and the swapchain (Docs/adr/009-graphics-foundation.md) and runs frames
// that clear the window; `--frames N` stops after N of them and `--stress` scripts the resizes, minimizes and present-mode
// changes that the exit check of ADR 009 asks for, then fails the run if the validation layer said anything.

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "App/Application.hpp"
#include "App/CommandLine.hpp"
#include "Assets/Importers.hpp"
#include "Logging/Log.hpp"
#include "Models/GltfImporter.hpp"
#include "RHI/Barriers.hpp"
#include "RHI/Device.hpp"
#include "RHI/Frames.hpp"
#include "RHI/Instance.hpp"
#include "RHI/RenderCvars.hpp"
#include "RHI/Swapchain.hpp"
#include "RHI/Validation.hpp"
#include "Shaders/SlangImporter.hpp"
#include "Textures/TextureImporter.hpp"
#include "Window/Window.hpp"

namespace {

logging::Channel const channel{"game"};

/** The options that only this program has; the rest are `app::parseCommandLine`'s. */
struct GameArguments {
  /** `--window`: open a window and run frames. */
  bool window = false;
  /** `--frames N`: stop after N frames drawn; 0 runs until the window is closed. */
  std::uint64_t frames = 0;
  /** `--stress`: resize, minimize and change the present mode on a schedule while the frames run. */
  bool stress = false;
};

/** Take this program's options out of the arguments and leave the others; the error is a sentence for the user. */
std::expected<GameArguments, std::string> takeGameArguments(std::vector<std::string> &arguments) {
  GameArguments result;
  std::vector<std::string> rest;
  for (std::size_t i = 0; i < arguments.size(); ++i) {
    std::string const &argument = arguments[i];
    if (argument == "--window") {
      result.window = true;
    } else if (argument == "--stress") {
      result.stress = true;
    } else if (argument == "--frames" || argument.starts_with("--frames=")) {
      std::string value;
      if (argument == "--frames") {
        if (i + 1 >= arguments.size()) {
          return std::unexpected("--frames needs a number");
        }
        value = arguments[++i];
      } else {
        value = argument.substr(9);
      }
      char *end = nullptr;
      unsigned long long const parsed = std::strtoull(value.c_str(), &end, 10);
      if (value.empty() || end == nullptr || *end != '\0') {
        return std::unexpected("--frames needs a whole number, not '" + value + "'");
      }
      result.frames = parsed;
    } else {
      rest.push_back(argument);
    }
  }
  arguments = std::move(rest);
  return result;
}

/**
 * Frames of a window: the swapchain, the frame loop and a clear colour that moves. Returns the exit code: 0, or 1 if the
 * graphics could not start or the validation layer said something.
 */
int runWindowed(app::Application &application, rhi::RenderCvars const &render, GameArguments const &game) {
  window::WindowOptions windowOptions;
  auto window = window::Window::create(windowOptions, &application.bus());
  if (!window) {
    logging::error(channel, "{}", window.error());
    return 1;
  }

  std::vector<char const *> const extensions = window::Window::requiredInstanceExtensions();
  rhi::InstanceOptions instanceOptions;
  instanceOptions.application = application.options().application;
  // A scripted run passes when the layer said nothing, which means something only if the layer is there: --stress turns it on
  // whatever the cvar says (a Release build has it off) and fails if the machine cannot load it.
  instanceOptions.validation = render.validation.get() || game.stress;
  instanceOptions.extensions = extensions;
  auto instance = rhi::Instance::create(instanceOptions);
  if (!instance) {
    logging::error(channel, "{}", instance.error());
    return 1;
  }
  if (game.stress && !(*instance)->validationEnabled()) {
    logging::error(channel, "--stress checks that the validation layer is silent, and it could not be loaded (install the Vulkan SDK): a run without it would pass for nothing");
    return 1;
  }
  auto surface = (*window)->createSurface(**instance);
  if (!surface) {
    logging::error(channel, "{}", surface.error());
    return 1;
  }
  rhi::DeviceOptions deviceOptions;
  deviceOptions.surface = **surface;
  deviceOptions.preferredGpu = render.gpu.get();
  deviceOptions.tracker = &application.memory();
  auto device = rhi::Device::create(**instance, deviceOptions);
  if (!device) {
    logging::error(channel, "{}", device.error());
    return 1;
  }
  auto const [width, height] = (*window)->framebufferSize();
  auto swapchain = rhi::Swapchain::create(**device, **surface, render.presentMode.get(), width, height);
  if (!swapchain) {
    logging::error(channel, "{}", swapchain.error());
    return 1;
  }
  rhi::FrameLoop loop(**device, render.framesInFlight.get());

  // What the window tells the engine arrives on the bus; a line each shows the path works end to end.
  events::Subscription const onResized = application.bus().subscribe<window::Resized>(
      [](window::Resized const &event) { logging::debug(channel, "framebuffer {}x{}", event.width, event.height); });
  events::Subscription const onIconified = application.bus().subscribe<window::Iconified>(
      [](window::Iconified const &event) { logging::debug(channel, "{}", event.iconified ? "minimized" : "restored"); });

  rhi::ValidationCounts const validationBefore = rhi::validationCounts();
  std::uint64_t drawn = 0;
  std::uint64_t skipped = 0;
  bool minimized = false;
  auto const start = std::chrono::steady_clock::now();
  std::chrono::nanoseconds cpuTime{0};

  static constexpr std::array<std::pair<std::uint32_t, std::uint32_t>, 4> sizes{{{800, 600}, {1280, 720}, {1920, 1080}, {640, 360}}};
  static constexpr std::array<char const *, 3> modes{"Fifo", "Mailbox", "Immediate"};

  while (!(*window)->shouldClose() && (game.frames == 0 || drawn < game.frames)) {
    (*window)->pollEvents();
    application.tick(); // installs finished imports and delivers the window's events

    if (game.stress && !minimized && drawn > 0) {
      if (drawn % 500 == 0) {
        auto const [w, h] = sizes[(drawn / 500) % sizes.size()];
        (*window)->setSize(w, h);
      }
      if (drawn % 3000 == 0) {
        application.console().execute(std::string("render.present_mode ") + modes[(drawn / 3000) % modes.size()]);
      }
      if (drawn % 2000 == 0) {
        (*window)->iconify();
        minimized = true;
      }
    }

    auto const [framebufferWidth, framebufferHeight] = (*window)->framebufferSize();
    if ((*swapchain)->prepare(framebufferWidth, framebufferHeight, render.presentMode.get()) == rhi::SwapchainAction::Skip) {
      ++skipped;
      if (minimized && skipped % 30 == 0) {
        (*window)->restore();
        minimized = false;
        ++drawn; // moves the schedule on past the multiple that minimized the window
      }
      (*window)->waitEvents(0.01);
      continue;
    }

    auto const frameStart = std::chrono::steady_clock::now();
    rhi::Frame frame = loop.begin();
    std::optional<rhi::Swapchain::Target> target = (*swapchain)->acquire(frame.imageAvailable);
    if (!target) {
      loop.skip(frame);
      ++skipped;
      continue;
    }
    rhi::transitionImage(*frame.commands, target->image, vk::ImageLayout::eUndefined, vk::ImageLayout::eColorAttachmentOptimal);
    float const phase = static_cast<float>(frame.number % 600) / 600.0f * 6.2831853f;
    vk::RenderingAttachmentInfo attachment;
    attachment.imageView = target->view;
    attachment.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
    attachment.loadOp = vk::AttachmentLoadOp::eClear;
    attachment.storeOp = vk::AttachmentStoreOp::eStore;
    attachment.clearValue = vk::ClearValue{vk::ClearColorValue{std::array<float, 4>{
        0.25f + 0.2f * std::sin(phase), 0.25f + 0.2f * std::sin(phase + 2.1f), 0.25f + 0.2f * std::sin(phase + 4.2f), 1.0f}}};
    vk::RenderingInfo rendering;
    rendering.renderArea = vk::Rect2D{{0, 0}, (*swapchain)->extent()};
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &attachment;
    frame.commands->beginRendering(rendering);
    frame.commands->endRendering();
    rhi::transitionImage(*frame.commands, target->image, vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::ePresentSrcKHR);
    rhi::SubmitSync sync;
    sync.wait = frame.imageAvailable;
    sync.signal = target->renderFinished;
    loop.submit(frame, sync);
    (*swapchain)->present(*target);
    cpuTime += std::chrono::steady_clock::now() - frameStart;
    ++drawn;
  }

  loop.waitIdle();
  double const seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  std::uint64_t const messages = rhi::validationCounts().total() - validationBefore.total();
  double const cpuMilliseconds = drawn == 0 ? 0.0 : std::chrono::duration<double, std::milli>(cpuTime).count() / static_cast<double>(drawn);
  logging::info(channel, "{} frames drawn, {} skipped, {:.1f} s, {:.3f} ms of CPU a frame, {} swapchains made, {} validation messages (layer {})",
                drawn, skipped, seconds, cpuMilliseconds, (*swapchain)->generation(), messages,
                (*instance)->validationEnabled() ? "on" : "off");
  return messages == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char **argv) {
  std::vector<std::string> arguments(argv + (argc > 0 ? 1 : 0), argv + argc);
  std::expected<GameArguments, std::string> game = takeGameArguments(arguments);
  if (!game) {
    logging::error(channel, "{}", game.error());
    return 2;
  }
  std::expected<app::CommandLine, std::string> commandLine = app::parseCommandLine(arguments);
  if (!commandLine) {
    logging::error(channel, "{}", commandLine.error());
    return 2;
  }
  if (commandLine->help) {
    // The answer the user asked for, not a log line.
    std::cout << app::commandLineUsage()
              << "  --window              open a window and run frames (Vulkan)\n"
                 "  --frames N            with --window: stop after N frames (default: until the window is closed)\n"
                 "  --stress              with --window: resize, minimize and change the present mode on a schedule\n";
    return 0;
  }

  // The graphics layer's cvars are defined with the core's, before any layer is read, so the command line reaches them.
  std::optional<rhi::RenderCvars> render;
  app::Options options;
  options.commandLine = std::move(*commandLine);
  options.defineCvars = [&render](cvar::Registry &registry) { render.emplace(registry); };
  // The base game's files, if they are where this build expects them (a Release build looks beside the executable).
  if (std::error_code error; std::filesystem::is_directory(RESOURCES_PATH, error)) {
    options.baseDirectory = RESOURCES_PATH;
  }

  std::expected<std::unique_ptr<app::Application>, std::string> created = app::Application::create(std::move(options));
  if (!created) {
    logging::fatal(channel, "cannot start: {}", created.error());
    return 1;
  }
  app::Application &application = **created;

  // The assets: the importers this program knows (data files, Slang shaders, pictures, texture arrays and glTF models), then a scan,
  // which imports nothing; an asset is imported when something asks for it (`assets import` in the console, a system that reads it).
  application.assets().addImporter(std::make_unique<assets::JsonImporter>());
  application.assets().addImporter(std::make_unique<shaders::SlangImporter>());
  application.assets().addImporter(std::make_unique<textures::TextureImporter>());
  application.assets().addImporter(std::make_unique<textures::TextureArrayImporter>());
  application.assets().addImporter(std::make_unique<models::GltfImporter>());
  application.assets().scan();

  if (game->window) {
    return runWindowed(application, *render, *game);
  }
  if (application.options().commandLine.console) {
    application.runConsole(std::cin, std::cout);
  } else {
    logging::info(channel, "{}", application.status());
    application.tick();
  }
  return 0;
}
