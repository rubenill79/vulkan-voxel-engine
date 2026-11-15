#include "UI/Context.hpp"

#include <fstream>
#include <iterator>
#include <system_error>

#include <backends/imgui_impl_glfw.h>

#include "Assert/Assert.hpp"
#include "Logging/Log.hpp"

namespace ui {

namespace {

logging::Channel const contextChannel{"render.ui"};

/** A layout file is the user's own, but a file of gigabytes is not read into memory to find out it is not one. */
constexpr std::uintmax_t maxLayoutBytes = std::uintmax_t{4} << 20;

bool contextExists = false;

} // namespace

std::unique_ptr<Context> Context::create(ContextOptions const &options) {
  if (contextExists) {
    logging::error(contextChannel, "an ImGui context exists already: the engine uses one");
    return nullptr;
  }
  std::unique_ptr<Context> result(new Context(options));
  IMGUI_CHECKVERSION();
  result->context_ = ImGui::CreateContext();
  ImGui::SetCurrentContext(result->context_);
  contextExists = true;

  ImGuiIO &io = ImGui::GetIO();
  io.IniFilename = nullptr; // the layout file is read and written below, next to the settings
  io.LogFilename = nullptr;
  io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
  ImGui::StyleColorsDark();

  if (!options.layoutFile.empty()) {
    std::error_code error;
    std::uintmax_t const size = std::filesystem::file_size(options.layoutFile, error);
    if (!error && size <= maxLayoutBytes) {
      std::ifstream file(options.layoutFile, std::ios::binary);
      std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
      ImGui::LoadIniSettingsFromMemory(text.data(), text.size());
    } else if (!error) {
      logging::warning(contextChannel, "{} is {} bytes: not read as a layout file", options.layoutFile.string(), size);
    }
  }

  if (options.window != nullptr) {
    // Our own callbacks are installed before this (`Window::create`), and the backend chains to them: both see every event.
    result->platformStarted_ = ImGui_ImplGlfw_InitForOther(options.window, true);
    if (!result->platformStarted_) {
      logging::error(contextChannel, "the GLFW platform backend of ImGui did not start: the UI gets no input");
    }
  }
  return result;
}

Context::~Context() {
  if (context_ == nullptr) {
    return;
  }
  ImGui::SetCurrentContext(context_);
  // The layout is written once more at the end, whether or not ImGui said it changed since the last time.
  saveLayout();
  if (platformStarted_) {
    ImGui_ImplGlfw_Shutdown();
  }
  ImGui::DestroyContext(context_);
  contextExists = false;
}

void Context::newFrame(ImVec2 size, float deltaSeconds, input::InputState *input) {
  ImGui::SetCurrentContext(context_);
  ImGuiIO &io = ImGui::GetIO();
  if (platformStarted_) {
    ImGui_ImplGlfw_NewFrame();
  } else {
    io.DisplaySize = size;
    io.DeltaTime = deltaSeconds > 0.0f ? deltaSeconds : 1.0f / 60.0f;
  }
  if (input != nullptr) {
    // What the widgets of the last frame wanted: ImGui sets these during the frame it builds.
    input->setUiCapture(io.WantCaptureKeyboard, io.WantCaptureMouse);
  }
  ImGui::NewFrame();
}

void Context::render() {
  ImGui::SetCurrentContext(context_);
  ImGui::Render();
  if (ImGui::GetIO().WantSaveIniSettings) {
    saveLayout();
    ImGui::GetIO().WantSaveIniSettings = false;
  }
}

bool Context::wantsKeyboard() const { return ImGui::GetIO().WantCaptureKeyboard; }
bool Context::wantsMouse() const { return ImGui::GetIO().WantCaptureMouse; }

void Context::saveLayout() {
  if (options_.layoutFile.empty()) {
    return;
  }
  size_t length = 0;
  char const *const text = ImGui::SaveIniSettingsToMemory(&length);
  layoutText_.assign(text, length);
  std::error_code error;
  if (options_.layoutFile.has_parent_path()) {
    std::filesystem::create_directories(options_.layoutFile.parent_path(), error);
  }
  std::filesystem::path temporary = options_.layoutFile;
  temporary += ".tmp";
  {
    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    file.write(layoutText_.data(), static_cast<std::streamsize>(layoutText_.size()));
    file.flush();
    if (!file) {
      logging::warning(contextChannel, "cannot write {}", temporary.string());
      return;
    }
  }
  std::filesystem::rename(temporary, options_.layoutFile, error);
  if (error) {
    logging::warning(contextChannel, "cannot replace {}: {}", options_.layoutFile.string(), error.message());
    std::error_code ignored;
    std::filesystem::remove(temporary, ignored);
  }
}

} // namespace ui
