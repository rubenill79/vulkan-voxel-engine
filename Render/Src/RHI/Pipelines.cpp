#include "RHI/Pipelines.hpp"

#include <array>
#include <cstring>
#include <fstream>
#include <span>
#include <thread>
#include <utility>

#include "Assert/Assert.hpp"
#include "Logging/Log.hpp"
#include "Math/Hash.hpp"

namespace rhi {

namespace {

logging::Channel const pipelineChannel{"render.pipelines"};

void addString(math::Hasher64 &hasher, std::string const &text) noexcept {
  hasher.add(static_cast<std::uint64_t>(text.size()));
  hasher.update(text.data(), text.size());
}

} // namespace

std::uint64_t descriptionKey(GraphicsPipelineDesc const &desc) noexcept {
  math::Hasher64 hasher(0x5049504Cull);
  addString(hasher, desc.shader);
  addString(hasher, desc.vertexEntry);
  addString(hasher, desc.fragmentEntry);
  hasher.add(static_cast<std::int32_t>(desc.colorFormat));
  hasher.add(static_cast<std::int32_t>(desc.depthFormat));
  hasher.add(static_cast<std::int32_t>(desc.depthCompare));
  hasher.add(static_cast<std::uint8_t>(desc.depthWrite ? 1 : 0));
  hasher.add(static_cast<std::uint32_t>(static_cast<VkCullModeFlags>(desc.cull)));
  hasher.add(static_cast<std::int32_t>(desc.frontFace));
  hasher.add(static_cast<std::int32_t>(desc.topology));
  hasher.add(static_cast<std::uint8_t>(desc.alphaBlend ? 1 : 0));
  if (desc.additive) {
    // After everything that was always there, and only when on: a description that does not use it has the key it had before the field existed.
    hasher.add(static_cast<std::uint8_t>(1));
  }
  return hasher.digest();
}

std::uint64_t pipelineKey(GraphicsPipelineDesc const &desc, std::uint32_t shaderVersion) noexcept {
  math::Hasher64 hasher(0x4B455950ull);
  hasher.add(descriptionKey(desc));
  hasher.add(shaderVersion);
  return hasher.digest();
}

bool pipelineCacheMatches(std::span<std::uint8_t const> data, std::uint32_t vendorId, std::uint32_t deviceId, std::array<std::uint8_t, VK_UUID_SIZE> const &uuid) noexcept {
  // VkPipelineCacheHeaderVersionOne: length, version, vendor, device, then the 16 bytes of the driver's cache UUID.
  constexpr std::size_t headerSize = 16 + VK_UUID_SIZE;
  if (data.size() < headerSize) {
    return false;
  }
  auto const word = [&](std::size_t at) {
    std::uint32_t value = 0;
    std::memcpy(&value, data.data() + at, sizeof(value));
    return value;
  };
  return word(0) >= headerSize && word(4) == 1 && word(8) == vendorId && word(12) == deviceId && std::memcmp(data.data() + 16, uuid.data(), VK_UUID_SIZE) == 0;
}

// ---- State shared with the jobs ----

struct PipelineLibrary::Shared {
  struct Outcome {
    std::uint64_t entry = 0;
    std::uint32_t version = 0;
    std::optional<vk::raii::Pipeline> pipeline;
    std::string error;
  };

  Device *device = nullptr;
  vk::PipelineLayout layout{};
  std::optional<vk::raii::PipelineCache> cache;
  std::filesystem::path cacheFile;
  std::mutex mutex;
  std::vector<Outcome> outcomes;
  std::atomic<std::uint32_t> inFlight{0};
};

struct PipelineLibrary::Entry {
  GraphicsPipelineDesc desc;
  resources::Ref<shaders::ShaderBinary> shader;
  std::optional<vk::raii::Pipeline> pipeline;
  std::uint32_t builtVersion = 0;
  std::uint32_t failedVersion = 0;
  bool building = false;
  bool warnedNotReady = false;
};

namespace {

/** The build itself, on a job: the module from the SPIR-V, the pipeline from the cache. */
std::expected<vk::raii::Pipeline, std::string> buildPipeline(Device &device, vk::PipelineLayout layout, vk::raii::PipelineCache const &cache, GraphicsPipelineDesc const &desc,
                                                              shaders::ShaderBinary const &binary) {
  if (binary.find(desc.vertexEntry) == nullptr || binary.find(desc.fragmentEntry) == nullptr) {
    return std::unexpected(std::format("the shader '{}' has no entry points '{}' and '{}'", desc.shader, desc.vertexEntry, desc.fragmentEntry));
  }
  auto module = shaders::createShaderModule(device.vulkan(), binary);
  if (!module) {
    return std::unexpected(module.error());
  }
  std::array<vk::PipelineShaderStageCreateInfo, 2> const stages{{
      {.stage = vk::ShaderStageFlagBits::eVertex, .module = **module, .pName = desc.vertexEntry.c_str()},
      {.stage = vk::ShaderStageFlagBits::eFragment, .module = **module, .pName = desc.fragmentEntry.c_str()},
  }};
  vk::PipelineVertexInputStateCreateInfo const vertexInput{};
  vk::PipelineInputAssemblyStateCreateInfo const inputAssembly{.topology = desc.topology};
  vk::PipelineViewportStateCreateInfo const viewport{.viewportCount = 1, .scissorCount = 1};
  vk::PipelineRasterizationStateCreateInfo const raster{
      .polygonMode = vk::PolygonMode::eFill, .cullMode = desc.cull, .frontFace = desc.frontFace, .lineWidth = 1.0f};
  vk::PipelineMultisampleStateCreateInfo const multisample{.rasterizationSamples = vk::SampleCountFlagBits::e1};
  bool const hasDepth = desc.depthFormat != vk::Format::eUndefined;
  vk::PipelineDepthStencilStateCreateInfo const depth{
      .depthTestEnable = hasDepth ? vk::True : vk::False,
      .depthWriteEnable = hasDepth && desc.depthWrite ? vk::True : vk::False,
      .depthCompareOp = desc.depthCompare,
  };
  vk::PipelineColorBlendAttachmentState attachment{.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                                                                       vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA};
  if (desc.additive) {
    attachment.blendEnable = vk::True;
    attachment.srcColorBlendFactor = vk::BlendFactor::eOne;
    attachment.dstColorBlendFactor = vk::BlendFactor::eOne;
    attachment.colorBlendOp = vk::BlendOp::eAdd;
    attachment.srcAlphaBlendFactor = vk::BlendFactor::eOne;
    attachment.dstAlphaBlendFactor = vk::BlendFactor::eOne;
    attachment.alphaBlendOp = vk::BlendOp::eAdd;
  } else if (desc.alphaBlend) {
    attachment.blendEnable = vk::True;
    attachment.srcColorBlendFactor = vk::BlendFactor::eSrcAlpha;
    attachment.dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
    attachment.colorBlendOp = vk::BlendOp::eAdd;
    attachment.srcAlphaBlendFactor = vk::BlendFactor::eOne;
    attachment.dstAlphaBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
    attachment.alphaBlendOp = vk::BlendOp::eAdd;
  }
  bool const hasColor = desc.colorFormat != vk::Format::eUndefined;
  vk::PipelineColorBlendStateCreateInfo const blend{.attachmentCount = hasColor ? 1u : 0u, .pAttachments = hasColor ? &attachment : nullptr};
  std::array<vk::DynamicState, 2> const dynamic{vk::DynamicState::eViewport, vk::DynamicState::eScissor};
  vk::PipelineDynamicStateCreateInfo const dynamicState{.dynamicStateCount = 2, .pDynamicStates = dynamic.data()};
  vk::PipelineRenderingCreateInfo const rendering{.colorAttachmentCount = hasColor ? 1u : 0u,
                                                  .pColorAttachmentFormats = hasColor ? &desc.colorFormat : nullptr,
                                                  .depthAttachmentFormat = desc.depthFormat};
  try {
    return vk::raii::Pipeline(device.vulkan(), cache,
                              vk::GraphicsPipelineCreateInfo{
                                  .pNext = &rendering,
                                  .stageCount = 2,
                                  .pStages = stages.data(),
                                  .pVertexInputState = &vertexInput,
                                  .pInputAssemblyState = &inputAssembly,
                                  .pViewportState = &viewport,
                                  .pRasterizationState = &raster,
                                  .pMultisampleState = &multisample,
                                  .pDepthStencilState = hasDepth ? &depth : nullptr,
                                  .pColorBlendState = &blend,
                                  .pDynamicState = &dynamicState,
                                  .layout = layout,
                              });
  } catch (vk::SystemError const &error) {
    return std::unexpected(std::format("the driver refused the pipeline: {}", error.what()));
  }
}

std::vector<std::uint8_t> readFile(std::filesystem::path const &path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return {};
  }
  return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

} // namespace

// ---- PipelineLibrary ----

std::expected<std::unique_ptr<PipelineLibrary>, std::string> PipelineLibrary::create(Device &device, vk::PipelineLayout layout, jobs::JobSystem &jobs,
                                                                                     assets::AssetResources<shaders::ShaderBinary> &shaders, Options options) {
  auto shared = std::make_shared<Shared>();
  shared->device = &device;
  shared->layout = layout;
  shared->cacheFile = options.cacheFile;

  std::vector<std::uint8_t> initial;
  std::uint64_t loaded = 0;
  if (!options.cacheFile.empty()) {
    initial = readFile(options.cacheFile);
    vk::PhysicalDeviceProperties const properties = device.physical().getProperties();
    std::array<std::uint8_t, VK_UUID_SIZE> uuid{};
    std::memcpy(uuid.data(), properties.pipelineCacheUUID.data(), VK_UUID_SIZE);
    if (!initial.empty() && !pipelineCacheMatches(initial, properties.vendorID, properties.deviceID, uuid)) {
      logging::info(pipelineChannel, "the pipeline cache '{}' was made by another driver or device, or is damaged: it is dropped", options.cacheFile.string());
      initial.clear();
    }
    loaded = initial.size();
  }
  try {
    shared->cache.emplace(device.vulkan(), vk::PipelineCacheCreateInfo{.initialDataSize = initial.size(), .pInitialData = initial.empty() ? nullptr : initial.data()});
  } catch (vk::SystemError const &error) {
    return std::unexpected(std::format("cannot make the pipeline cache: {}", error.what()));
  }
  std::unique_ptr<PipelineLibrary> library(new PipelineLibrary(device, jobs, shaders, std::move(shared)));
  library->stats_.cacheBytesLoaded = loaded;
  return library;
}

PipelineLibrary::PipelineLibrary(Device &device, jobs::JobSystem &jobs, assets::AssetResources<shaders::ShaderBinary> &shaders, std::shared_ptr<Shared> shared)
    : device_(device), jobs_(jobs), shaders_(shaders), shared_(std::move(shared)) {}

PipelineLibrary::~PipelineLibrary() {
  waitIdle();
  saveCache();
}

void PipelineLibrary::queueBuild(Entry &entry) {
  shaders::ShaderBinary const *const binary = entry.shader.get();
  if (binary == nullptr) {
    return;
  }
  entry.building = true;
  shared_->inFlight.fetch_add(1, std::memory_order_relaxed);
  std::uint32_t const version = entry.shader.version();
  std::uint64_t const key = descriptionKey(entry.desc);
  // The job gets a copy of what it needs: it never touches the resource, which belongs to the owner thread.
  jobs_.submit(
      [shared = shared_, desc = entry.desc, snapshot = std::make_shared<shaders::ShaderBinary const>(*binary), key, version]() noexcept {
        Shared::Outcome outcome;
        outcome.entry = key;
        outcome.version = version;
        auto built = buildPipeline(*shared->device, shared->layout, *shared->cache, desc, *snapshot);
        if (built) {
          outcome.pipeline.emplace(std::move(*built));
        } else {
          outcome.error = std::move(built.error());
        }
        std::lock_guard lock(shared->mutex);
        shared->outcomes.push_back(std::move(outcome));
        shared->inFlight.fetch_sub(1, std::memory_order_release);
      },
      jobs::Priority::Background, "pipeline build");
}

vk::Pipeline PipelineLibrary::get(GraphicsPipelineDesc const &desc) {
  std::uint64_t const key = descriptionKey(desc);
  auto found = entries_.find(key);
  if (found == entries_.end()) {
    auto entry = std::make_unique<Entry>();
    entry->desc = desc;
    entry->shader = shaders_.acquire(desc.shader);
    found = entries_.emplace(key, std::move(entry)).first;
  }
  Entry &entry = *found->second;
  ENGINE_CHECK(entry.desc == desc, "two pipeline descriptions with the same key");
  if (!(entry.desc == desc)) {
    return {};
  }
  if (entry.pipeline) {
    return **entry.pipeline;
  }
  if (!entry.building && entry.shader.version() != entry.failedVersion) {
    // `queueBuild` does nothing while the shader has no module to build from.
    queueBuild(entry);
  }
  ++stats_.notReady;
  if (!entry.warnedNotReady) {
    entry.warnedNotReady = true;
    logging::info(pipelineChannel, "the pipeline for '{}' is not ready: its draws are skipped until it is built", desc.shader);
  }
  return {};
}

void PipelineLibrary::install() {
  std::vector<Shared::Outcome> outcomes;
  {
    std::lock_guard lock(shared_->mutex);
    outcomes.swap(shared_->outcomes);
  }
  for (Shared::Outcome &outcome : outcomes) {
    auto const found = entries_.find(outcome.entry);
    if (found == entries_.end()) {
      continue;
    }
    Entry &entry = *found->second;
    entry.building = false;
    if (outcome.pipeline) {
      if (entry.pipeline) {
        // Frames in flight may still use the old one: it goes to the retirer, which frees it once they have completed.
        device_.retirer().retireObject(std::move(*entry.pipeline));
        ++stats_.swapped;
      }
      entry.pipeline = std::move(outcome.pipeline);
      entry.builtVersion = outcome.version;
      ++stats_.built;
    } else {
      entry.failedVersion = outcome.version;
      ++stats_.failed;
      logging::error(pipelineChannel, "the pipeline for '{}' could not be built{}: {}", entry.desc.shader, entry.pipeline ? " (the last good one stays)" : "", outcome.error);
    }
  }
}

void PipelineLibrary::update() {
  install();
  for (auto &[key, holder] : entries_) {
    Entry &entry = *holder;
    std::uint32_t const version = entry.shader.version();
    if (!entry.building && entry.pipeline && version != entry.builtVersion && version != entry.failedVersion) {
      queueBuild(entry);
    }
  }
  if (shared_->inFlight.load(std::memory_order_acquire) == 0 && stats_.built > builtAtLastSave_) {
    saveCache();
  }
}

void PipelineLibrary::waitIdle() {
  while (shared_->inFlight.load(std::memory_order_acquire) > 0) {
    jobs_.runQueued();
    std::this_thread::yield();
  }
  install();
}

bool PipelineLibrary::saveCache() {
  builtAtLastSave_ = stats_.built;
  if (shared_->cacheFile.empty()) {
    return false;
  }
  std::vector<std::uint8_t> const data = shared_->cache->getData();
  if (data.empty()) {
    return false;
  }
  std::filesystem::path const temporary = shared_->cacheFile.string() + ".tmp";
  std::error_code ec;
  std::filesystem::create_directories(shared_->cacheFile.parent_path(), ec);
  {
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<char const *>(data.data()), static_cast<std::streamsize>(data.size()));
    if (!out) {
      logging::warning(pipelineChannel, "the pipeline cache could not be written to '{}'", temporary.string());
      return false;
    }
  }
  std::filesystem::rename(temporary, shared_->cacheFile, ec);
  if (ec) {
    logging::warning(pipelineChannel, "the pipeline cache could not be renamed to '{}': {}", shared_->cacheFile.string(), ec.message());
    return false;
  }
  ++stats_.cacheSaves;
  return true;
}

PipelineStats PipelineLibrary::stats() const {
  PipelineStats result = stats_;
  result.entries = static_cast<std::uint32_t>(entries_.size());
  result.inFlight = shared_->inFlight.load(std::memory_order_relaxed);
  return result;
}

} // namespace rhi
