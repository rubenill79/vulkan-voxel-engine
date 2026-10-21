#pragma once

#include <expected>
#include <memory>
#include <span>
#include <string>

#include <vulkan/vulkan_raii.hpp>

/**
 * @file
 * The Vulkan instance and, when asked, the validation layer whose messages go to the log (Docs/adr/009-graphics-foundation.md,
 * section B). Nothing here draws.
 */
namespace rhi {

struct InstanceOptions {
  /** The application's name, given to the driver. */
  std::string application = "engine";
  /** Load `VK_LAYER_KHRONOS_validation` and the messenger (the cvar `render.validation`). A machine without the layer gets a warning and none. */
  bool validation = false;
  /** Extensions the window system needs (`Window::requiredInstanceExtensions()`); empty for work with no window. */
  std::span<char const *const> extensions;
};

class Instance {
public:
  /** @brief Make the instance: the reason is the sentence for the log when there is no Vulkan loader, no Vulkan 1.3 or a missing extension. */
  static std::expected<std::unique_ptr<Instance>, std::string> create(InstanceOptions const &options);

  ~Instance();
  Instance(Instance const &) = delete;
  Instance &operator=(Instance const &) = delete;

  vk::raii::Instance &vulkan() noexcept { return instance_; }
  vk::raii::Context &context() noexcept { return context_; }

  /** @brief Whether the layer is loaded and its messenger is listening. */
  bool validationEnabled() const noexcept { return *messenger_ != vk::DebugUtilsMessengerEXT{}; }

  /** @brief The highest Vulkan version the loader supports (`VK_MAKE_API_VERSION` form). */
  std::uint32_t loaderVersion() const noexcept { return loaderVersion_; }

private:
  Instance(vk::raii::Context context, vk::raii::Instance instance, vk::raii::DebugUtilsMessengerEXT messenger,
           std::uint32_t loaderVersion) noexcept;

  // Destroyed in reverse: the messenger first, then the instance, then the loader.
  vk::raii::Context context_;
  vk::raii::Instance instance_;
  vk::raii::DebugUtilsMessengerEXT messenger_;
  std::uint32_t loaderVersion_;
};

} // namespace rhi
