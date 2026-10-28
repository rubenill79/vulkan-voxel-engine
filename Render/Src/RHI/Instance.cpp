#include "RHI/Instance.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <vector>

#include "Logging/Log.hpp"
#include "RHI/Validation.hpp"

namespace rhi {

namespace {

logging::Channel const renderChannel{"render"};

constexpr char const *validationLayer = "VK_LAYER_KHRONOS_validation";

/**
 * The layer's callback. Its parameters are the C types: Vulkan-Hpp's older headers (Ubuntu 24.04's 1.3.275) declare the messenger's
 * callback with them and its newer ones with their own `vk::` enums; the two are the same on the wire, so the pointer is cast to
 * whichever the headers in use ask for, below.
 */
VKAPI_ATTR VkBool32 VKAPI_CALL onValidationMessage(VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT types,
                                                   VkDebugUtilsMessengerCallbackDataEXT const *data, void *) {
  logging::Level const level = validationLevel(static_cast<vk::DebugUtilsMessageSeverityFlagBitsEXT>(severity));
  logging::Channel const channel = validationChannel();
  // The text is made only if the line will be written: the layer is chatty at the verbose level.
  if (channel.enabled(level) && data != nullptr) {
    logging::write(channel, level,
                   formatValidationMessage(vk::DebugUtilsMessageTypeFlagsEXT(static_cast<vk::DebugUtilsMessageTypeFlagsEXT::MaskType>(types)),
                                           data->pMessageIdName, data->pMessage));
  }
  return VK_FALSE;
}

/** The callback as whatever pointer type the Vulkan headers in use declare (through the generic function type, which is exempt from the cast warning). */
auto asCallback(PFN_vkDebugUtilsMessengerCallbackEXT callback) {
  return reinterpret_cast<decltype(vk::DebugUtilsMessengerCreateInfoEXT::pfnUserCallback)>(reinterpret_cast<void (*)()>(callback));
}

bool hasName(std::vector<vk::ExtensionProperties> const &list, char const *name) {
  return std::ranges::any_of(list, [name](vk::ExtensionProperties const &p) { return std::strcmp(p.extensionName, name) == 0; });
}

} // namespace

Instance::Instance(vk::raii::Context context, vk::raii::Instance instance, vk::raii::DebugUtilsMessengerEXT messenger,
                   std::uint32_t loaderVersion, bool syncValidation) noexcept
    : context_(std::move(context)), instance_(std::move(instance)), messenger_(std::move(messenger)), loaderVersion_(loaderVersion),
      syncValidation_(syncValidation) {}

Instance::~Instance() = default;

std::expected<std::unique_ptr<Instance>, std::string> Instance::create(InstanceOptions const &options) {
  try {
    vk::raii::Context context;
    std::uint32_t const loaderVersion = context.enumerateInstanceVersion();
    if (loaderVersion < VK_API_VERSION_1_3) {
      return std::unexpected(std::format("the Vulkan loader supports {}.{} and the engine needs 1.3", VK_API_VERSION_MAJOR(loaderVersion),
                                         VK_API_VERSION_MINOR(loaderVersion)));
    }

    std::vector<char const *> layers;
    std::vector<char const *> extensions(options.extensions.begin(), options.extensions.end());
    bool validation = options.validation;
    bool syncValidation = false;
    if (validation) {
      std::vector<vk::LayerProperties> const available = context.enumerateInstanceLayerProperties();
      bool const found = std::ranges::any_of(available, [](vk::LayerProperties const &p) { return std::strcmp(p.layerName, validationLayer) == 0; });
      if (found && hasName(context.enumerateInstanceExtensionProperties(), VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) {
        layers.push_back(validationLayer);
        extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        if (options.syncValidation) {
          // The setting travels in the instance's `pNext`, through an extension that the loader or the layer provides.
          std::string const layerName = validationLayer;
          if (hasName(context.enumerateInstanceExtensionProperties(), VK_EXT_LAYER_SETTINGS_EXTENSION_NAME) ||
              hasName(context.enumerateInstanceExtensionProperties(layerName), VK_EXT_LAYER_SETTINGS_EXTENSION_NAME)) {
            extensions.push_back(VK_EXT_LAYER_SETTINGS_EXTENSION_NAME);
            syncValidation = true;
          } else {
            logging::warning(renderChannel, "render.sync_validation is on but the Vulkan loader has no {}: running without it", VK_EXT_LAYER_SETTINGS_EXTENSION_NAME);
          }
        }
      } else {
        logging::warning(renderChannel, "render.validation is on but {} is not installed (the Vulkan SDK has it): running without", validationLayer);
        validation = false;
      }
    }

    vk::ApplicationInfo const application{
        .pApplicationName = options.application.c_str(),
        .applicationVersion = 1,
        .pEngineName = "engine",
        .engineVersion = 1,
        .apiVersion = VK_API_VERSION_1_3,
    };
    vk::Bool32 const settingValue = vk::True;
    vk::LayerSettingEXT const syncSetting{
        .pLayerName = validationLayer,
        .pSettingName = "validate_sync",
        .type = vk::LayerSettingTypeEXT::eBool32,
        .valueCount = 1,
        .pValues = &settingValue,
    };
    vk::LayerSettingsCreateInfoEXT const settings{.settingCount = 1, .pSettings = &syncSetting};
    vk::InstanceCreateInfo const info{
        .pNext = syncValidation ? &settings : nullptr,
        .pApplicationInfo = &application,
        .enabledLayerCount = static_cast<std::uint32_t>(layers.size()),
        .ppEnabledLayerNames = layers.data(),
        .enabledExtensionCount = static_cast<std::uint32_t>(extensions.size()),
        .ppEnabledExtensionNames = extensions.data(),
    };
    vk::raii::Instance instance(context, info);

    vk::raii::DebugUtilsMessengerEXT messenger(nullptr);
    if (validation) {
      vk::DebugUtilsMessengerCreateInfoEXT const messengerInfo{
          .messageSeverity = vk::DebugUtilsMessageSeverityFlagBitsEXT::eVerbose | vk::DebugUtilsMessageSeverityFlagBitsEXT::eInfo |
                             vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning | vk::DebugUtilsMessageSeverityFlagBitsEXT::eError,
          .messageType = vk::DebugUtilsMessageTypeFlagBitsEXT::eGeneral | vk::DebugUtilsMessageTypeFlagBitsEXT::eValidation |
                         vk::DebugUtilsMessageTypeFlagBitsEXT::ePerformance,
          .pfnUserCallback = asCallback(&onValidationMessage),
      };
      messenger = vk::raii::DebugUtilsMessengerEXT(instance, messengerInfo);
    }

    logging::info(renderChannel, "Vulkan instance: loader {}.{}.{}, validation {}{}", VK_API_VERSION_MAJOR(loaderVersion),
                  VK_API_VERSION_MINOR(loaderVersion), VK_API_VERSION_PATCH(loaderVersion), validation ? "on" : "off",
                  syncValidation ? " with synchronization validation" : "");
    return std::unique_ptr<Instance>(new Instance(std::move(context), std::move(instance), std::move(messenger), loaderVersion, syncValidation));
  } catch (vk::SystemError const &error) {
    return std::unexpected(std::format("cannot make a Vulkan instance: {}", error.what()));
  } catch (std::exception const &error) {
    // vk::raii::Context throws a plain exception when there is no Vulkan loader on the machine.
    return std::unexpected(std::format("cannot load Vulkan: {}", error.what()));
  }
}

} // namespace rhi
