// What needs no GPU in the UI (Docs/adr/012-input-ui-and-gpu-timing.md, sections D and E): the scissor and the clip-space transform of a draw
// command, the history of the Frame window, the text of its rows and of a barrier, and the debug windows run on a headless ImGui context
// (visible or hidden, toggled by the action). What needs a device (the pass, the textures, the pictures) is in Tests/RenderGpu/UiGpuTests.cpp.

#include <cmath>
#include <limits>
#include <memory>
#include <string>

#include <doctest/doctest.h>

#include <imgui.h>
#include <imgui_internal.h>

#include "App/Application.hpp"
#include "Debug/DebugWindows.hpp"
#include "Input/Events.hpp"
#include "Support/TempDir.hpp"
#include "UI/Context.hpp"
#include "UI/ImGuiRenderer.hpp"

namespace {

bool contains(std::string const &text, std::string const &part) { return text.find(part) != std::string::npos; }

} // namespace

TEST_CASE("ui scissor: a clip rectangle at the origin of an unscaled display is its own pixels") {
  ui::Scissor const s = ui::scissorOf(ImVec4(10, 20, 110, 70), ImVec2(0, 0), ImVec2(1, 1), 800, 600);
  CHECK_FALSE(s.empty);
  CHECK(s.x == 10);
  CHECK(s.y == 20);
  CHECK(s.width == 100);
  CHECK(s.height == 50);
}

TEST_CASE("ui scissor: the display's origin is taken off and the framebuffer's scale put on") {
  ui::Scissor const moved = ui::scissorOf(ImVec4(110, 70, 210, 170), ImVec2(100, 50), ImVec2(1, 1), 800, 600);
  CHECK(moved.x == 10);
  CHECK(moved.y == 20);
  CHECK(moved.width == 100);
  CHECK(moved.height == 100);
  ui::Scissor const scaled = ui::scissorOf(ImVec4(10, 20, 110, 70), ImVec2(0, 0), ImVec2(2, 3), 1600, 1800);
  CHECK(scaled.x == 20);
  CHECK(scaled.y == 60);
  CHECK(scaled.width == 200);
  CHECK(scaled.height == 150);
}

TEST_CASE("ui scissor: a rectangle outside the framebuffer is cut to it and one wholly outside is empty") {
  ui::Scissor const cut = ui::scissorOf(ImVec4(-50, -50, 900, 700), ImVec2(0, 0), ImVec2(1, 1), 800, 600);
  CHECK(cut.x == 0);
  CHECK(cut.y == 0);
  CHECK(cut.width == 800);
  CHECK(cut.height == 600);
  CHECK(ui::scissorOf(ImVec4(900, 0, 1000, 100), ImVec2(0, 0), ImVec2(1, 1), 800, 600).empty);
  CHECK(ui::scissorOf(ImVec4(0, 700, 100, 800), ImVec2(0, 0), ImVec2(1, 1), 800, 600).empty);
  CHECK(ui::scissorOf(ImVec4(-100, -100, -10, -10), ImVec2(0, 0), ImVec2(1, 1), 800, 600).empty);
  // The edges: a rectangle that just touches the framebuffer's edge has no area inside it.
  CHECK(ui::scissorOf(ImVec4(800, 0, 900, 100), ImVec2(0, 0), ImVec2(1, 1), 800, 600).empty);
  CHECK_FALSE(ui::scissorOf(ImVec4(799, 0, 900, 100), ImVec2(0, 0), ImVec2(1, 1), 800, 600).empty);
  CHECK(ui::scissorOf(ImVec4(0, 0, 0, 100), ImVec2(0, 0), ImVec2(1, 1), 800, 600).empty);
  CHECK(ui::scissorOf(ImVec4(0, 0, 100, 0), ImVec2(0, 0), ImVec2(1, 1), 800, 600).empty);
}

TEST_CASE("ui scissor: an inverted rectangle and one that is not a number are empty") {
  CHECK(ui::scissorOf(ImVec4(100, 100, 50, 50), ImVec2(0, 0), ImVec2(1, 1), 800, 600).empty);
  float const nan = std::numeric_limits<float>::quiet_NaN();
  CHECK(ui::scissorOf(ImVec4(nan, 0, 100, 100), ImVec2(0, 0), ImVec2(1, 1), 800, 600).empty);
  CHECK(ui::scissorOf(ImVec4(0, 0, 100, nan), ImVec2(0, 0), ImVec2(1, 1), 800, 600).empty);
  CHECK(ui::scissorOf(ImVec4(0, 0, 100, 100), ImVec2(nan, 0), ImVec2(1, 1), 800, 600).empty);
}

TEST_CASE("ui scissor: a fraction of a pixel counts as the pixel ImGui's own backend would cover") {
  // ImGui's stock backends truncate both corners: [2.7, 10.9) covers the pixels 2 to 9, and so does this.
  ui::Scissor const s = ui::scissorOf(ImVec4(2.7f, 3.2f, 10.9f, 9.99f), ImVec2(0, 0), ImVec2(1, 1), 800, 600);
  CHECK(s.x == 2);
  CHECK(s.y == 3);
  CHECK(s.width == 8);
  CHECK(s.height == 6);
  // Less than a whole pixel between the truncated corners is nothing.
  CHECK(ui::scissorOf(ImVec4(2.2f, 0, 2.9f, 10), ImVec2(0, 0), ImVec2(1, 1), 800, 600).empty);
}

TEST_CASE("ui clip transform: the display's corners are the clip space's corners") {
  float scale[2];
  float translate[2];
  ui::clipTransform(ImVec2(0, 0), ImVec2(800, 600), scale, translate);
  CHECK(0.0f * scale[0] + translate[0] == doctest::Approx(-1.0f));
  CHECK(800.0f * scale[0] + translate[0] == doctest::Approx(1.0f));
  CHECK(0.0f * scale[1] + translate[1] == doctest::Approx(-1.0f));
  CHECK(600.0f * scale[1] + translate[1] == doctest::Approx(1.0f));

  ui::clipTransform(ImVec2(100, 50), ImVec2(800, 600), scale, translate);
  CHECK(100.0f * scale[0] + translate[0] == doctest::Approx(-1.0f));
  CHECK(900.0f * scale[0] + translate[0] == doctest::Approx(1.0f));
  CHECK(50.0f * scale[1] + translate[1] == doctest::Approx(-1.0f));
  CHECK(650.0f * scale[1] + translate[1] == doctest::Approx(1.0f));
}

TEST_CASE("ui format: only the 8-bit sRGB formats are encoded by the hardware") {
  CHECK(ui::isSrgbFormat(vk::Format::eB8G8R8A8Srgb));
  CHECK(ui::isSrgbFormat(vk::Format::eR8G8B8A8Srgb));
  CHECK_FALSE(ui::isSrgbFormat(vk::Format::eB8G8R8A8Unorm));
  CHECK_FALSE(ui::isSrgbFormat(vk::Format::eR8G8B8A8Unorm));
  CHECK_FALSE(ui::isSrgbFormat(vk::Format::eR16G16B16A16Sfloat));
  CHECK_FALSE(ui::isSrgbFormat(vk::Format::eUndefined));
}

TEST_CASE("ui push: the push constants are what the shader reads, byte for byte") {
  ui::UiPush push;
  CHECK(sizeof(ui::UiPush) == 40);
  CHECK(offsetof(ui::UiPush, vertices) == 0);
  CHECK(offsetof(ui::UiPush, scale) == 8);
  CHECK(offsetof(ui::UiPush, translate) == 16);
  CHECK(offsetof(ui::UiPush, texture) == 24);
  CHECK(offsetof(ui::UiPush, sampler) == 28);
  CHECK(offsetof(ui::UiPush, flags) == 32);
  CHECK(push.flags == 0);
  CHECK(ui::pushFlagDecodeSrgb == 1);
}

TEST_CASE("debug history: it keeps the last values, oldest first") {
  debugui::FrameHistory history(4);
  CHECK(history.size() == 0);
  CHECK(history.ordered().empty());
  CHECK(history.maximum() == 0.0f);
  CHECK(history.average() == 0.0f);
  history.push(1.0f);
  history.push(2.0f);
  CHECK(history.ordered() == std::vector<float>{1.0f, 2.0f});
  history.push(3.0f);
  history.push(4.0f);
  CHECK(history.size() == 4);
  CHECK(history.ordered() == std::vector<float>{1.0f, 2.0f, 3.0f, 4.0f});
  history.push(5.0f);
  history.push(6.0f);
  CHECK(history.size() == 4);
  CHECK(history.capacity() == 4);
  CHECK(history.ordered() == std::vector<float>{3.0f, 4.0f, 5.0f, 6.0f});
  CHECK(history.maximum() == 6.0f);
  CHECK(history.average() == doctest::Approx(4.5f));
  history.clear();
  CHECK(history.size() == 0);
  CHECK(history.ordered().empty());
  history.push(7.0f);
  CHECK(history.ordered() == std::vector<float>{7.0f});
}

TEST_CASE("debug history: the maximum and the mean look only at what is kept") {
  debugui::FrameHistory history(3);
  history.push(100.0f); // gone after three more
  history.push(1.0f);
  history.push(2.0f);
  history.push(3.0f);
  CHECK(history.maximum() == 3.0f);
  CHECK(history.average() == doctest::Approx(2.0f));
}

TEST_CASE("debug history: a capacity of zero is one") {
  debugui::FrameHistory history(0);
  CHECK(history.capacity() == 1);
  history.push(1.0f);
  history.push(2.0f);
  CHECK(history.ordered() == std::vector<float>{2.0f});
}

TEST_CASE("debug frame window: its rows say the numbers they are given") {
  debugui::FrameWindowData data;
  data.framesPerSecond = 144.5;
  data.cpuMilliseconds = 1.5;
  data.gpuMilliseconds = 2.25;
  data.presentMode = "Mailbox";
  data.framesInFlight = 2;
  data.framesDrawn = 1000;
  data.framesSkipped = 7;
  data.validationMessages = 3;
  data.execute.passes = 5;
  data.execute.culled = 1;
  data.execute.barriers = 9;
  data.execute.barrierCalls = 4;
  data.pool.images = 3;
  data.pool.bytes = 3 * 1024 * 1024;
  data.ui.commands = 12;
  std::vector<std::string> const lines = debugui::frameWindowLines(data);
  std::string all;
  for (std::string const &line : lines) {
    all += line + "\n";
  }
  CHECK(contains(all, "144.5 frames per second"));
  CHECK(contains(all, "CPU 1.500 ms"));
  CHECK(contains(all, "GPU 2.250 ms"));
  CHECK(contains(all, "present mode Mailbox, 2 frames in flight"));
  CHECK(contains(all, "1000 drawn, 7 skipped"));
  CHECK(contains(all, "5 passes (1 culled), 9 barriers in 4 calls"));
  CHECK(contains(all, "3 holding 3.0 MiB"));
  CHECK(contains(all, "12 commands"));
  CHECK(contains(all, "validation messages: 3"));
  CHECK_FALSE(contains(all, "not measured"));

  data.gpuMilliseconds = -1.0;
  std::string gpu;
  for (std::string const &line : debugui::frameWindowLines(data)) {
    gpu += line + "\n";
  }
  CHECK(contains(gpu, "GPU not measured"));
  CHECK_FALSE(contains(gpu, "GPU -1"));
}

TEST_CASE("debug barrier: the text names both sides and the layouts") {
  rhi::graph::Barrier barrier;
  barrier.srcStage = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
  barrier.srcAccess = vk::AccessFlagBits2::eColorAttachmentWrite;
  barrier.dstStage = vk::PipelineStageFlagBits2::eFragmentShader;
  barrier.dstAccess = vk::AccessFlagBits2::eShaderSampledRead;
  barrier.oldLayout = vk::ImageLayout::eColorAttachmentOptimal;
  barrier.newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
  std::string const text = debugui::describeBarrier(barrier);
  CHECK(contains(text, "ColorAttachmentOutput"));
  CHECK(contains(text, "ColorAttachmentWrite"));
  CHECK(contains(text, "FragmentShader"));
  CHECK(contains(text, "ShaderSampledRead"));
  CHECK(contains(text, "ColorAttachmentOptimal -> ShaderReadOnlyOptimal"));
  // The source side comes first.
  CHECK(text.find("ColorAttachmentOutput") < text.find("FragmentShader"));
}

namespace {

/** An application with no files and no crash handler, and a headless ImGui context that nothing draws: what the windows need to run. */
struct Headless {
  Headless() {
    app::Options options;
    options.application = "uitest";
    options.stateDirectory = dir.at("state");
    options.consoleLevel = logging::Level::Off;
    options.installCrashHandler = false;
    options.environmentVariable = "ENGINE_UI_TEST_CVARS";
    auto created = app::Application::create(std::move(options));
    REQUIRE_MESSAGE(created.has_value(), (created ? std::string() : created.error()));
    application = std::move(*created);
    context = ui::Context::create({});
    REQUIRE(context != nullptr);
    // No renderer is attached, so the atlas is never uploaded; saying that a renderer handles textures keeps ImGui from building it for one.
    ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
  }

  /** One UI frame with the windows drawn by `windows`. */
  void frame(debugui::DebugWindows &windows, debugui::FrameWindowData const &data = {}) {
    context->newFrame(ImVec2(1280, 720), 1.0f / 60.0f, &application->input());
    windows.draw(application->input(), data, nullptr, {});
    context->render();
  }

  void pressF1() {
    application->bus().publish(input::KeyEvent{input::Key::F1, input::ButtonAction::Press, input::Modifiers::None});
    application->tick();
    application->bus().publish(input::KeyEvent{input::Key::F1, input::ButtonAction::Release, input::Modifiers::None});
  }

  support::TempDir dir;
  std::unique_ptr<app::Application> application;
  std::unique_ptr<ui::Context> context;
};

} // namespace

TEST_CASE("debug windows: hidden they draw nothing, and the action shows all three") {
  Headless world;
  debugui::DebugWindows windows(*world.application);
  CHECK_FALSE(windows.visible());
  world.frame(windows);
  CHECK(ImGui::FindWindowByName("Frame") == nullptr);
  CHECK(ImGui::FindWindowByName("Render graph") == nullptr);
  CHECK(ImGui::FindWindowByName("Console") == nullptr);

  world.pressF1();
  world.frame(windows);
  CHECK(windows.visible());
  CHECK(ImGui::FindWindowByName("Frame") != nullptr);
  CHECK(ImGui::FindWindowByName("Render graph") != nullptr);
  CHECK(ImGui::FindWindowByName("Console") != nullptr);
}

TEST_CASE("debug windows: the action is registered with F1 and a second press hides them") {
  Headless world;
  debugui::DebugWindows windows(*world.application);
  std::optional<input::ActionId> const id = world.application->actions().find(debugui::toggleAction);
  REQUIRE(id.has_value());
  REQUIRE(world.application->actions().bindings(*id).size() == 1);
  CHECK(world.application->actions().bindings(*id)[0] == input::keyBinding(input::Key::F1));

  world.pressF1();
  world.frame(windows);
  CHECK(windows.visible());
  world.application->tick();
  world.pressF1();
  world.frame(windows);
  CHECK_FALSE(windows.visible());
}

TEST_CASE("debug windows: a held key toggles once and a program can show them from the start") {
  Headless world;
  debugui::DebugWindows windows(*world.application);
  windows.setVisible(true);
  world.application->bus().publish(input::KeyEvent{input::Key::F1, input::ButtonAction::Press, input::Modifiers::None});
  world.application->tick();
  world.frame(windows);
  CHECK_FALSE(windows.visible());
  // The key is still down in the next frames: no edge, so no toggle.
  for (int i = 0; i < 3; ++i) {
    world.application->tick();
    world.frame(windows);
  }
  CHECK_FALSE(windows.visible());
}

TEST_CASE("debug windows: the frame history is fed by the program and the windows draw it") {
  Headless world;
  debugui::DebugWindows windows(*world.application);
  windows.setVisible(true);
  for (int i = 0; i < 5; ++i) {
    windows.cpuHistory().push(1.0f + static_cast<float>(i));
  }
  debugui::FrameWindowData data;
  data.cpuHistory = &windows.cpuHistory();
  data.gpuHistory = &windows.gpuHistory();
  world.frame(windows, data);
  CHECK(windows.cpuHistory().size() == 5);
  CHECK(ImGui::FindWindowByName("Frame") != nullptr);
}

TEST_CASE("ui context: only one exists at a time and the second is refused") {
  Headless world;
  CHECK(ui::Context::create({}) == nullptr);
}

TEST_CASE("ui context: the layout is written to its file and read back by the next context") {
  support::TempDir dir;
  std::filesystem::path const file = dir.at("state/imgui.ini");
  {
    auto context = ui::Context::create({.layoutFile = file});
    REQUIRE(context != nullptr);
    ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    context->newFrame(ImVec2(800, 600), 1.0f / 60.0f, nullptr);
    ImGui::SetNextWindowPos(ImVec2(123, 45));
    ImGui::SetNextWindowSize(ImVec2(321, 210));
    ImGui::Begin("Remembered");
    ImGui::End();
    context->render();
  } // written once more here
  REQUIRE(std::filesystem::exists(file));
  CHECK_FALSE(std::filesystem::exists(std::filesystem::path(file).concat(".tmp")));

  auto context = ui::Context::create({.layoutFile = file});
  REQUIRE(context != nullptr);
  ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
  context->newFrame(ImVec2(800, 600), 1.0f / 60.0f, nullptr);
  ImGui::Begin("Remembered");
  ImVec2 const position = ImGui::GetWindowPos();
  ImVec2 const size = ImGui::GetWindowSize();
  ImGui::End();
  context->render();
  CHECK(position.x == doctest::Approx(123.0f));
  CHECK(position.y == doctest::Approx(45.0f));
  CHECK(size.x == doctest::Approx(321.0f));
  CHECK(size.y == doctest::Approx(210.0f));
}

TEST_CASE("ui context: a text box that has the focus reaches the input state, and a captured cursor gives the keyboard back to the game") {
  input::InputState state;
  auto context = ui::Context::create({});
  REQUIRE(context != nullptr);
  ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
  char text[16] = {};
  for (int frame = 0; frame < 4; ++frame) {
    context->newFrame(ImVec2(800, 600), 1.0f / 60.0f, &state);
    if (frame == 0) {
      CHECK_FALSE(state.uiWantsKeyboard());
    }
    ImGui::Begin("box");
    if (frame == 0) {
      ImGui::SetKeyboardFocusHere();
    }
    ImGui::InputText("##text", text, sizeof(text));
    ImGui::End();
    context->render();
  }
  // ImGui works out what it wants while it builds a frame; the state is told at the start of the next one, so the answer is a frame old.
  CHECK(state.uiWantsKeyboard());
  CHECK(state.blocksKeyboard());
  state.apply(input::CursorCaptureChanged{true});
  CHECK(state.uiWantsKeyboard());
  CHECK_FALSE(state.blocksKeyboard());
}
