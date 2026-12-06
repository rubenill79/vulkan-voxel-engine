// The entry point. Headless by default: it starts the engine's low-level pieces (the log, the crash handler, the cvars, the job
// system, the file system) through `app::Application` and, with `--console`, reads commands from standard input. With `--window`
// it also opens a window, makes the graphics device and the swapchain (Docs/adr/009-graphics-foundation.md) and runs frames
// that clear the window; `--frames N` stops after N of them and `--stress` scripts the resizes, minimizes and present-mode
// changes that the exit check of ADR 009 asks for, then fails the run if the validation layer said anything. With `--scene` the window shows the first
// scene (ADR 012, section H: a star, a planet, a moon and cubes, a fly camera), and `--scene-check` runs that scene's checks with no window.

#include <array>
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
#include "Assert/Assert.hpp"
#include "App/CommandLine.hpp"
#include "Assets/Importers.hpp"
#include "Frame/Viewer.hpp"
#include "Graph/Graph.hpp"
#include "Logging/Log.hpp"
#include "Gen/Graph.hpp"
#include "Models/GltfImporter.hpp"
#include "SceneCheck.hpp"
#include "SceneData.hpp"
#include "SceneView.hpp"
#include "RHI/RenderCvars.hpp"
#include "Shaders/SlangImporter.hpp"
#include "Stars/CatalogueFile.hpp"
#include "Textures/TextureImporter.hpp"
#include "Universe/Bodies.hpp"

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
  /** `--debug-ui`: the Frame, Render graph and Console windows are open from the first frame (F1 shows and hides them). */
  bool debugUi = false;
  /** `--scene`: the first scene in the window (implies `--window`). */
  bool scene = false;
  /** `--scene-check`: the first scene's checks, headless (the planet scene's too). */
  bool sceneCheck = false;
  /** `--scene-file <path>`: the scene of `--scene`, a virtual path in the base game's folder. */
  std::string sceneFile = "scenes/demo.scene.json";
};

/** The first scene's file, in the base game's folder, and the planet's (ADR 015), which `--scene-check` also runs. */
constexpr char const *defaultScene = "scenes/demo.scene.json";
constexpr char const *planetScene = "scenes/planet.scene.json";
/** The two scenes that name a system (ADR 022), which `--scene-check` also runs: the real one and the invented one. */
constexpr char const *solScene = "scenes/sol.scene.json";
constexpr char const *aureliaScene = "scenes/aurelia.scene.json";
constexpr char const *eclipseScene = "scenes/eclipse.scene.json";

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
    } else if (argument == "--debug-ui") {
      result.debugUi = true;
    } else if (argument == "--scene") {
      result.scene = true;
      result.window = true;
    } else if (argument == "--scene-check") {
      result.sceneCheck = true;
    } else if (argument == "--scene-file" || argument.starts_with("--scene-file=")) {
      if (argument == "--scene-file") {
        if (i + 1 >= arguments.size()) {
          return std::unexpected("--scene-file needs a path");
        }
        result.sceneFile = arguments[++i];
      } else {
        result.sceneFile = argument.substr(13);
      }
      if (result.sceneFile.empty()) {
        return std::unexpected("--scene-file needs a path");
      }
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
 * Frames of a window: a `frame::Viewer` runs the loop and this function gives it the one thing that is the program's own, a clear colour that
 * moves, drawn by the render graph (the swapchain image imported with no contents and left to be presented, and one pass that clears it), and
 * the scripted `--stress` schedule that drives the window. Returns the exit code: 0, or 1 if the graphics could not start or the validation
 * layer said something.
 */
int runWindowed(app::Application &application, rhi::RenderCvars const &render, GameArguments const &game) {
  frame::ViewerOptions viewerOptions;
  viewerOptions.requireValidation = game.stress;
  // The scripted run draws the UI too, with its windows open: the validation layer then says what the UI's pass and its textures do.
  viewerOptions.showDebugWindows = game.debugUi || game.stress;
  auto viewer = frame::Viewer::create(application, render, viewerOptions);
  if (!viewer) {
    return 1; // the viewer said why on the log
  }

  static constexpr std::array<std::pair<std::uint32_t, std::uint32_t>, 4> sizes{{{800, 600}, {1280, 720}, {1920, 1080}, {640, 360}}};
  static constexpr std::array<char const *, 3> modes{"Fifo", "Mailbox", "Immediate"};
  bool minimized = false;

  frame::ViewerHooks hooks;
  hooks.draw = [](frame::FrameInput const &input) {
    float const phase = static_cast<float>(input.frame.number % 600) / 600.0f * 6.2831853f;
    input.graph.addPass("clear", rhi::graph::PassKind::Raster, [phase, back = input.backbuffer](rhi::graph::PassBuilder &builder) {
      builder.colorOutput(back, rhi::graph::AttachmentOp::clearColor(0.25f + 0.2f * std::sin(phase), 0.25f + 0.2f * std::sin(phase + 2.1f),
                                                                      0.25f + 0.2f * std::sin(phase + 4.2f), 1.0f));
      return rhi::graph::RecordFunction([](rhi::graph::PassContext &) {});
    });
  };
  if (game.stress) {
    hooks.beforeFrame = [&](frame::Viewer &viewer_, frame::LoopState &state) {
      if (minimized || state.drawn == 0) {
        return;
      }
      if (state.drawn % 500 == 0) {
        auto const [w, h] = sizes[(state.drawn / 500) % sizes.size()];
        viewer_.window().setSize(w, h);
      }
      if (state.drawn % 3000 == 0) {
        application.console().execute(std::string("render.present_mode ") + modes[(state.drawn / 3000) % modes.size()]);
      }
      if (state.drawn % 2000 == 0) {
        viewer_.window().iconify();
        minimized = true;
      }
    };
    hooks.afterSkip = [&](frame::Viewer &viewer_, frame::LoopState &state) {
      if (minimized && state.skipped % 30 == 0) {
        viewer_.window().restore();
        minimized = false;
        ++state.drawn; // moves the schedule on past the multiple that minimized the window
      }
    };
  }

  frame::RunSummary const summary = (*viewer)->run(hooks, game.frames);
  logging::info(channel, "{} frames drawn, {} skipped, {:.1f} s, {:.3f} ms of CPU a frame, {} swapchains made, {} validation messages (layer {})",
                summary.drawn, summary.skipped, summary.seconds, summary.cpuMilliseconds, summary.swapchainsMade, summary.validationMessages,
                summary.validationEnabled ? "on" : "off");
  return summary.validationMessages == 0 ? 0 : 1;
}

/**
 * The first scene (ADR 012, section H): a `frame::Viewer` runs the loop, a `SceneView` gives it the scene's passes, the camera's controls and the scene's
 * own window. Returns the exit code: 0, or 1 if the graphics or the scene could not start or the validation layer said something.
 */
int runScene(app::Application &application, rhi::RenderCvars const &render, std::string const &sceneFile) {
  frame::ViewerOptions viewerOptions;
  viewerOptions.showDebugWindows = true; // the Frame, Render graph and Console windows, and the scene's own (F1 hides them all)
  auto viewer = frame::Viewer::create(application, render, viewerOptions);
  if (!viewer) {
    return 1; // the viewer said why on the log
  }
  // Declared after the viewer, so destroyed before it: the scene holds the viewer's device and services.
  auto view = game::SceneView::create(**viewer, sceneFile);
  if (!view) {
    logging::error(channel, "{}", view.error());
    return 1;
  }
  frame::ViewerHooks hooks;
  hooks.draw = [&view](frame::FrameInput const &input) { (*view)->draw(input); };
  hooks.widgets = [&view] { (*view)->widgets(); };
  hooks.beforeFrame = [&view](frame::Viewer &viewer_, frame::LoopState &state) { (*view)->beforeFrame(viewer_, state); };
  frame::RunSummary const summary = (*viewer)->run(hooks, 0);
  logging::info(channel, "{} frames drawn, {} skipped, {:.1f} s, {:.3f} ms of CPU a frame, {} validation messages (layer {})", summary.drawn, summary.skipped,
                summary.seconds, summary.cpuMilliseconds, summary.validationMessages, summary.validationEnabled ? "on" : "off");
  return summary.validationMessages == 0 ? 0 : 1;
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
                 "  --stress              with --window: resize, minimize and change the present mode on a schedule\n"
                 "  --debug-ui            with --window: open the Frame, Render graph and Console windows (F1 shows and hides them)\n"
                 "  --scene               the first scene in a window: a star, a planet, a moon and cubes, with a fly camera (implies --window)\n"
                 "  --scene-file PATH     with --scene: the scene file, a path in the base game's folder (default scenes/demo.scene.json; scenes/planet.scene.json is a planet, scenes/sol.scene.json the real solar system, scenes/aurelia.scene.json an invented one, scenes/eclipse.scene.json a total eclipse of the Sun)\n"
                 "  --scene-check         the scenes' checks (the first scene's, the planet's and the two systems') with no window or GPU (exit 1 if one fails)\n";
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
  // The engine's own resources (the UI's shader) are the layer under it, for a program that opens a window.
  if (std::error_code error; game->window && std::filesystem::is_directory(ENGINE_RESOURCES_PATH, error)) {
    options.engineDirectory = ENGINE_RESOURCES_PATH;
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
  application.assets().addImporter(std::make_unique<stars::StarCsvImporter>());
  application.assets().addImporter(std::make_unique<assets::TypedJsonImporter<game::SceneFile>>("json:scene", std::vector<std::string>{".scene.json"}));
  application.assets().addImporter(std::make_unique<assets::TypedJsonImporter<gen::GraphFile>>("json:generator", std::vector<std::string>{".generator.json"}));
  application.assets().addImporter(std::make_unique<assets::TypedJsonImporter<universe::SystemFile>>("json:system", std::vector<std::string>{".system.json"}));
  application.assets().scan();

  if (game->sceneCheck) {
    int const demo = game::runSceneCheck(application, defaultScene);
    int const planet = game::runPlanetCheck(application, planetScene);
    int const systems = game::runSystemCheck(application, solScene, aureliaScene, eclipseScene);
    return demo == 0 && planet == 0 && systems == 0 ? 0 : 1;
  }
  if (game->scene && game->stress) {
    logging::error(channel, "--stress drives the window of the clear colour; it cannot be combined with --scene");
    return 2;
  }
  if (game->scene) {
    // The editor layer goes on top of the base game and the mods: a scene that was saved from the window is the file that is read.
    if (auto const mounted = application.mountEditorLayer(); !mounted) {
      logging::error(channel, "cannot mount the editor layer: {}", mounted.error().message);
      return 1;
    }
    return runScene(application, *render, game->sceneFile);
  }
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
