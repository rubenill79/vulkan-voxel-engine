#include "Engine/Gui.hpp"

#include <algorithm>
#include <cstdint>
#include <vector>
#include <vulkan/vulkan_raii.hpp>
#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_vulkan.h>
#include <imgui.h>
#include <imgui_internal.h>

Gui::Gui(Window const &window, Context const &context, Device const &device, Renderer const &renderer)
    : device(device), colorFormat(renderer.getColorFormat()) {
  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO &io = ImGui::GetIO();
  // Must be set before the backends are initialized: they check for viewport support then.
  io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_ViewportsEnable;
  ImGui::StyleColorsDark();

  // Windows dragged out of the game window become real OS windows, which can't have rounded corners
  // or be translucent, so make every window opaque and square to keep them looking alike.
  ImGuiStyle &style = ImGui::GetStyle();
  style.WindowRounding = 0.0f;
  style.Colors[ImGuiCol_WindowBg].w = 1.0f;

  // install_callbacks = true chains ImGui's GLFW callbacks in front of the ones the Window installed.
  ImGui_ImplGlfw_InitForVulkan(window.getHandle(), true);

  ImGui_ImplVulkan_InitInfo initInfo{};
  initInfo.ApiVersion = VK_API_VERSION_1_3;
  initInfo.Instance = *context.getInstance();
  initInfo.PhysicalDevice = *device.getPhysicalDevice();
  initInfo.Device = *device.getDevice();
  initInfo.QueueFamily = device.getQueueFamilyIndex();
  initInfo.Queue = *device.getQueue();
  initInfo.DescriptorPoolSize = IMGUI_IMPL_VULKAN_MINIMUM_SAMPLED_IMAGE_POOL_SIZE;
  initInfo.MinImageCount = renderer.getImageCount();
  initInfo.ImageCount = renderer.getImageCount();
  // The overlay pass draws onto the resolved swap chain image: one color attachment, single sample, no depth.
  initInfo.UseDynamicRendering = true;
  vk::PipelineRenderingCreateInfo renderingInfo{.colorAttachmentCount = 1, .pColorAttachmentFormats = &colorFormat};
  initInfo.PipelineInfoMain.PipelineRenderingCreateInfo = renderingInfo;
  // Windows dragged out of the game window get their own swap chains; ask for the same format as the
  // game window's so docked and floating windows look the same.
  initInfo.PipelineInfoForViewports.PipelineRenderingCreateInfo = renderingInfo;
  ImGui_ImplVulkan_Init(&initInfo);
}

Gui::~Gui() {
  device.waitIdle();
  ImGui_ImplVulkan_Shutdown();
  ImGui_ImplGlfw_Shutdown();
  ImGui::DestroyContext();
}

void Gui::beginFrame() {
  ImGui_ImplVulkan_NewFrame();
  ImGui_ImplGlfw_NewFrame();
  ImGui::NewFrame();

  // A dockspace over the whole game window; its empty central area lets the scene, and the mouse,
  // through.
  ImGui::DockSpaceOverViewport(0, ImGui::GetMainViewport(), ImGuiDockNodeFlags_PassthruCentralNode);
}

void Gui::setViewportsAllowed(bool allowed) {
  ImGuiIO &io = ImGui::GetIO();
  if (allowed) {
    io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;
  } else {
    io.ConfigFlags &= ~ImGuiConfigFlags_ViewportsEnable;
  }
}

void Gui::keepWindowsReachable() {
  ImGuiContext &g = *ImGui::GetCurrentContext();
  ImGuiViewport const *main = ImGui::GetMainViewport();
  // Where a window can be: the game's window, and (with windows of the system allowed) the screens.
  std::vector<ImRect> areas;
  areas.emplace_back(main->WorkPos, ImVec2(main->WorkPos.x + main->WorkSize.x, main->WorkPos.y + main->WorkSize.y));
  if (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) {
    for (ImGuiPlatformMonitor const &monitor : ImGui::GetPlatformIO().Monitors) {
      areas.emplace_back(monitor.WorkPos, ImVec2(monitor.WorkPos.x + monitor.WorkSize.x, monitor.WorkPos.y + monitor.WorkSize.y));
    }
  }
  float const titleHeight = ImGui::GetFrameHeight();
  constexpr float GRAB = 64.0f; // how much of a title bar has to be on the inside
  ImVec2 cascade(main->WorkPos.x + 40.0f, main->WorkPos.y + 40.0f);
  for (ImGuiWindow *window : g.Windows) {
    // Only the windows of the game: not the dockspace behind them, a window inside another, a menu, a tooltip, or one that is docked (its dock's window is the one that moves).
    if ((window->Flags & (ImGuiWindowFlags_ChildWindow | ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_Popup | ImGuiWindowFlags_Modal | ImGuiWindowFlags_NoInputs |
                          ImGuiWindowFlags_NoMove)) != 0 ||
        (window->DockNode != nullptr && window->DockNodeAsHost == nullptr) || window->Size.x <= 0.0f || window->Size.y <= 0.0f) {
      continue;
    }
    ImRect const bar(window->Pos, ImVec2(window->Pos.x + window->Size.x, window->Pos.y + titleHeight));
    bool reachable = false;
    for (ImRect const &area : areas) {
      float const width = std::min(bar.Max.x, area.Max.x) - std::max(bar.Min.x, area.Min.x);
      float const height = std::min(bar.Max.y, area.Max.y) - std::max(bar.Min.y, area.Min.y);
      if (width >= std::min(GRAB, window->Size.x) && height >= titleHeight - 1.0f) {
        reachable = true;
        break;
      }
    }
    if (bringAllBack) {
      ImGui::SetWindowPos(window, cascade, ImGuiCond_Always);
      cascade.x += 32.0f;
      cascade.y += 32.0f;
    } else if (!reachable) {
      // Back to the nearest place where all of it is inside the game's window (the top left of it, when it is bigger).
      ImRect const &area = areas.front();
      ImVec2 position = window->Pos;
      position.x = std::clamp(position.x, area.Min.x, std::max(area.Min.x, area.Max.x - window->Size.x));
      position.y = std::clamp(position.y, area.Min.y, std::max(area.Min.y, area.Max.y - window->Size.y));
      ImGui::SetWindowPos(window, position, ImGuiCond_Always);
    }
  }
  bringAllBack = false;
}

void Gui::endFrame() {
  keepWindowsReachable();
  ImGui::Render();

  // Render and present the windows that were dragged out of the game window. The game window's own
  // part is drawn later by the renderer's overlay pass.
  // UpdatePlatformWindows() is where ImGui creates and resizes the extra windows' swap chains. Its
  // backend transitions the new images before acquiring any (a validation warning about ImGui's own
  // code, not ours), so that one message is muted for just this call. It is called in every frame, also
  // when the viewports are off (it returns at once then, and counts the frame as ended: the viewports are
  // switched on and off with the window's mode, and a frame with them on that follows one without asserts
  // that the one before it ended the platform windows).
  Context::muteImGuiViewportSwapchainWarning(true);
  ImGui::UpdatePlatformWindows();
  Context::muteImGuiViewportSwapchainWarning(false);
  if (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) {
    ImGui::RenderPlatformWindowsDefault();
  }
}

void Gui::render(vk::CommandBuffer commandBuffer) const {
  if (ImDrawData *drawData = ImGui::GetDrawData()) {
    ImGui_ImplVulkan_RenderDrawData(drawData, commandBuffer);
  }
}

void Gui::addMouseButton(int button, bool pressed) { ImGui::GetIO().AddMouseButtonEvent(button, pressed); }

void Gui::addMouseWheel(float notches) { ImGui::GetIO().AddMouseWheelEvent(0.0f, notches); }

void Gui::setSoftwareCursor(bool on) { ImGui::GetIO().MouseDrawCursor = on; }

void Gui::setCursorShape(CursorShape shape) {
  switch (shape) {
  case CursorShape::Hand:
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    break;
  case CursorShape::Move:
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    break;
  case CursorShape::NotAllowed:
    ImGui::SetMouseCursor(ImGuiMouseCursor_NotAllowed);
    break;
  case CursorShape::ResizeHorizontal:
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    break;
  case CursorShape::ResizeVertical:
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    break;
  case CursorShape::ResizeDiagonalNESW:
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNESW);
    break;
  case CursorShape::ResizeDiagonalNWSE:
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNWSE);
    break;
  default:
    break;
  }
}

void Gui::showCursorHint(std::string const &text) {
  if (text.empty()) {
    return;
  }
  // A tooltip follows the cursor by itself; a little further from it than a menu's, so that the arrow and the hand stay in sight.
  ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().MousePos.x + 22.0f, ImGui::GetIO().MousePos.y + 18.0f));
  ImGui::SetNextWindowBgAlpha(0.8f);
  ImGui::BeginTooltip();
  ImGui::TextUnformatted(text.c_str());
  ImGui::EndTooltip();
}

bool Gui::wantsMouse() const {
  return ImGui::GetIO().WantCaptureMouse;
}

bool Gui::wantsKeyboard() const {
  return ImGui::GetIO().WantCaptureKeyboard;
}

bool Gui::wantsTextInput() const {
  return ImGui::GetIO().WantTextInput;
}
