// Shaders on a real GPU: a Slang file imported through the asset database, a pipeline made from its SPIR-V, a triangle drawn to an
// offscreen image and read back, and the pipeline made again when the shader changes. No window.

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "Assets/AssetDatabase.hpp"
#include "Assets/AssetResources.hpp"
#include "GpuSupport.hpp"
#include "RHI/Frames.hpp"
#include "RHI/Offscreen.hpp"
#include "Shaders/ShaderBinary.hpp"
#include "Shaders/SlangImporter.hpp"
#include "Support/AssetFixtures.hpp"

using namespace rhi;
using namespace shaders;

namespace {

/** A triangle over the top-left half of the image, in a colour that comes from an included file. */
std::string triangleSource() {
  return R"(#include "tint.slang"

struct VertexOutput { float4 position : SV_Position; };

[shader("vertex")]
VertexOutput vertexMain(uint vertexId : SV_VertexID) {
  float2 corners[3] = { float2(-1.0, -1.0), float2(1.0, -1.0), float2(-1.0, 1.0) };
  VertexOutput output;
  output.position = float4(corners[vertexId], 0.0, 1.0);
  return output;
}

[shader("fragment")]
float4 fragmentMain() : SV_Target { return float4(tint(), 1.0); }
)";
}

std::string tintSource(char const *rgb) { return std::string("float3 tint() { return float3(") + rgb + "); }\n"; }

/** A pipeline for the triangle: no vertex input, the colour format of the offscreen target, viewport and scissor set by the commands. */
std::expected<vk::raii::Pipeline, std::string> makePipeline(Device &device, ShaderBinary const &binary, vk::Format colorFormat) {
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
    vk::raii::PipelineLayout layout(device.vulkan(), vk::PipelineLayoutCreateInfo{});
    vk::GraphicsPipelineCreateInfo const info{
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
        .layout = *layout,
    };
    // The layout is only needed while the pipeline is made: a pipeline keeps what it needs.
    return vk::raii::Pipeline(device.vulkan(), nullptr, info);
  } catch (vk::SystemError const &error) {
    return std::unexpected(std::string("cannot make the pipeline: ") + error.what());
  }
}

struct Pixel {
  std::uint8_t r, g, b, a;
};

Pixel at(std::span<std::uint8_t const> pixels, std::uint32_t width, std::uint32_t x, std::uint32_t y) {
  std::size_t const i = (std::size_t{y} * width + x) * 4;
  return {pixels[i], pixels[i + 1], pixels[i + 2], pixels[i + 3]};
}

bool near(Pixel p, Pixel expected, int tolerance = 1) {
  return std::abs(int{p.r} - expected.r) <= tolerance && std::abs(int{p.g} - expected.g) <= tolerance &&
         std::abs(int{p.b} - expected.b) <= tolerance && std::abs(int{p.a} - expected.a) <= tolerance;
}

/** Draw the triangle with `pipeline` into the target and return its pixels. */
std::vector<std::uint8_t> draw(Device &device, FrameLoop &loop, OffscreenTarget &target, vk::raii::Pipeline const &pipeline) {
  Frame frame = loop.begin();
  target.beginRendering(*frame.commands, {0.2f, 1.0f, 0.0f, 0.6f});
  vk::Extent2D const extent = target.extent();
  frame.commands->setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f});
  frame.commands->setScissor(0, vk::Rect2D{{0, 0}, extent});
  frame.commands->bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline);
  frame.commands->draw(3, 1, 0, 0);
  target.endRendering(*frame.commands);
  target.recordReadback(*frame.commands);
  loop.submit(frame);
  loop.waitIdle();
  (void)device;
  std::span<std::uint8_t const> const pixels = target.pixels();
  return {pixels.begin(), pixels.end()};
}

struct ShaderWorld {
  ShaderWorld() {
    setup.files.set("shaders/tint.slang", tintSource("1.0, 0.5, 0.25"));
    setup.files.set("shaders/triangle.slang", triangleSource());
    database = std::make_unique<assets::AssetDatabase>(setup.config());
    REQUIRE(database->addImporter(std::make_unique<SlangImporter>()));
    setup.files.files.rescan();
    database->scan();
    resources = std::make_unique<assets::AssetResources<ShaderBinary>>(*database, setup.bus, shaderDecoder());
  }

  void frame() {
    database->apply(setup.files.files.rescan());
    database->waitIdle();
    database->update();
    setup.bus.dispatch();
  }

  support::Setup setup;
  std::unique_ptr<assets::AssetDatabase> database;
  std::unique_ptr<assets::AssetResources<ShaderBinary>> resources;
};

} // namespace

TEST_CASE("a_module_that_is_not_spirv_is_refused_with_a_reason_before_the_driver_sees_it") {
  GPU_WORLD(world);
  ShaderBinary garbage;
  garbage.spirv.assign(64, 0xAB);
  auto const module = createShaderModule(world.device->vulkan(), garbage);
  REQUIRE_FALSE(module.has_value());
  CHECK(module.error().contains("not SPIR-V"));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_triangle_drawn_from_an_imported_shader_covers_half_the_image_in_the_shaders_colour") {
  GPU_WORLD(world);
  ShaderWorld shaders;
  auto shader = shaders.resources->acquire("shaders/triangle.slang");
  if (!shader.isReady() && shader.error().contains("Slang library was not found")) {
    MESSAGE("skipped: no Slang compiler here: ", shader.error());
    return;
  }
  REQUIRE_MESSAGE(shader.isReady(), shader.error());

  FrameLoop loop(*world.device, 2);
  auto target = OffscreenTarget::create(*world.device, {64, 64});
  REQUIRE(target.has_value());
  auto pipeline = makePipeline(*world.device, *shader, target->format());
  REQUIRE_MESSAGE(pipeline.has_value(), pipeline.error());

  std::vector<std::uint8_t> const pixels = draw(*world.device, loop, *target, *pipeline);
  // 0.25 of 255 is 63.75 and 0.5 is 127.5: the conversion may go either way, so a tolerance of one.
  CHECK(near(at(pixels, 64, 2, 2), {255, 128, 64, 255}));
  CHECK(near(at(pixels, 64, 20, 10), {255, 128, 64, 255}));
  // The other half is what the clear left: (0.2, 1, 0, 0.6) is exactly (51, 255, 0, 153).
  CHECK(near(at(pixels, 64, 61, 61), {51, 255, 0, 153}, 0));
  CHECK(near(at(pixels, 64, 60, 40), {51, 255, 0, 153}, 0));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("an_edit_to_a_shader_or_to_a_file_it_includes_changes_the_picture_and_a_broken_edit_keeps_the_last_one") {
  GPU_WORLD(world);
  ShaderWorld shaders;
  auto shader = shaders.resources->acquire("shaders/triangle.slang");
  if (!shader.isReady() && shader.error().contains("Slang library was not found")) {
    MESSAGE("skipped: no Slang compiler here: ", shader.error());
    return;
  }
  REQUIRE_MESSAGE(shader.isReady(), shader.error());

  FrameLoop loop(*world.device, 2);
  auto target = OffscreenTarget::create(*world.device, {64, 64});
  REQUIRE(target.has_value());

  // The pipeline of the shader's version it was made from, rebuilt when the version goes up; the old pipeline is retired.
  std::optional<vk::raii::Pipeline> pipeline;
  std::uint32_t builtFrom = 0;
  auto const refresh = [&] {
    if (pipeline && builtFrom == shader.version()) {
      return;
    }
    auto made = makePipeline(*world.device, *shader, target->format());
    REQUIRE_MESSAGE(made.has_value(), made.error());
    if (pipeline) {
      world.device->retirer().retireObject(std::move(*pipeline));
    }
    pipeline.emplace(std::move(*made));
    builtFrom = shader.version();
  };

  refresh();
  CHECK(near(at(draw(*world.device, loop, *target, *pipeline), 64, 2, 2), {255, 128, 64, 255}));

  // The included file changes: the shader is imported again, and the next pipeline draws the new colour.
  shaders.setup.files.set("shaders/tint.slang", tintSource("0.0, 1.0, 0.0"));
  shaders.frame();
  refresh();
  CHECK(near(at(draw(*world.device, loop, *target, *pipeline), 64, 2, 2), {0, 255, 0, 255}));

  // A mistake: the old shader stays, and the picture does not change.
  std::uint32_t const goodVersion = shader.version();
  shaders.setup.files.set("shaders/tint.slang", "float3 tint( { return 1; }\n");
  shaders.frame();
  CHECK(shader.version() == goodVersion);
  CHECK(shaders.database->info("shaders/triangle.slang")->status == assets::Status::Failed);
  refresh();
  CHECK(near(at(draw(*world.device, loop, *target, *pipeline), 64, 2, 2), {0, 255, 0, 255}));

  // The fix.
  shaders.setup.files.set("shaders/tint.slang", tintSource("0.0, 0.0, 1.0"));
  shaders.frame();
  refresh();
  CHECK(near(at(draw(*world.device, loop, *target, *pipeline), 64, 2, 2), {0, 0, 255, 255}));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}
