#include "RHI/Bindless.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <format>
#include <span>

#include "Assert/Assert.hpp"
#include "Logging/Log.hpp"
#include "RHI/Barriers.hpp"

namespace rhi {

namespace {

logging::Channel const bindlessChannel{"render.bindless"};

/** What a GPU that reported no limit gets. */
constexpr std::uint32_t unknownLimitTextures = 1024;

/** The size of the two default images, in pixels on a side. */
constexpr std::uint32_t defaultSide = 2;

/** A tiny RGBA8 image in the GPU's memory, ready to be sampled, made with one submission that is waited for. */
std::expected<Image, std::string> makeDefaultImage(Device &device, std::span<std::uint8_t const> rgba) {
  auto image = Image::create(device, ImageInfo{.extent = {defaultSide, defaultSide},
                                               .format = vk::Format::eR8G8B8A8Unorm,
                                               .usage = vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst});
  if (!image) {
    return std::unexpected(image.error());
  }
  auto staging = Buffer::create(device, BufferInfo{.size = rgba.size(), .usage = vk::BufferUsageFlagBits::eTransferSrc, .use = MemoryUse::Upload});
  if (!staging) {
    return std::unexpected(staging.error());
  }
  std::memcpy(staging->mapped(), rgba.data(), rgba.size());
  staging->flush();
  try {
    vk::raii::CommandPool pool(device.vulkan(), vk::CommandPoolCreateInfo{.flags = vk::CommandPoolCreateFlagBits::eTransient,
                                                                          .queueFamilyIndex = device.queueFamily()});
    vk::raii::CommandBuffers buffers(device.vulkan(), vk::CommandBufferAllocateInfo{.commandPool = *pool,
                                                                                    .level = vk::CommandBufferLevel::ePrimary,
                                                                                    .commandBufferCount = 1});
    vk::raii::CommandBuffer &commands = buffers.front();
    commands.begin(vk::CommandBufferBeginInfo{.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit});
    transitionImage(commands, image->handle(), vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal);
    vk::BufferImageCopy const region{.imageSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor, .layerCount = 1},
                                     .imageExtent = {defaultSide, defaultSide, 1}};
    commands.copyBufferToImage(staging->handle(), image->handle(), vk::ImageLayout::eTransferDstOptimal, region);
    transitionImage(commands, image->handle(), vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eShaderReadOnlyOptimal);
    commands.end();

    vk::raii::Fence fence(device.vulkan(), vk::FenceCreateInfo{});
    vk::CommandBufferSubmitInfo const commandInfo{.commandBuffer = *commands};
    device.queue().submit2(vk::SubmitInfo2{.commandBufferInfoCount = 1, .pCommandBufferInfos = &commandInfo}, *fence);
    if (device.vulkan().waitForFences(*fence, vk::True, ~std::uint64_t{0}) != vk::Result::eSuccess) {
      return std::unexpected("waiting for the default images to be copied failed");
    }
  } catch (vk::SystemError const &error) {
    return std::unexpected(std::string("cannot make the default images: ") + error.what());
  }
  return std::move(*image);
}

vk::raii::Sampler makeSampler(Device &device, SamplerKind kind, float anisotropy) {
  bool const linear = kind == SamplerKind::LinearRepeat || kind == SamplerKind::LinearClamp;
  bool const repeat = kind == SamplerKind::LinearRepeat || kind == SamplerKind::NearestRepeat;
  vk::Filter const filter = linear ? vk::Filter::eLinear : vk::Filter::eNearest;
  vk::SamplerAddressMode const address = repeat ? vk::SamplerAddressMode::eRepeat : vk::SamplerAddressMode::eClampToEdge;
  bool const anisotropic = linear && anisotropy > 1.0f && device.caps().samplerAnisotropy;
  return vk::raii::Sampler(device.vulkan(), vk::SamplerCreateInfo{
                                                .magFilter = filter,
                                                .minFilter = filter,
                                                .mipmapMode = linear ? vk::SamplerMipmapMode::eLinear : vk::SamplerMipmapMode::eNearest,
                                                .addressModeU = address,
                                                .addressModeV = address,
                                                .addressModeW = address,
                                                .anisotropyEnable = anisotropic ? vk::True : vk::False,
                                                .maxAnisotropy = anisotropic ? std::min(anisotropy, device.caps().maxSamplerAnisotropy) : 1.0f,
                                                .minLod = 0.0f,
                                                .maxLod = vk::LodClampNone,
                                                .borderColor = vk::BorderColor::eFloatTransparentBlack,
                                            });
}

} // namespace

std::uint32_t bindlessTextureCount(std::uint32_t requested, std::uint32_t deviceLimit) noexcept {
  std::uint32_t const limit = deviceLimit == 0 ? unknownLimitTextures : deviceLimit;
  return std::min(std::max(requested, minimumBindlessTextures), limit);
}

std::expected<std::unique_ptr<BindlessSet>, std::string> BindlessSet::create(Device &device, Options const &options) {
  DeviceCaps const &caps = device.caps();
  std::uint32_t const textures = bindlessTextureCount(options.maxTextures, caps.maxBindlessSampledImages);
  std::uint32_t const samplers = caps.maxBindlessSamplers == 0 ? samplerCapacity : std::min(samplerCapacity, caps.maxBindlessSamplers);
  if (samplers < samplerKindCount) {
    return std::unexpected(std::format("the GPU allows {} samplers in one set and the engine needs {}", samplers, samplerKindCount));
  }

  std::unique_ptr<BindlessSet> set(new BindlessSet(device));
  set->samplerCount_ = samplers;
  set->slots_ = std::make_shared<SlotTable>(textures);
  try {
    // The layout: both bindings are partially bound and updated after they are bound.
    std::array<vk::DescriptorSetLayoutBinding, 2> const bindings{{
        {.binding = 0, .descriptorType = vk::DescriptorType::eSampledImage, .descriptorCount = textures, .stageFlags = stages},
        {.binding = 1, .descriptorType = vk::DescriptorType::eSampler, .descriptorCount = samplers, .stageFlags = stages},
    }};
    constexpr vk::DescriptorBindingFlags bindingFlag = vk::DescriptorBindingFlagBits::ePartiallyBound | vk::DescriptorBindingFlagBits::eUpdateAfterBind;
    std::array<vk::DescriptorBindingFlags, 2> const bindingFlags{bindingFlag, bindingFlag};
    vk::DescriptorSetLayoutBindingFlagsCreateInfo const flagsInfo{.bindingCount = 2, .pBindingFlags = bindingFlags.data()};
    set->setLayout_ = vk::raii::DescriptorSetLayout(device.vulkan(), vk::DescriptorSetLayoutCreateInfo{
                                                                         .pNext = &flagsInfo,
                                                                         .flags = vk::DescriptorSetLayoutCreateFlagBits::eUpdateAfterBindPool,
                                                                         .bindingCount = 2,
                                                                         .pBindings = bindings.data()});

    vk::DescriptorSetLayout const layout = *set->setLayout_;
    vk::PushConstantRange const push{.stageFlags = stages, .offset = 0, .size = pushConstantBytes};
    set->pipelineLayout_ = vk::raii::PipelineLayout(device.vulkan(), vk::PipelineLayoutCreateInfo{
                                                                         .setLayoutCount = 1, .pSetLayouts = &layout, .pushConstantRangeCount = 1, .pPushConstantRanges = &push});

    // One set from a pool of its own. The raii set frees itself to the pool, which therefore has to allow that.
    std::array<vk::DescriptorPoolSize, 2> const sizes{{{vk::DescriptorType::eSampledImage, textures}, {vk::DescriptorType::eSampler, samplers}}};
    set->pool_ = vk::raii::DescriptorPool(
        device.vulkan(), vk::DescriptorPoolCreateInfo{.flags = vk::DescriptorPoolCreateFlagBits::eUpdateAfterBind | vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
                                                      .maxSets = 1,
                                                      .poolSizeCount = 2,
                                                      .pPoolSizes = sizes.data()});
    vk::raii::DescriptorSets sets(device.vulkan(), vk::DescriptorSetAllocateInfo{.descriptorPool = *set->pool_, .descriptorSetCount = 1, .pSetLayouts = &layout});
    set->set_ = std::move(sets.front());
  } catch (vk::SystemError const &error) {
    return std::unexpected(std::string("cannot make the bindless set: ") + error.what());
  }

  // The two images that the first two slots show: a magenta and black checker for what is missing, a grey for what is loading.
  constexpr std::array<std::uint8_t, 16> checker{255, 0, 255, 255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 0, 255, 255};
  constexpr std::array<std::uint8_t, 16> grey{128, 128, 128, 255, 128, 128, 128, 255, 128, 128, 128, 255, 128, 128, 128, 255};
  auto missing = makeDefaultImage(device, checker);
  if (!missing) {
    return std::unexpected(missing.error());
  }
  auto loading = makeDefaultImage(device, grey);
  if (!loading) {
    return std::unexpected(loading.error());
  }
  set->missing_ = std::move(*missing);
  set->loading_ = std::move(*loading);

  // The reserved slots are the first two a fresh table hands out, in order.
  auto const first = set->slots_->acquire();
  auto const second = set->slots_->acquire();
  ENGINE_CHECK(first && second && first->index == missingTexture && second->index == loadingTexture, "a fresh slot table did not hand out slots 0 and 1");
  try {
    set->writeImage(missingTexture, set->missing_.view());
    set->writeImage(loadingTexture, set->loading_.view());
    set->anisotropy_ = std::clamp(options.anisotropy, 1.0f, caps.maxSamplerAnisotropy);
    std::lock_guard lock(set->mutex_);
    set->writeSamplers();
  } catch (vk::SystemError const &error) {
    return std::unexpected(std::string("cannot write the bindless set: ") + error.what());
  }
  logging::info(bindlessChannel, "bindless set: {} textures, {} samplers, anisotropy {}", textures, samplers, set->anisotropy_);
  return set;
}

BindlessSet::~BindlessSet() = default;

void BindlessSet::bind(vk::raii::CommandBuffer &commands, vk::PipelineBindPoint bindPoint) const {
  commands.bindDescriptorSets(bindPoint, *pipelineLayout_, 0, *set_, {});
}

void BindlessSet::writeImage(std::uint32_t index, vk::ImageView view) {
  vk::DescriptorImageInfo const info{.imageView = view, .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal};
  vk::WriteDescriptorSet const write{.dstSet = *set_,
                                     .dstBinding = 0,
                                     .dstArrayElement = index,
                                     .descriptorCount = 1,
                                     .descriptorType = vk::DescriptorType::eSampledImage,
                                     .pImageInfo = &info};
  std::lock_guard lock(mutex_);
  device_.vulkan().updateDescriptorSets(write, {});
}

void BindlessSet::writeSamplers() {
  // One sampler for each kind; the entries beyond the kinds repeat the first, so that any index in the table is a sampler.
  std::vector<vk::raii::Sampler> made;
  made.reserve(samplerKindCount);
  for (std::uint32_t kind = 0; kind < samplerKindCount; ++kind) {
    made.push_back(makeSampler(device_, static_cast<SamplerKind>(kind), anisotropy_));
  }
  std::vector<vk::DescriptorImageInfo> infos(samplerCount_);
  for (std::uint32_t i = 0; i < samplerCount_; ++i) {
    infos[i].sampler = *made[i < samplerKindCount ? i : 0];
  }
  device_.vulkan().updateDescriptorSets(vk::WriteDescriptorSet{.dstSet = *set_,
                                                              .dstBinding = 1,
                                                              .dstArrayElement = 0,
                                                              .descriptorCount = samplerCount_,
                                                              .descriptorType = vk::DescriptorType::eSampler,
                                                              .pImageInfo = infos.data()},
                                        {});
  // A frame in flight may still use the old samplers.
  for (vk::raii::Sampler &old : samplers_) {
    device_.retirer().retireObject(std::move(old));
  }
  samplers_ = std::move(made);
}

std::optional<Slot> BindlessSet::acquire() {
  std::optional<Slot> const slot = slots_->acquire();
  if (slot) {
    writeImage(slot->index, loading_.view());
  }
  return slot;
}

bool BindlessSet::write(Slot slot, vk::ImageView view) {
  if (!slots_->isLive(slot) || slot.index < reservedSlots) {
    return false;
  }
  writeImage(slot.index, view);
  return true;
}

bool BindlessSet::showMissing(Slot slot) {
  if (!slots_->isLive(slot) || slot.index < reservedSlots) {
    return false;
  }
  writeImage(slot.index, missing_.view());
  return true;
}

bool BindlessSet::release(Slot slot) {
  if (slot.index < reservedSlots || !slots_->release(slot)) {
    return false;
  }
  writeImage(slot.index, missing_.view());
  // The index goes back to the table when the frame in progress has completed, whatever happens to the set by then.
  device_.retirer().retire([table = slots_, index = slot.index]() noexcept { table->reclaim(index); });
  return true;
}

void BindlessSet::setAnisotropy(float anisotropy) {
  std::lock_guard lock(mutex_);
  anisotropy_ = std::clamp(anisotropy, 1.0f, device_.caps().maxSamplerAnisotropy);
  writeSamplers();
}

float BindlessSet::anisotropy() const {
  std::lock_guard lock(mutex_);
  return anisotropy_;
}

} // namespace rhi
