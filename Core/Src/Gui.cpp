#include "Engine/Gui.hpp"

#include <cstdint>
#include <vulkan/vulkan_raii.hpp>
#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_vulkan.h>
#include <imgui.h>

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

void Gui::endFrame() {
  ImGui::Render();

  // Render and present the windows that were dragged out of the game window. The game window's own
  // part is drawn later by the renderer's overlay pass.
  if (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) {
    // UpdatePlatformWindows() is where ImGui creates and resizes the extra windows' swap chains. Its
    // backend transitions the new images before acquiring any (a validation warning about ImGui's own
    // code, not ours), so that one message is muted for just this call.
    Context::muteImGuiViewportSwapchainWarning(true);
    ImGui::UpdatePlatformWindows();
    Context::muteImGuiViewportSwapchainWarning(false);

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
