#pragma once

#include <atomic>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

#include "Assets/AssetResources.hpp"
#include "Jobs/JobSystem.hpp"
#include "RHI/Device.hpp"
#include "Shaders/ShaderBinary.hpp"

/**
 * @file
 * Graphics pipelines as a cache keyed by what they are made from (Docs/adr/010-drawing-a-scene.md, section B): a description, and the
 * version of the shader resource that it uses. A pipeline is built on a job and installed at a frame boundary; an edit of the shader
 * builds a new one beside the old and retires the old; a build that fails keeps the last good one; and the driver's compiled form is
 * kept in a pipeline cache file between runs.
 */
namespace rhi {

/**
 * @brief What a graphics pipeline is. There is no vertex input (vertices are pulled by address), dynamic rendering (the formats of the
 * attachments, no render pass), and a viewport and scissor that are always dynamic.
 */
struct GraphicsPipelineDesc {
  /** The virtual path of the `.slang` file; its module holds both entry points. */
  std::string shader;
  std::string vertexEntry = "vertexMain";
  std::string fragmentEntry = "fragmentMain";
  /** The one colour attachment's format, or `eUndefined` for none. */
  vk::Format colorFormat = vk::Format::eUndefined;
  /** The depth attachment's format, or `eUndefined` for no depth test. The engine's depth is reverse-Z: `eGreater`, cleared to 0. */
  vk::Format depthFormat = vk::Format::eUndefined;
  vk::CompareOp depthCompare = vk::CompareOp::eGreater;
  bool depthWrite = true;
  vk::CullModeFlagBits cull = vk::CullModeFlagBits::eNone;
  vk::FrontFace frontFace = vk::FrontFace::eCounterClockwise;
  vk::PrimitiveTopology topology = vk::PrimitiveTopology::eTriangleList;
  /** Source-over blending on the colour attachment. */
  bool alphaBlend = false;
  /**
   * Additive blending on the colour attachment: the fragment's colour is added to what is there (`src + dst`, in colour and in alpha), so that two draws that overlap add their light
   * (ADR 021: stars). It wins over `alphaBlend` when both are set. **It is part of the key only when it is on**, so that every key made before it existed is what it was.
   */
  bool additive = false;

  bool operator==(GraphicsPipelineDesc const &) const = default;
};

/** @brief xxHash64 of every field of the description, for finding it again (the same on every machine). */
std::uint64_t descriptionKey(GraphicsPipelineDesc const &desc) noexcept;

/** @brief `descriptionKey` and the version of the shader resource: what a built pipeline was made from. A new shader version is a new key. */
std::uint64_t pipelineKey(GraphicsPipelineDesc const &desc, std::uint32_t shaderVersion) noexcept;

/**
 * @brief The driver's own identification at the start of a `VkPipelineCache` blob, as the specification lays it out: whether `data` was
 * made by this device and driver. A cache that fails this is dropped and remade, never an error.
 */
bool pipelineCacheMatches(std::span<std::uint8_t const> data, std::uint32_t vendorId, std::uint32_t deviceId, std::array<std::uint8_t, VK_UUID_SIZE> const &uuid) noexcept;

struct PipelineStats {
  /** Descriptions that were asked for. */
  std::uint32_t entries = 0;
  /** Builds on jobs that have not finished. */
  std::uint32_t inFlight = 0;
  /** Pipelines installed (the first of each and every rebuild), and the ones that replaced another. */
  std::uint64_t built = 0;
  std::uint64_t swapped = 0;
  /** Builds that failed; the last good pipeline, if any, stays. */
  std::uint64_t failed = 0;
  /** Calls of `get` that found no pipeline ready (the draw is skipped by the caller). */
  std::uint64_t notReady = 0;
  /** The size of the cache file read at the start (0 for none or a refused one) and the number of times it was written. */
  std::uint64_t cacheBytesLoaded = 0;
  std::uint64_t cacheSaves = 0;
};

/**
 * @brief The library: `get` on the thread that runs the frames, builds on the job system's `Background` priority. Destroy it before the
 * job system and the device; it waits for the builds in flight and saves the cache.
 */
class PipelineLibrary {
public:
  struct Options {
    /** The pipeline cache file (`<state>/cache/pipelines.bin`); empty for no file. */
    std::filesystem::path cacheFile;
  };

  /**
   * @brief `layout` is the pipeline layout every pipeline is made over (the bindless set's); it must outlive the library.
   * The reason for a failure is a sentence.
   */
  static std::expected<std::unique_ptr<PipelineLibrary>, std::string> create(Device &device, vk::PipelineLayout layout, jobs::JobSystem &jobs,
                                                                             assets::AssetResources<shaders::ShaderBinary> &shaders, Options options);

  ~PipelineLibrary();
  PipelineLibrary(PipelineLibrary const &) = delete;
  PipelineLibrary &operator=(PipelineLibrary const &) = delete;

  /**
   * @brief The pipeline for `desc` if one is ready, else a null handle and its build is queued (once). The handle stays valid until the
   * next `update` that installs a rebuild, and the old pipeline is retired through the device, so a frame that already recorded it is safe.
   */
  vk::Pipeline get(GraphicsPipelineDesc const &desc);

  /**
   * @brief At a frame boundary, after `FrameLoop::begin`: install the builds that have finished (retiring what they replace), begin the
   * rebuild of any pipeline whose shader has a new version, and write the cache file once everything has settled.
   */
  void update();

  /** @brief Wait for the builds in flight (running queued jobs on this thread if the pool has no worker for them) and install them. */
  void waitIdle();

  /** @brief Write the cache now. False if there is no file, nothing to write or the write failed (said on the log). */
  bool saveCache();

  PipelineStats stats() const;

private:
  struct Shared;
  struct Entry;
  PipelineLibrary(Device &device, jobs::JobSystem &jobs, assets::AssetResources<shaders::ShaderBinary> &shaders, std::shared_ptr<Shared> shared);

  void queueBuild(Entry &entry);
  void install();

  Device &device_;
  jobs::JobSystem &jobs_;
  assets::AssetResources<shaders::ShaderBinary> &shaders_;
  std::shared_ptr<Shared> shared_;
  std::unordered_map<std::uint64_t, std::unique_ptr<Entry>> entries_;
  PipelineStats stats_;
  std::uint64_t builtAtLastSave_ = 0;
};

} // namespace rhi
