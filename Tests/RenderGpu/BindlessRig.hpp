#pragma once

// What the tests of the bindless set share (BindlessTests.cpp, GpuTexturesTests.cpp): a fragment shader that samples `textures[i]` with
// `samplers[j]` from the push constants, a pipeline over the bindless layout, an offscreen target, and a way to draw and read back.

#include <array>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "Assets/AssetDatabase.hpp"
#include "Assets/AssetResources.hpp"
#include "GpuSupport.hpp"
#include "RHI/Barriers.hpp"
#include "RHI/Bindless.hpp"
#include "RHI/Frames.hpp"
#include "RHI/Offscreen.hpp"
#include "RHI/Resources.hpp"
#include "Shaders/ShaderBinary.hpp"
#include "Shaders/SlangImporter.hpp"
#include "Support/AssetFixtures.hpp"

using namespace rhi;
using namespace shaders;


namespace gpurig {

/** A full-screen triangle that shows `textures[push.texture]` sampled with `samplers[push.sampler]` over the whole target. */
constexpr char const *bindlessShader = R"([[vk::binding(0, 0)]] Texture2D<float4> textures[];
[[vk::binding(1, 0)]] SamplerState samplers[];

struct Push { uint texture; uint sampler; };
[[vk::push_constant]] ConstantBuffer<Push> push;

struct VertexOutput { float4 position : SV_Position; float2 uv : TEXCOORD0; };

[shader("vertex")]
VertexOutput vertexMain(uint vertexId : SV_VertexID) {
  float2 corner = float2(float((vertexId << 1) & 2), float(vertexId & 2));
  VertexOutput output;
  output.position = float4(corner * 2.0 - 1.0, 0.0, 1.0);
  output.uv = corner;
  return output;
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target {
  return textures[NonUniformResourceIndex(push.texture)].Sample(samplers[NonUniformResourceIndex(push.sampler)], input.uv);
}
)";

struct Push {
  std::uint32_t texture;
  std::uint32_t sampler;
};

struct Pixel {
  std::uint8_t r, g, b, a;
};

inline Pixel at(std::span<std::uint8_t const> pixels, std::uint32_t width, std::uint32_t x, std::uint32_t y) {
  std::size_t const i = (std::size_t{y} * width + x) * 4;
  return {pixels[i], pixels[i + 1], pixels[i + 2], pixels[i + 3]};
}

inline bool near(Pixel p, Pixel expected, int tolerance = 1) {
  return std::abs(int{p.r} - expected.r) <= tolerance && std::abs(int{p.g} - expected.g) <= tolerance &&
         std::abs(int{p.b} - expected.b) <= tolerance && std::abs(int{p.a} - expected.a) <= tolerance;
}

constexpr Pixel red{255, 0, 0, 255};
constexpr Pixel green{0, 255, 0, 255};
constexpr Pixel blue{0, 0, 255, 255};
constexpr Pixel white{255, 255, 255, 255};
constexpr Pixel black{0, 0, 0, 255};
constexpr Pixel magenta{255, 0, 255, 255};
constexpr Pixel grey{128, 128, 128, 255};

constexpr std::uint32_t side = 8;

inline std::vector<std::uint8_t> bytesOf(std::initializer_list<Pixel> pixels) {
  std::vector<std::uint8_t> bytes;
  for (Pixel const p : pixels) {
    bytes.insert(bytes.end(), {p.r, p.g, p.b, p.a});
  }
  return bytes;
}

/** A sampled image of `width` x `height` pixels with these bytes, copied by one submission that is waited for. */
inline Image makeTexture(Device &device, std::uint32_t width, std::uint32_t height, std::vector<std::uint8_t> const &rgba) {
  auto image = Image::create(device, ImageInfo{.extent = {width, height},
                                               .format = vk::Format::eR8G8B8A8Unorm,
                                               .usage = vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst});
  REQUIRE_MESSAGE(image.has_value(), image.error());
  auto staging = Buffer::create(device, BufferInfo{.size = rgba.size(), .usage = vk::BufferUsageFlagBits::eTransferSrc, .use = MemoryUse::Upload});
  REQUIRE_MESSAGE(staging.has_value(), staging.error());
  std::memcpy(staging->mapped(), rgba.data(), rgba.size());
  staging->flush();

  vk::raii::CommandPool pool(device.vulkan(), vk::CommandPoolCreateInfo{.flags = vk::CommandPoolCreateFlagBits::eTransient,
                                                                        .queueFamilyIndex = device.queueFamily()});
  vk::raii::CommandBuffers buffers(device.vulkan(), vk::CommandBufferAllocateInfo{.commandPool = *pool,
                                                                                  .level = vk::CommandBufferLevel::ePrimary,
                                                                                  .commandBufferCount = 1});
  vk::raii::CommandBuffer &commands = buffers.front();
  commands.begin(vk::CommandBufferBeginInfo{.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit});
  transitionImage(commands, image->handle(), vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal);
  commands.copyBufferToImage(staging->handle(), image->handle(), vk::ImageLayout::eTransferDstOptimal,
                             vk::BufferImageCopy{.imageSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor, .layerCount = 1},
                                                 .imageExtent = {width, height, 1}});
  transitionImage(commands, image->handle(), vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eShaderReadOnlyOptimal);
  commands.end();
  vk::raii::Fence fence(device.vulkan(), vk::FenceCreateInfo{});
  vk::CommandBufferSubmitInfo const commandInfo{.commandBuffer = *commands};
  device.queue().submit2(vk::SubmitInfo2{.commandBufferInfoCount = 1, .pCommandBufferInfos = &commandInfo}, *fence);
  REQUIRE(device.vulkan().waitForFences(*fence, vk::True, ~std::uint64_t{0}) == vk::Result::eSuccess);
  return std::move(*image);
}

/** A pipeline over the bindless layout, with no vertex input, for a colour target of this format. */
inline std::expected<vk::raii::Pipeline, std::string> makePipeline(Device &device, BindlessSet const &set, ShaderBinary const &binary, vk::Format colorFormat) {
  auto module = createShaderModule(device.vulkan(), binary);
  if (!module) {
    return std::unexpected(module.error());
  }
  std::array<vk::PipelineShaderStageCreateInfo, 2> const stages{{
      {.stage = vk::ShaderStageFlagBits::eVertex, .module = **module, .pName = "vertexMain"},
      {.stage = vk::ShaderStageFlagBits::eFragment, .module = **module, .pName = "fragmentMain"},
  }};
  vk::PipelineVertexInputStateCreateInfo const vertexInput{};
  vk::PipelineInputAssemblyStateCreateInfo const inputAssembly{.topology = vk::PrimitiveTopology::eTriangleList};
  vk::PipelineViewportStateCreateInfo const viewport{.viewportCount = 1, .scissorCount = 1};
  vk::PipelineRasterizationStateCreateInfo const raster{.polygonMode = vk::PolygonMode::eFill, .cullMode = vk::CullModeFlagBits::eNone,
                                                        .frontFace = vk::FrontFace::eCounterClockwise, .lineWidth = 1.0f};
  vk::PipelineMultisampleStateCreateInfo const multisample{.rasterizationSamples = vk::SampleCountFlagBits::e1};
  vk::PipelineColorBlendAttachmentState const attachment{
      .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG | vk::ColorComponentFlagBits::eB |
                        vk::ColorComponentFlagBits::eA};
  vk::PipelineColorBlendStateCreateInfo const blend{.attachmentCount = 1, .pAttachments = &attachment};
  std::array<vk::DynamicState, 2> const dynamic{vk::DynamicState::eViewport, vk::DynamicState::eScissor};
  vk::PipelineDynamicStateCreateInfo const dynamicState{.dynamicStateCount = 2, .pDynamicStates = dynamic.data()};
  vk::PipelineRenderingCreateInfo const rendering{.colorAttachmentCount = 1, .pColorAttachmentFormats = &colorFormat};
  try {
    return vk::raii::Pipeline(device.vulkan(), nullptr,
                              vk::GraphicsPipelineCreateInfo{
                                  .pNext = &rendering,
                                  .stageCount = 2,
                                  .pStages = stages.data(),
                                  .pVertexInputState = &vertexInput,
                                  .pInputAssemblyState = &inputAssembly,
                                  .pViewportState = &viewport,
                                  .pRasterizationState = &raster,
                                  .pMultisampleState = &multisample,
                                  .pColorBlendState = &blend,
                                  .pDynamicState = &dynamicState,
                                  .layout = set.pipelineLayout(),
                              });
  } catch (vk::SystemError const &error) {
    return std::unexpected(std::string("cannot make the pipeline: ") + error.what());
  }
}

/** The asset database around the one shader, as in ShaderTests.cpp. */
struct ShaderWorld {
  ShaderWorld() {
    setup.files.set("shaders/bindless.slang", bindlessShader);
    database = std::make_unique<assets::AssetDatabase>(setup.config());
    REQUIRE(database->addImporter(std::make_unique<SlangImporter>()));
    setup.files.files.rescan();
    database->scan();
    resources = std::make_unique<assets::AssetResources<ShaderBinary>>(*database, setup.bus, shaderDecoder());
  }

  /** Replace the shader's source; `edit()` makes the resources see it. */
  void put(std::string const &source) { setup.files.set("shaders/bindless.slang", source); }

  /** An edit of the files, seen by the database and delivered to the resources. */
  void edit() {
    database->apply(setup.files.files.rescan());
    database->waitIdle();
    database->update();
    setup.bus.dispatch();
  }

  support::Setup setup;
  std::unique_ptr<assets::AssetDatabase> database;
  std::unique_ptr<assets::AssetResources<ShaderBinary>> resources;
};

/** Everything a test draws with. */
struct Rig {
  Rig(gpu::World &world, std::unique_ptr<BindlessSet> bindless) : set(std::move(bindless)), loop(*world.device, 2) {}

  /** Record a draw of the whole target with `push`, into `frame`, with the rig's own pipeline or `use`. */
  void record(Frame const &frame, OffscreenTarget &to, Push push, vk::Pipeline use = {}) {
    vk::raii::CommandBuffer &commands = *frame.commands;
    to.beginRendering(commands, clearColor);
    vk::Extent2D const extent = to.extent();
    commands.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f});
    commands.setScissor(0, vk::Rect2D{{0, 0}, extent});
    set->bind(commands);
    commands.bindPipeline(vk::PipelineBindPoint::eGraphics, use ? use : *pipeline);
    commands.pushConstants<Push>(set->pipelineLayout(), BindlessSet::stages, 0, push);
    commands.draw(3, 1, 0, 0);
    to.endRendering(commands);
    to.recordReadback(commands);
  }

  /** Draw once into the rig's own target and return its pixels. `onFrame` runs after the frame begins, `onIdle` after the GPU has finished it. */
  std::vector<std::uint8_t> draw(Push push, vk::Pipeline use = {}) {
    Frame frame = loop.begin();
    if (onFrame) {
      onFrame(frame);
    }
    record(frame, *target, push, use);
    loop.submit(frame);
    loop.waitIdle();
    if (onIdle) {
      onIdle();
    }
    std::span<std::uint8_t const> const pixels = target->pixels();
    return {pixels.begin(), pixels.end()};
  }

  /** What a test adds to `draw`: the uploads of a frame before it draws, and the collection of what has completed after it. */
  /** What the target is cleared to before a draw. */
  std::array<float, 4> clearColor{0.0f, 0.0f, 0.0f, 0.0f};
  std::function<void(Frame const &)> onFrame;
  std::function<void()> onIdle;
  ShaderWorld shaders;
  std::unique_ptr<BindlessSet> set;
  FrameLoop loop;
  std::optional<OffscreenTarget> target;
  vk::raii::Pipeline pipeline{nullptr};
};

/** The rig, or nothing and the reason for a test to say `skipped`. */
inline std::unique_ptr<Rig> makeRig(gpu::World &world, std::string &skipReason, std::uint32_t maxTextures = 4096) {
  auto set = BindlessSet::create(*world.device, {.maxTextures = maxTextures, .anisotropy = 1.0f});
  REQUIRE_MESSAGE(set.has_value(), set.error());
  auto rig = std::make_unique<Rig>(world, std::move(*set));
  auto shader = rig->shaders.resources->acquire("shaders/bindless.slang");
  if (!shader.isReady() && shader.error().contains("Slang library was not found")) {
    skipReason = shader.error();
    return nullptr;
  }
  REQUIRE_MESSAGE(shader.isReady(), shader.error());
  auto target = OffscreenTarget::create(*world.device, {side, side});
  REQUIRE_MESSAGE(target.has_value(), target.error());
  rig->target.emplace(std::move(*target));
  auto pipeline = makePipeline(*world.device, *rig->set, *shader, rig->target->format());
  REQUIRE_MESSAGE(pipeline.has_value(), pipeline.error());
  rig->pipeline = std::move(*pipeline);
  return rig;
}

constexpr std::uint32_t nearestClamp = static_cast<std::uint32_t>(SamplerKind::NearestClamp);
constexpr std::uint32_t linearClamp = static_cast<std::uint32_t>(SamplerKind::LinearClamp);

} // namespace gpurig
