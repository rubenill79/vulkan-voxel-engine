#include "Engine/Renderer.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>
#include <glm/glm.hpp>
#include <vulkan/vulkan_raii.hpp>

#include "Engine/FaceDirections.hpp"
#include "Engine/Image.hpp"
#include "Engine/ImageFile.hpp"

namespace {

constexpr uint32_t MAX_FRAMES_IN_FLIGHT = 2;
constexpr uint32_t MAX_MATERIALS = 1024;
// The per-frame draw buffers start with room for this many draws and double when they fill up.
constexpr uint32_t MIN_DRAW_CAPACITY = 1024;

// Matches GlobalUniforms in the shader. The lights are vec4s (w unused) so that the layout is the same under
// every packing rule.
struct GlobalUniforms {
  alignas(16) glm::mat4 view;
  alignas(16) glm::mat4 proj;
  alignas(16) glm::vec4 sunDirection;
  alignas(16) glm::vec4 sunColor;
  alignas(16) glm::vec4 ambientColor;
  alignas(16) glm::mat4 sunViewProjection;
  // x: how far to push a surface along its normal before looking it up in the shadow map (world units),
  // y: the size of a shadow map texel in texture coordinates, z: a depth bias (in the map's 0 to 1 depth
  // units), w: 1 if the sun casts shadows.
  alignas(16) glm::vec4 shadowParams;
  // See common.slang for what these hold.
  alignas(16) glm::vec4 cameraPosition;
  alignas(16) glm::vec4 skyColor;
  alignas(16) glm::vec4 fogParams;
  alignas(16) glm::vec4 cloudParams;
  alignas(16) glm::vec4 cloudLayout;
  alignas(16) glm::vec4 cloudMore;
  alignas(16) glm::vec4 cameraRight;
  alignas(16) glm::vec4 cameraUp;
  alignas(16) glm::vec4 cameraForward;
  alignas(16) glm::vec4 skyHorizon;
  alignas(16) glm::vec4 moonDirection;
  alignas(16) glm::vec4 skyParams;
  alignas(16) glm::vec4 waterParams;
  alignas(16) glm::vec4 moonColor;
  alignas(16) glm::vec4 cloudShape;
  // xyz: the heights of the surfaces that have a reflection this frame.
  alignas(16) glm::vec4 mirrorHeights;
  // x: how many there are, yz: one over the size of the picture the water is in, in pixels, w: how much the ripples move a
  // reflection.
  alignas(16) glm::vec4 mirrorParams;
  // x: 1 while a reflection is being drawn, y: the height it is cut off at (what is under it is not drawn).
  alignas(16) glm::vec4 mirrorClip;
  // x: 1 if there is haze, y: how thick it is at height 0 (one over the visibility, in blocks), z: one over how high it reaches, w: how
  // much mist lies low over the land at sunrise and sunset.
  alignas(16) glm::vec4 airParams;
  // x: how bright the shafts of light are (0: the sun's light in the air is not worked out with shadows), z: how far along a ray they
  // are worked out, in blocks.
  alignas(16) glm::vec4 shaftParams;
  // xy: the point the chunks dissolve into the far terrain around, z: where the dissolving starts, w: where the chunks are gone.
  alignas(16) glm::vec4 fadeParams;
  // x: how many samples a pixel has.
  alignas(16) glm::vec4 fadeMore;
  // The weather (see common.slang). x: how much it is set by hand, y: the wetness set by hand, z: the snow set by hand (negative: as the
  // climate says), w: the height it falls from.
  alignas(16) glm::vec4 weatherParams;
  // xy: where the fronts' pattern is, z: what is added to their wetness, w: 1 if there are fronts.
  alignas(16) glm::vec4 weatherFront;
  // xy: the corner of the climate map, z: the size of its cells, w: how much snow has settled on the ground.
  alignas(16) glm::vec4 weatherGrid;
  // xy: where the camera looks, z and w: how much rain and snow there is, compared with the usual.
  alignas(16) glm::vec4 weatherView;
  // xy: the middle of the area the weather is set by hand in, z and w: out to where it is all there, and where it ends.
  alignas(16) glm::vec4 weatherHand;
  // x: how wet the ground is, y: how hard it rains where the camera looks.
  alignas(16) glm::vec4 weatherSurface;
  // x: 1 if the world's surfaces are lit as materials (see Renderer::setTerrainPbr()).
  alignas(16) glm::vec4 materialParams;
  // x: how much the depth of the water shows in it (0 to 1: see Water::depthShading), y: the caustics (Water::caustics), z: the shore foam (Water::foam), w: the swell (Water::swell).
  alignas(16) glm::vec4 waterDepth;
  // x: how much the water varies from place to place (Water::variation).
  alignas(16) glm::vec4 waterMore;
  // x: how much the plants sway in the wind (0 to 1: see Renderer::setPlantSway()).
  alignas(16) glm::vec4 plantParams;
  // The tiles of foliage that sways, a bit for each (see World::getSwayTiles()).
  alignas(16) glm::uvec4 swayTiles;
  // x: 1 if the sun's shadows are traced, y: the tangent of the sun's half angle, z: how many rays at the edge of a shadow, w: how far they go (see common.slang).
  alignas(16) glm::vec4 rayTracingParams;
  // x: 1 if reflections are traced, y: how far they go.
  alignas(16) glm::vec4 rayTracingMore;
  // x: how many lamps shine, y: how many of them (the nearest) cast shadows found with rays, z: the strength of the lamps' glow, w: 1 if water and ice show the lamps' shine.
  alignas(16) glm::vec4 lightParams;
  // x: how much brighter than white the lights are drawn (1 on an SDR display), y: what a highlight is brought down to, z: where that starts (see displayParams in common.slang).
  alignas(16) glm::vec4 displayParams;
  // x: how many emitters of smoke, steam and sparks there are, y: how much of their particles is drawn (see particles.slang).
  alignas(16) glm::vec4 particleParams;
  // The emitters, the nearest first, four vec4s each (see common.slang).
  alignas(16) std::array<glm::vec4, MAX_PARTICLE_EMITTERS * 4> particleEmitters;
  // The lamps, the nearest first: xyz where each is and w how far it reaches, and its color (with its brightness).
  alignas(16) std::array<glm::vec4, MAX_POINT_LIGHTS> lightPositions;
  alignas(16) std::array<glm::vec4, MAX_POINT_LIGHTS> lightColors;
  // The climate map (see Weather::climate).
  alignas(16) std::array<glm::vec4, WEATHER_GRID * WEATHER_GRID> weatherClimate;
};

// How far along its normal, in shadow map texels, a surface is moved before the shadow lookup, and how much
// closer to the sun, in texels' worth of depth, it is pushed. Both fight shadow acne.
constexpr float SHADOW_NORMAL_OFFSET_TEXELS = 1.5f;
constexpr float SHADOW_DEPTH_BIAS_TEXELS = 1.0f;
constexpr uint32_t NO_BATCH = UINT32_MAX;

// The rain and the snow are drops in boxes of a few sizes around where the camera looks, this many in each (precip.slang has the same numbers).
constexpr uint32_t PRECIPITATION_BOXES = 6;
constexpr uint32_t PRECIPITATION_PER_BOX = 48000;

// How many parts the pictures occlusion culling works from have: the camera's across and down, and the sun's (square, like
// the shadow map) on each side.
constexpr uint32_t OCCLUSION_WIDTH = 256;
constexpr uint32_t OCCLUSION_HEIGHT = 144;
constexpr uint32_t SHADOW_OCCLUSION_SIZE = 256;

// The GPU clock is read at these points of a frame's commands, in this order.
constexpr uint32_t TIMESTAMPS_PER_FRAME = 14;
constexpr uint32_t STAMP_START = 0;
constexpr uint32_t STAMP_UPLOADS_DONE = 1;
constexpr uint32_t STAMP_SHADOW_DONE = 2;
constexpr uint32_t STAMP_MIRROR_DONE = 3; // after the clouds' pattern and the reflections of the water
constexpr uint32_t STAMP_IMAGE_READY = 4; // written at the stage that waits for the swap chain image
constexpr uint32_t STAMP_SCENE_DONE = 5;
constexpr uint32_t STAMP_END = 6;
// Inside the scene's rendering, between STAMP_IMAGE_READY and STAMP_SCENE_DONE.
constexpr uint32_t STAMP_SKY_DONE = 7;
constexpr uint32_t STAMP_BACKDROP_DONE = 8;
constexpr uint32_t STAMP_OPAQUE_DONE = 9;
constexpr uint32_t STAMP_TRANSLUCENT_DONE = 10;
constexpr uint32_t STAMP_CLOUDS_DONE = 11;
constexpr uint32_t STAMP_CULL_DONE = 12; // after the GPU's culling of the chunks (between STAMP_UPLOADS_DONE and STAMP_SHADOW_DONE)
constexpr uint32_t STAMP_UPSCALE_START = 13; // before the upscaler's passes (they end at STAMP_SCENE_DONE)

// Meshes whose corner is this far past the range of the rays are still in what they are traced against (a chunk's origin is its corner, its box reaches 32 to 56 blocks).
constexpr float RAY_RANGE_MARGIN = 64.0f;
// How far above a mirror's plane the reflection is cut off: the top of the water is exactly at the plane, and must not be in it.
constexpr float MIRROR_CLIP_MARGIN = 0.02f;
// How far along a ray the shafts of light are worked out, in blocks (the air beyond it is taken to be lit).
constexpr float SHAFT_DISTANCE = 3000.0f;
// How much a ripple moves the reflection in it, in fractions of the picture, for a surface normal that leans one unit sideways (they lean a fraction of that).
constexpr float MIRROR_RIPPLE_MOVE = 0.25f;

// The part of a reflection's picture that is drawn, in pixels: the fractions (left, top, right, bottom) rounded outwards to steps of 8 pixels.
vk::Rect2D mirrorRect(glm::vec4 const &area, vk::Extent2D extent) {
  constexpr uint32_t STEP = 8;
  auto down = [](float value, uint32_t size) {
    return std::min(static_cast<uint32_t>(std::max(std::floor(value * static_cast<float>(size)), 0.0f)), size - 1) / STEP * STEP;
  };
  auto up = [](float value, uint32_t size) {
    return std::min((static_cast<uint32_t>(std::max(std::ceil(value * static_cast<float>(size)), 1.0f)) + STEP - 1) / STEP * STEP, size);
  };
  uint32_t const x0 = down(area.x, extent.width);
  uint32_t const y0 = down(area.y, extent.height);
  uint32_t const x1 = std::min(std::max(up(area.z, extent.width), x0 + 1), extent.width);
  uint32_t const y1 = std::min(std::max(up(area.w, extent.height), y0 + 1), extent.height);
  return vk::Rect2D{{static_cast<int32_t>(x0), static_cast<int32_t>(y0)}, {x1 - x0, y1 - y0}};
}

} // namespace

Renderer::Renderer(Window const &window, Context const &context, Device const &device,
                   std::filesystem::path const &shaderDirectory, uint32_t shadowMapSize)
    : window(window), context(context), device(device), shadowMapSize(shadowMapSize),
      swapchain(device, context, window), pipeline(device, swapchain, shaderDirectory),
      modelRenderer(device, swapchain, shaderDirectory, *pipeline.getGlobalSetLayout(), MAX_FRAMES_IN_FLIGHT),
      cloudMap(device, shaderDirectory, pipeline.getGlobalSetLayout(), MAX_FRAMES_IN_FLIGHT),
      airMap(device, shaderDirectory, pipeline.getGlobalSetLayout(), MAX_FRAMES_IN_FLIGHT),
      skyMap(device, shaderDirectory, pipeline.getGlobalSetLayout(), MAX_FRAMES_IN_FLIGHT),
      mirrorMap(device, MAX_FRAMES_IN_FLIGHT), meshPool(device, MAX_FRAMES_IN_FLIGHT + 1),
      gpuDraws(device, shaderDirectory, meshPool, MAX_FRAMES_IN_FLIGHT),
      occlusionReducer(device, shaderDirectory, MAX_FRAMES_IN_FLIGHT, OCCLUSION_WIDTH, OCCLUSION_HEIGHT, false, true),
      shadowReducer(device, shaderDirectory, MAX_FRAMES_IN_FLIGHT, SHADOW_OCCLUSION_SIZE, SHADOW_OCCLUSION_SIZE, true, false),
      occlusion(OcclusionBuffer::Kind::Camera, OCCLUSION_WIDTH, OCCLUSION_HEIGHT),
      shadowOcclusion(OcclusionBuffer::Kind::Sun, SHADOW_OCCLUSION_SIZE, SHADOW_OCCLUSION_SIZE) {
  maxDrawIndirectCount = device.getPhysicalDevice().getProperties().limits.maxDrawIndirectCount;
  this->shaderDirectory = shaderDirectory;
  if (device.supportsRayTracing()) {
    rayTracing = std::make_unique<RayTracing>(device, meshPool, MAX_FRAMES_IN_FLIGHT);
  }
  createUpscaler();
  dlssLibraryPresent = Dlss::isLibraryPresent();
  xessLibraryPresent = Xess::isLibraryPresent();
  fsr3LibraryPresent = Fsr3::isLibraryPresent();
  createDescriptorPool();
  mirrorScale = std::clamp(water.resolution, 0.25f, 1.0f);
  mirrorMap.create(swapchain.getRenderExtent(), mirrorScale, swapchain.getSceneFormat(), swapchain.getDepthFormat());
  createGlobalUniforms();
  createSyncObjects();
  createTimestampQueries();
  createClouds();
}

void Renderer::createClouds() {
  // Each sheet is a quad with corners from -1 to 1 whose z says which sheet it is (the shader turns that into a
  // height); the indices are in threes of triangles per sheet so that a sheet can be drawn by itself, in the order
  // that puts the farthest first.
  std::array<glm::vec3, 4 * Clouds::LAYERS> corners;
  std::array<uint32_t, 6 * Clouds::LAYERS> indices;
  for (uint32_t sheet = 0; sheet < Clouds::LAYERS; ++sheet) {
    float z = static_cast<float>(sheet);
    corners[sheet * 4 + 0] = {-1.0f, -1.0f, z};
    corners[sheet * 4 + 1] = {1.0f, -1.0f, z};
    corners[sheet * 4 + 2] = {1.0f, 1.0f, z};
    corners[sheet * 4 + 3] = {-1.0f, 1.0f, z};
    uint32_t first = sheet * 4;
    uint32_t order[6] = {first, first + 1, first + 2, first, first + 2, first + 3};
    std::copy(std::begin(order), std::end(order), indices.begin() + sheet * 6);
  }
  constexpr auto hostVisible = vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
  cloudVertexBuffer = Buffer(device, sizeof(corners), vk::BufferUsageFlagBits::eVertexBuffer, hostVisible);
  cloudVertexBuffer.write(corners.data(), sizeof(corners));
  cloudIndexBuffer = Buffer(device, sizeof(indices), vk::BufferUsageFlagBits::eIndexBuffer, hostVisible);
  cloudIndexBuffer.write(indices.data(), sizeof(indices));
}

Renderer::~Renderer() {
  device.waitIdle();
}

void Renderer::createDescriptorPool() {
  // A global descriptor set for the camera and one for each mirror, in each frame slot; each has the uniforms, the shadow
  // map, the reflections and the shafts of light (combined image samplers) and the clouds' pattern.
  constexpr uint32_t GLOBAL_SETS = MAX_FRAMES_IN_FLIGHT * (1 + MAX_MIRRORS);
  std::vector<vk::DescriptorPoolSize> poolSize{{.type = vk::DescriptorType::eUniformBuffer, .descriptorCount = GLOBAL_SETS},
                                               {.type = vk::DescriptorType::eCombinedImageSampler, .descriptorCount = 2 * MAX_MATERIALS + 5 * GLOBAL_SETS},
                                               {.type = vk::DescriptorType::eSampledImage, .descriptorCount = GLOBAL_SETS}};
  if (rayTracing) {
    poolSize.push_back({.type = vk::DescriptorType::eAccelerationStructureKHR, .descriptorCount = GLOBAL_SETS});
    poolSize.push_back({.type = vk::DescriptorType::eStorageBuffer, .descriptorCount = GLOBAL_SETS});
  }
  vk::DescriptorPoolCreateInfo poolInfo{.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
                                        .maxSets = GLOBAL_SETS + MAX_MATERIALS,
                                        .poolSizeCount = static_cast<uint32_t>(poolSize.size()),
                                        .pPoolSizes = poolSize.data()};
  descriptorPool = vk::raii::DescriptorPool(device.getDevice(), poolInfo);
}

void Renderer::createGlobalUniforms() {
  constexpr auto hostVisible = vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
  for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
    globalUniformBuffers.emplace_back(device, sizeof(GlobalUniforms), vk::BufferUsageFlagBits::eUniformBuffer,
                                      hostVisible);
    globalUniformBuffers.back().map();
    shadowMaps.emplace_back(device, shadowMapSize);
  }
  for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT * MAX_MIRRORS; i++) {
    mirrorUniformBuffers.emplace_back(device, sizeof(GlobalUniforms), vk::BufferUsageFlagBits::eUniformBuffer,
                                      hostVisible);
    mirrorUniformBuffers.back().map();
  }

  std::vector<vk::DescriptorSetLayout> layouts(MAX_FRAMES_IN_FLIGHT, *pipeline.getGlobalSetLayout());
  vk::DescriptorSetAllocateInfo allocInfo{.descriptorPool = descriptorPool,
                                          .descriptorSetCount = static_cast<uint32_t>(layouts.size()),
                                          .pSetLayouts = layouts.data()};
  globalDescriptorSets = device.getDevice().allocateDescriptorSets(allocInfo);
  std::vector<vk::DescriptorSetLayout> mirrorLayouts(MAX_FRAMES_IN_FLIGHT * MAX_MIRRORS, *pipeline.getGlobalSetLayout());
  vk::DescriptorSetAllocateInfo mirrorAllocInfo{.descriptorPool = descriptorPool,
                                                .descriptorSetCount = static_cast<uint32_t>(mirrorLayouts.size()),
                                                .pSetLayouts = mirrorLayouts.data()};
  mirrorDescriptorSets = device.getDevice().allocateDescriptorSets(mirrorAllocInfo);

  // What a global descriptor set holds: the uniforms, the shadow map of the frame slot, the clouds' pattern and the
  // reflections (a mirror's own set names a stand-in for them: what it draws has no water that shows them).
  auto write = [&](vk::DescriptorSet set, Buffer const &uniforms, size_t frame, vk::ImageView reflections,
                   vk::ImageView shafts, vk::ImageLayout shaftsLayout) {
    vk::DescriptorBufferInfo bufferInfo{.buffer = uniforms.getBuffer(), .offset = 0, .range = sizeof(GlobalUniforms)};
    vk::WriteDescriptorSet descriptorWrite{.dstSet = set,
                                           .dstBinding = 0,
                                           .dstArrayElement = 0,
                                           .descriptorCount = 1,
                                           .descriptorType = vk::DescriptorType::eUniformBuffer,
                                           .pBufferInfo = &bufferInfo};

    // The shadow map is left in this layout by the shadow pass, before the scene samples it.
    vk::DescriptorImageInfo shadowInfo{.sampler = shadowMaps[frame].getSampler(),
                                       .imageView = shadowMaps[frame].getImageView(),
                                       .imageLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal};
    vk::WriteDescriptorSet shadowWrite{.dstSet = set,
                                       .dstBinding = 1,
                                       .dstArrayElement = 0,
                                       .descriptorCount = 1,
                                       .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                                       .pImageInfo = &shadowInfo};

    // The clouds' pattern is baked at the start of the frame, and stays in the General layout.
    vk::DescriptorImageInfo cloudMapInfo{.imageView = cloudMap.getImageView(static_cast<uint32_t>(frame)),
                                         .imageLayout = vk::ImageLayout::eGeneral};
    vk::WriteDescriptorSet cloudMapWrite{.dstSet = set,
                                         .dstBinding = 2,
                                         .dstArrayElement = 0,
                                         .descriptorCount = 1,
                                         .descriptorType = vk::DescriptorType::eSampledImage,
                                         .pImageInfo = &cloudMapInfo};

    // The reflections are read in the ShaderReadOnly layout: they are put there when they have been drawn.
    vk::DescriptorImageInfo mirrorInfo{.sampler = mirrorMap.getSampler(),
                                       .imageView = reflections,
                                       .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal};
    vk::WriteDescriptorSet mirrorWrite{.dstSet = set,
                                       .dstBinding = 3,
                                       .dstArrayElement = 0,
                                       .descriptorCount = 1,
                                       .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                                       .pImageInfo = &mirrorInfo};
    // The shafts of light are worked out at the start of the frame, and stay in the General layout.
    vk::DescriptorImageInfo airInfo{.sampler = mirrorMap.getSampler(), .imageView = shafts, .imageLayout = shaftsLayout};
    vk::WriteDescriptorSet airWrite{.dstSet = set,
                                    .dstBinding = 4,
                                    .dstArrayElement = 0,
                                    .descriptorCount = 1,
                                    .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                                    .pImageInfo = &airInfo};
    // The sky's colors and the light it gives are baked at the start of the frame, and stay in the General layout.
    vk::DescriptorImageInfo skyInfo{.sampler = skyMap.getSampler(), .imageView = skyMap.getImageView(static_cast<uint32_t>(frame)),
                                    .imageLayout = vk::ImageLayout::eGeneral};
    vk::DescriptorImageInfo irradianceInfo{.sampler = skyMap.getSampler(), .imageView = skyMap.getIrradianceView(static_cast<uint32_t>(frame)),
                                           .imageLayout = vk::ImageLayout::eGeneral};
    vk::WriteDescriptorSet irradianceWrite{.dstSet = set,
                                           .dstBinding = 8,
                                           .dstArrayElement = 0,
                                           .descriptorCount = 1,
                                           .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                                           .pImageInfo = &irradianceInfo};
    vk::WriteDescriptorSet skyWrite{.dstSet = set,
                                    .dstBinding = 5,
                                    .dstArrayElement = 0,
                                    .descriptorCount = 1,
                                    .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                                    .pImageInfo = &skyInfo};
    std::vector<vk::WriteDescriptorSet> writes{descriptorWrite, shadowWrite, cloudMapWrite, mirrorWrite, airWrite, skyWrite, irradianceWrite};
    // What the shaders that trace rays look at: the frame slot's top level structure, and the table of what its instances are made of.
    vk::AccelerationStructureKHR topLevel;
    vk::WriteDescriptorSetAccelerationStructureKHR topLevelInfo;
    vk::DescriptorBufferInfo tableInfo;
    if (rayTracing) {
      topLevel = rayTracing->getTopLevel(static_cast<uint32_t>(frame));
      topLevelInfo = {.accelerationStructureCount = 1, .pAccelerationStructures = &topLevel};
      writes.push_back({.pNext = &topLevelInfo,
                        .dstSet = set,
                        .dstBinding = 6,
                        .dstArrayElement = 0,
                        .descriptorCount = 1,
                        .descriptorType = vk::DescriptorType::eAccelerationStructureKHR});
      tableInfo = {.buffer = rayTracing->getInstanceTable(static_cast<uint32_t>(frame)), .offset = 0, .range = rayTracing->getInstanceTableSize()};
      writes.push_back({.dstSet = set,
                        .dstBinding = 7,
                        .dstArrayElement = 0,
                        .descriptorCount = 1,
                        .descriptorType = vk::DescriptorType::eStorageBuffer,
                        .pBufferInfo = &tableInfo});
    }
    device.getDevice().updateDescriptorSets(writes, {});
  };
  for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
    write(*globalDescriptorSets[i], globalUniformBuffers[i], i, mirrorMap.getArrayView(static_cast<uint32_t>(i)),
          airMap.getImageView(static_cast<uint32_t>(i)), vk::ImageLayout::eGeneral);
    for (size_t k = 0; k < MAX_MIRRORS; k++) {
      // (A reflection is drawn from the mirrored camera, which the shafts of light are not worked out for: it has a stand-in.)
      size_t index = i * MAX_MIRRORS + k;
      write(*mirrorDescriptorSets[index], mirrorUniformBuffers[index], i, mirrorMap.getStandInView(),
            mirrorMap.getStandInView(), vk::ImageLayout::eShaderReadOnlyOptimal);
    }
  }
}

void Renderer::createMirrorTargets() {
  device.waitIdle(); // the pictures may be in use, if the swap chain was not recreated in a state that waited for that
  mirrorScale = std::clamp(water.resolution, 0.25f, 1.0f);
  mirrorMap.create(swapchain.getRenderExtent(), mirrorScale, swapchain.getSceneFormat(), swapchain.getDepthFormat());
  // The pictures are new: the camera's descriptor sets name them again. (The device is idle, so nothing is using them.)
  for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
    vk::DescriptorImageInfo mirrorInfo{.sampler = mirrorMap.getSampler(),
                                       .imageView = mirrorMap.getArrayView(static_cast<uint32_t>(i)),
                                       .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal};
    device.getDevice().updateDescriptorSets(vk::WriteDescriptorSet{.dstSet = *globalDescriptorSets[i],
                                                                   .dstBinding = 3,
                                                                   .dstArrayElement = 0,
                                                                   .descriptorCount = 1,
                                                                   .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                                                                   .pImageInfo = &mirrorInfo},
                                            {});
  }
}

void Renderer::createSyncObjects() {
  assert(renderFinishedSemaphores.empty() && frames.empty());

  for (size_t i = 0; i < swapchain.getImages().size(); i++) {
    renderFinishedSemaphores.emplace_back(device.getDevice(), vk::SemaphoreCreateInfo());
  }

  vk::CommandBufferAllocateInfo allocInfo{.commandPool = device.getCommandPool(),
                                          .level = vk::CommandBufferLevel::ePrimary,
                                          .commandBufferCount = MAX_FRAMES_IN_FLIGHT};
  vk::raii::CommandBuffers commandBuffers(device.getDevice(), allocInfo);

  for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
    frames.push_back(FrameData{
        .commandBuffer = std::move(commandBuffers[i]),
        .presentCompleteSemaphore = vk::raii::Semaphore(device.getDevice(), vk::SemaphoreCreateInfo()),
        .inFlightFence =
            vk::raii::Fence(device.getDevice(), vk::FenceCreateInfo{.flags = vk::FenceCreateFlagBits::eSignaled})});
  }
}

void Renderer::recreateSwapchain() {
  swapchain.recreate(device, context, window);
  // (Swapchain::recreate() waited for the device to be idle.) The reflections' pictures follow the screen's size.
  createMirrorTargets();
  // The new swap chain can have more images than the one before (a driver may want more for another present mode), and
  // each image is submitted with a semaphore of its own. Nothing is in flight, so making more is safe.
  while (renderFinishedSemaphores.size() < swapchain.getImages().size()) {
    renderFinishedSemaphores.emplace_back(device.getDevice(), vk::SemaphoreCreateInfo());
  }
}

void Renderer::createTimestampQueries() {
  vk::PhysicalDeviceProperties properties = device.getPhysicalDevice().getProperties();
  std::vector<vk::QueueFamilyProperties> queueFamilies = device.getPhysicalDevice().getQueueFamilyProperties();
  uint32_t validBits = queueFamilies[device.getQueueFamilyIndex()].timestampValidBits;
  if (validBits == 0) {
    return;
  }

  timestampPeriodMs = properties.limits.timestampPeriod * 1e-6f;
  timestampMask = validBits >= 64 ? ~uint64_t{0} : (uint64_t{1} << validBits) - 1;

  // A handful of timestamps through the frame's commands, for each frame in flight.
  vk::QueryPoolCreateInfo queryPoolInfo{.queryType = vk::QueryType::eTimestamp,
                                        .queryCount = TIMESTAMPS_PER_FRAME * MAX_FRAMES_IN_FLIGHT};
  timestampQueryPool = vk::raii::QueryPool(device.getDevice(), queryPoolInfo);
  timestampsSupported = true;
}

std::shared_ptr<Material> Renderer::createMaterial(std::shared_ptr<Texture const> texture, std::shared_ptr<Texture const> numbers) {
  auto material = std::make_shared<Material>(device, descriptorPool, pipeline.getMaterialSetLayout(), std::move(texture), std::move(numbers));
  materials.push_back(material);
  return material;
}

std::shared_ptr<Mesh> Renderer::createMesh(MeshData const &data) {
  return std::make_shared<Mesh>(meshPool, data);
}

uint32_t Renderer::getFramesInFlight() const {
  return MAX_FRAMES_IN_FLIGHT;
}

void Renderer::setLighting(Lighting const &newLighting) {
  lighting = newLighting;
  // A zero-length direction would turn every normalized dot product into NaN; keep the sun overhead instead.
  float length = glm::length(lighting.sunDirection);
  sunDirection = length > 1e-6f ? lighting.sunDirection / length : glm::vec3(0.0f, 0.0f, 1.0f);
}

void Renderer::setSky(Sky const &newSky) {
  sky = newSky;
  // As with the sun, a zero-length direction would turn the dot products into NaN; keep the moon below the horizon.
  float length = glm::length(sky.moonDirection);
  moonDirection = length > 1e-6f ? sky.moonDirection / length : glm::vec3(0.0f, 0.0f, -1.0f);
}

void Renderer::readGpuTime(FrameData &frame) {
  if (!frame.timestampsPending) {
    return;
  }
  frame.timestampsPending = false;

  auto [queryResult, timestamps] = timestampQueryPool.getResults<uint64_t>(
      frameIndex * TIMESTAMPS_PER_FRAME, TIMESTAMPS_PER_FRAME, TIMESTAMPS_PER_FRAME * sizeof(uint64_t),
      sizeof(uint64_t), vk::QueryResultFlagBits::e64);
  if (queryResult != vk::Result::eSuccess) {
    return;
  }
  auto between = [&](uint32_t from, uint32_t to) {
    return static_cast<float>((timestamps[to] - timestamps[from]) & timestampMask) * timestampPeriodMs;
  };
  stats.gpuMs = between(STAMP_START, STAMP_END);
  stats.gpuUploadsMs = between(STAMP_START, STAMP_UPLOADS_DONE);
  stats.gpuCullMs = between(STAMP_UPLOADS_DONE, STAMP_CULL_DONE);
  stats.gpuShadowMs = between(STAMP_CULL_DONE, STAMP_SHADOW_DONE);
  stats.gpuMirrorMs = between(STAMP_SHADOW_DONE, STAMP_MIRROR_DONE);
  stats.gpuImageWaitMs = between(STAMP_MIRROR_DONE, STAMP_IMAGE_READY);
  stats.gpuSceneMs = between(STAMP_IMAGE_READY, STAMP_SCENE_DONE);
  stats.gpuSkyMs = between(STAMP_IMAGE_READY, STAMP_SKY_DONE);
  stats.gpuBackdropMs = between(STAMP_SKY_DONE, STAMP_BACKDROP_DONE);
  stats.gpuChunksMs = between(STAMP_BACKDROP_DONE, STAMP_OPAQUE_DONE);
  stats.gpuWaterMs = between(STAMP_OPAQUE_DONE, STAMP_TRANSLUCENT_DONE);
  stats.gpuCloudsMs = between(STAMP_TRANSLUCENT_DONE, STAMP_CLOUDS_DONE);
  stats.gpuOverlayMs = between(STAMP_SCENE_DONE, STAMP_END);
  stats.gpuUpscaleMs = between(STAMP_UPSCALE_START, STAMP_SCENE_DONE);

  // The time between the previous frame ending and this one starting. A frame can start before the one before it
  // has quite finished (the start is the top of the pipeline), which counts as no gap.
  if (haveGpuEnd) {
    uint64_t gap = (timestamps[STAMP_START] - lastGpuEnd) & timestampMask;
    stats.gpuIdleGapMs = gap > (timestampMask >> 1) ? 0.0f : static_cast<float>(gap) * timestampPeriodMs;
  }
  lastGpuEnd = timestamps[STAMP_END];
  haveGpuEnd = true;
}

void Renderer::render(std::vector<DrawItem> const &drawList, glm::mat4 const &view, glm::mat4 const &proj,
                      SunShadow const &shadow, MirrorCulling const &mirrors) {
  using Clock = std::chrono::steady_clock;
  auto elapsedMs = [](Clock::time_point from, Clock::time_point to) {
    return std::chrono::duration<float, std::milli>(to - from).count();
  };

  vk::raii::Device const &vulkanDevice = device.getDevice();
  FrameData &frame = frames[frameIndex];

  // (Set by this frame if it gets as far as tracing: the world is told what the structures were made from only then.)
  tracedSetBuilt = false;
  tracedSetLacking = false;
  applyPendingChanges();

  // Note: the fence, present-complete semaphore and command buffer are per frame in flight (indexed by
  // frameIndex), while renderFinishedSemaphores is indexed by imageIndex
  auto fenceWaitStart = Clock::now();
  auto fenceResult = vulkanDevice.waitForFences(*frame.inFlightFence, vk::True, UINT64_MAX);
  if (fenceResult != vk::Result::eSuccess) {
    throw std::runtime_error("failed to wait for fence!");
  }
  stats.fenceWaitMs = elapsedMs(fenceWaitStart, Clock::now());

  // The fence is signaled, so the timestamps this slot wrote last time are ready, and so is the picture of the depth it
  // made (the newest one there is, from a frame or two back).
  readGpuTime(frame);
  if (!gpuDraws.readStats(frameIndex, gpuDrawStats)) {
    gpuDrawStats = GpuDrawStats{};
  }
  if (occlusionReducer.read(frameIndex, occlusionScratch, occlusionViewProjection)) {
    occlusion.set(occlusionViewProjection, occlusionScratch);
  }
  if (shadowReducer.read(frameIndex, shadowOcclusionScratch, shadowOcclusionViewProjection)) {
    shadowOcclusion.set(shadowOcclusionViewProjection, shadowOcclusionScratch);
  }

  auto acquireStart = Clock::now();
  auto [result, imageIndex] =
      swapchain.getSwapChain().acquireNextImage(UINT64_MAX, *frame.presentCompleteSemaphore, nullptr);
  stats.acquireWaitMs = elapsedMs(acquireStart, Clock::now());

  // Due to VULKAN_HPP_HANDLE_ERROR_OUT_OF_DATE_AS_SUCCESS being defined, eErrorOutOfDateKHR can be
  // checked as a result here and does not need to be caught by an exception.
  if (result == vk::Result::eErrorOutOfDateKHR) {
    debugVertices.clear();
    modelRenderer.clear();
    pointLights.clear();
    recreateSwapchain();
    return;
  }
  // On other success codes than eSuccess and eSuboptimalKHR we just throw an exception.
  // On any error code, aquireNextImage already threw an exception.
  if (result != vk::Result::eSuccess && result != vk::Result::eSuboptimalKHR) {
    assert(result == vk::Result::eTimeout || result == vk::Result::eNotReady);
    throw std::runtime_error("failed to acquire swap chain image!");
  }

  auto recordStart = Clock::now();

  sunShadow = shadow;
  frameViewProjection = proj * view;
  frameProjection = proj;
  frameView = view;
  // The temporal upscaler: the scene's projection is moved by a sub-pixel jitter that differs from frame to frame (Halton 2, 3, as many phases as it takes for the
  // pictures to cover the window's pixels), and the unmoved matrices are what culling and the motion vectors work from.
  temporalFrame = usesTemporalHistory(getUpscaleMode()) && swapchain.isScaled();
  jitteredProjection = proj;
  jitterPixels = glm::vec2(0.0f);
  jitterNdc = glm::vec2(0.0f);
  if (temporalFrame) {
    vk::Extent2D const target = swapchain.getRenderExtent();
    vk::Extent2D const window = swapchain.getExtent();
    double const ratio = static_cast<double>(window.width) / static_cast<double>(std::max(target.width, 1u));
    uint32_t const phases = std::clamp(static_cast<uint32_t>(std::ceil(8.0 * ratio * ratio)), 8u, 64u);
    jitterIndex = (jitterIndex + 1) % phases;
    auto halton = [](uint32_t index, uint32_t base) {
      float result = 0.0f;
      float fraction = 1.0f;
      for (uint32_t i = index + 1; i > 0; i /= base) {
        fraction /= static_cast<float>(base);
        result += fraction * static_cast<float>(i % base);
      }
      return result;
    };
    jitterPixels = glm::vec2(halton(jitterIndex, 2) - 0.5f, halton(jitterIndex, 3) - 0.5f);
    jitterNdc = glm::vec2(2.0f * jitterPixels.x / static_cast<float>(target.width), -2.0f * jitterPixels.y / static_cast<float>(target.height));
    glm::mat4 shift(1.0f);
    shift[3][0] = jitterNdc.x;
    shift[3][1] = jitterNdc.y;
    jitteredProjection = shift * proj;
    // A cut of the camera (the world was loaded, a teleport) has no history to follow.
    temporalReset = !previousViewValid || glm::distance(eyePosition, previousEye) > 48.0f;
  } else {
    previousViewValid = false;
  }
  mirrorViews = mirrors;
  eyePosition = glm::vec3(glm::inverse(view)[3]);
  ++frameCounter;
  // The shadows are traced while the sun casts them and the shaders that trace are the ones loaded (a change of options takes a frame to be made).
  tracedShadows = rayOptions.shadows && rayTracing && usingRayTracingShaders && shadow.enabled;
  tracedReflections = isTracingReflections();
  tracedLightShadows = isTracingLightShadows();
  // The lamps that shine in the frame: the ones that reach the farthest toward the camera, when there are more than the shaders take. The nearest come first, since
  // they are the ones that cast shadows.
  frameLights = std::move(pointLights);
  pointLights.clear();
  auto lampKey = [&](PointLight const &light) { return glm::distance(eyePosition, light.position) - light.radius; };
  std::ranges::sort(frameLights, [&](PointLight const &a, PointLight const &b) { return lampKey(a) < lampKey(b); });
  if (frameLights.size() > MAX_POINT_LIGHTS) {
    frameLights.resize(MAX_POINT_LIGHTS);
  }
  lampsActive = !frameLights.empty();
  std::array<glm::vec4, MAX_POINT_LIGHTS> lampPositions{};
  std::array<glm::vec4, MAX_POINT_LIGHTS> lampColors{};
  for (std::size_t i = 0; i < frameLights.size(); ++i) {
    lampPositions[i] = glm::vec4(frameLights[i].position, std::max(frameLights[i].radius, 0.1f));
    lampColors[i] = glm::vec4(frameLights[i].color, 0.0f);
  }
  if (tracedShadows) {
    // (Nothing is drawn into the shadow map in such a frame: the picture of it that culling would use gets no newer.)
    shadowOcclusion.invalidate();
  }

  // The emitters of smoke, steam and sparks given for the frame: the ones within reach, and when there are more than the shaders take the nearest of them. (With the particles
  // off they are not looked at.)
  frameEmitters = std::move(emitters);
  emitters.clear();
  if (particleAmount <= 0.0f) {
    frameEmitters.clear();
  }
  std::erase_if(frameEmitters, [&](ParticleEmitter const &emitter) {
    glm::vec3 const away = emitter.position - eyePosition;
    return glm::dot(away, away) > PARTICLE_REACH * PARTICLE_REACH;
  });
  if (frameEmitters.size() > MAX_PARTICLE_EMITTERS) {
    std::ranges::nth_element(frameEmitters, frameEmitters.begin() + static_cast<std::ptrdiff_t>(MAX_PARTICLE_EMITTERS),
                             [&](ParticleEmitter const &a, ParticleEmitter const &b) {
                               return glm::distance(eyePosition, a.position) < glm::distance(eyePosition, b.position);
                             });
    frameEmitters.resize(MAX_PARTICLE_EMITTERS);
  }
  std::array<glm::vec4, MAX_PARTICLE_EMITTERS * 4> emitterData{};
  for (std::size_t i = 0; i < frameEmitters.size(); ++i) {
    ParticleEmitter const &emitter = frameEmitters[i];
    emitterData[i * 4] = glm::vec4(emitter.position, emitter.size);
    emitterData[i * 4 + 1] = glm::vec4(emitter.start, emitter.end, emitter.rate, emitter.strength);
    emitterData[i * 4 + 2] = glm::vec4(static_cast<float>(emitter.kind), static_cast<float>(emitter.seed), emitter.scale, 0.0f);
    emitterData[i * 4 + 3] = glm::vec4(emitter.previousStart, emitter.previousEnd, 0.0f, 0.0f);
  }
  glm::vec4 const particleParams(static_cast<float>(frameEmitters.size()), std::clamp(particleAmount, 0.0f, 1.0f), 0.0f, 0.0f);

  static bool const noLampGlint = std::getenv("GAME_NO_LAMP_GLINT") != nullptr; // (to compare: the water shows no shine of the lamps)

  // What the shaders need to know about the display (displayParams in common.slang). On an SDR display the lights are drawn at white and what is brighter than the picture holds is
  // brought down from 0.85 to 1; in the HDR mode the lights go up by the headroom (the monitor's peak over paper white, as far as the player's "Highlights" asks) and what is brighter
  // is brought down from white toward twice the room above it, which the output pass's roll-off then takes the rest of the way to the peak. (w: 1 in the HDR mode.)
  glm::vec4 displayParams(1.0f, 1.0f, 0.85f, 0.0f);
  if (swapchain.isHdr()) {
    float const headroom = getHdrHeadroom();
    displayParams = glm::vec4(headroom, 1.0f + 2.0f * (headroom - 1.0f), 1.0f, 1.0f);
  }

  // The uniforms of a camera: the real one (mirror -1), or the mirrored one of a reflection.
  auto makeUniforms = [&](glm::mat4 const &cameraView, glm::mat4 const &cameraProj, int mirror) {
    // The camera's axes in the world (the columns of the inverse view), scaled so that a ray through the picture's corner is
    // forward + right * x + up * y for x and y from -1 to 1: that is how the sky shader finds what each pixel looks at.
    glm::mat4 const cameraToWorld = glm::inverse(cameraView);
    glm::vec3 const eye(cameraToWorld[3]);
    bool const reflection = mirror >= 0;
    glm::vec4 heights(0.0f);
    for (int i = 0; i < mirrors.count; ++i) {
      heights[i] = mirrors.views[static_cast<std::size_t>(i)].height;
    }
    return GlobalUniforms{
        .view = cameraView,
        .proj = cameraProj,
        .sunDirection = glm::vec4(sunDirection, 0.0f),
        .sunColor = glm::vec4(lighting.sunColor, 0.0f),
        .ambientColor = glm::vec4(lighting.ambientColor, 0.0f),
        .sunViewProjection = shadow.viewProjection,
        .shadowParams = glm::vec4(shadow.texelSize * SHADOW_NORMAL_OFFSET_TEXELS,
                                  1.0f / static_cast<float>(shadowMapSize),
                                  shadow.texelSize * SHADOW_DEPTH_BIAS_TEXELS / shadow.depthRange,
                                  // (Traced shadows leave the map undrawn: nothing reads it.)
                                  shadow.enabled && !tracedShadows ? 1.0f : 0.0f),
        .cameraPosition = glm::vec4(eye, 1.0f),
        .skyColor = glm::vec4(lighting.skyColor, 0.0f),
        .fogParams = glm::vec4(fog.center, fog.fadeStart, fog.fadeEnd),
        .cloudParams = glm::vec4(clouds.time, clouds.coverage, clouds.blocky ? 1.0f : 0.0f,
                                 clouds.enabled ? clouds.opacity : 0.0f),
        .cloudLayout = glm::vec4(clouds.altitude, clouds.layerSpacing, clouds.wind.x, clouds.wind.y),
        .cloudMore = glm::vec4(clouds.scale, clouds.fadeStart, clouds.fadeEnd, clouds.shadowStrength),
        .cameraRight = glm::vec4(glm::vec3(cameraToWorld[0]) / cameraProj[0][0], 0.0f),
        .cameraUp = glm::vec4(glm::vec3(cameraToWorld[1]) / cameraProj[1][1], 0.0f),
        .cameraForward = glm::vec4(-glm::vec3(cameraToWorld[2]), 0.0f),
        .skyHorizon = glm::vec4(sky.horizonColor, sky.twilightGlow),
        .moonDirection = glm::vec4(moonDirection, 0.0f),
        .skyParams = glm::vec4(glm::radians(sky.sunSize) * 0.5f, glm::radians(sky.moonSize) * 0.5f,
                               sky.starBrightness, sky.blocky ? 1.0f : 0.0f),
        // A reflection has no water that mirrors it, and draws the sky without the sun and the moon: the water in front of
        // the reflection adds them, brighter than a picture can hold, where nothing in it hides them.
        .waterParams = glm::vec4(water.reflectivity, water.ripples, water.reflections && !reflection ? 1.0f : 0.0f,
                                 reflection ? 1.0f : 0.0f),
        .moonColor = glm::vec4(sky.moonColor, 0.0f),
        .cloudShape = glm::vec4(clouds.thickness, glm::clamp(clouds.variation, 0.0f, 0.9f), 0.0f, 0.0f),
        .mirrorHeights = heights,
        .mirrorParams = glm::vec4(reflection ? 0.0f : static_cast<float>(mirrors.count),
                                  1.0f / static_cast<float>(swapchain.getRenderExtent().width),
                                  1.0f / static_cast<float>(swapchain.getRenderExtent().height), MIRROR_RIPPLE_MOVE),
        .mirrorClip = glm::vec4(reflection ? 1.0f : 0.0f,
                                reflection ? mirrors.views[static_cast<std::size_t>(mirror)].height + MIRROR_CLIP_MARGIN
                                           : 0.0f,
                                0.0f, 0.0f),
        .airParams = glm::vec4(atmosphere.enabled ? 1.0f : 0.0f, 1.0f / std::max(atmosphere.visibility, 10.0f),
                               1.0f / std::max(atmosphere.height, 1.0f), std::clamp(atmosphere.mist, 0.0f, 1.0f)),
        // (The shafts of light are worked out for the camera's own view, so a reflection, which is drawn from another place, has none.)
        .shaftParams = glm::vec4(atmosphere.shafts && atmosphere.enabled && !reflection
                                     ? std::clamp(atmosphere.shaftStrength, 0.0f, 3.0f)
                                     : 0.0f,
                                 0.0f, SHAFT_DISTANCE, 0.0f),
        .fadeParams = chunkFade.enabled ? glm::vec4(chunkFade.center, chunkFade.start, std::max(chunkFade.end, chunkFade.start + 1.0f))
                                        : glm::vec4(0.0f, 0.0f, 1.0e9f, 2.0e9f),
        // (y and z: the jitter of the picture, in clip space, which the sky's rays follow; the reflections are not jittered.)
        .fadeMore = glm::vec4(static_cast<float>(static_cast<uint32_t>(device.getMsaaSamples())), reflection ? 0.0f : jitterNdc.x,
                              reflection ? 0.0f : jitterNdc.y, 0.0f),
        .weatherParams = glm::vec4(std::clamp(weather.setByHand, 0.0f, 1.0f), weather.wetness, weather.snow, weather.top),
        .weatherFront = glm::vec4(weather.frontOffset, weather.wetter, weather.enabled ? 1.0f : 0.0f),
        .weatherGrid = glm::vec4(weather.gridOrigin, std::max(weather.cellSize, 1.0f), std::clamp(weather.snowCover, 0.0f, 1.0f)),
        .weatherView = glm::vec4(weather.focus, std::clamp(weather.rainAmount, 0.0f, 2.0f), std::clamp(weather.snowAmount, 0.0f, 2.0f)),
        .weatherHand = glm::vec4(weather.handCenter, weather.handInner, std::max(weather.handOuter, weather.handInner + 1.0f)),
        .weatherSurface = glm::vec4(std::clamp(weather.wetCover, 0.0f, 1.0f), std::clamp(weather.rainNow, 0.0f, 1.0f), 0.0f, 0.0f),
        .materialParams = glm::vec4(terrainPbr ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f),
        .waterDepth = glm::vec4(std::clamp(water.depthShading, 0.0f, 1.0f), std::clamp(water.caustics, 0.0f, 1.0f),
                                std::clamp(water.foam, 0.0f, 1.0f), std::clamp(water.swell, 0.0f, 1.0f)),
        .waterMore = glm::vec4(std::clamp(water.variation, 0.0f, 1.0f), 0.0f, 0.0f, 0.0f),
        .plantParams = glm::vec4(std::clamp(plantSway, 0.0f, 1.0f), 0.0f, 0.0f, 0.0f),
        .swayTiles = glm::uvec4(swayTiles[0], swayTiles[1], swayTiles[2], swayTiles[3]),
        .rayTracingParams = glm::vec4(tracedShadows ? 1.0f : 0.0f, std::tan(glm::radians(0.5f * rayOptions.sunSize)),
                                      static_cast<float>(rayOptions.shadowRays), rayOptions.distance * 2.0f + 64.0f),
        .rayTracingMore = glm::vec4(tracedReflections ? 1.0f : 0.0f, rayOptions.reflectionDistance, 0.0f, 0.0f),
        .lightParams = glm::vec4(static_cast<float>(frameLights.size()),
                                 tracedLightShadows ? static_cast<float>(std::min<std::size_t>(frameLights.size(), MAX_LAMP_SHADOWS)) : 0.0f,
                                 std::clamp(lampGlow, 0.0f, 1.0f), noLampGlint ? 0.0f : 1.0f),
        .displayParams = displayParams,
        .particleParams = particleParams,
        .particleEmitters = emitterData,
        .lightPositions = lampPositions,
        .lightColors = lampColors,
        .weatherClimate = weather.climate};
  };
  GlobalUniforms uniforms = makeUniforms(view, jitteredProjection, -1);
  std::memcpy(globalUniformBuffers[frameIndex].map(), &uniforms, sizeof(uniforms));
  for (int i = 0; i < mirrors.count; ++i) {
    MirrorView const &mirrorView = mirrors.views[static_cast<std::size_t>(i)];
    GlobalUniforms mirrorUniforms = makeUniforms(mirrorView.view, mirrorView.proj, i);
    std::memcpy(mirrorUniformBuffers[frameIndex * MAX_MIRRORS + static_cast<uint32_t>(i)].map(), &mirrorUniforms,
                sizeof(mirrorUniforms));
  }

  // Only reset the fence if we are submitting work
  vulkanDevice.resetFences(*frame.inFlightFence);

  frame.commandBuffer.reset();
  recordCommandBuffer(frame, imageIndex, drawList);
  // The overlay's and the draw commands' shares were measured on their own inside recordCommandBuffer(); what is
  // left is recording the scene.
  stats.recordMs = elapsedMs(recordStart, Clock::now()) - stats.overlayMs - stats.buildDrawsMs;

  auto presentStart = Clock::now();
  vk::PipelineStageFlags waitDestinationStageMask(vk::PipelineStageFlagBits::eColorAttachmentOutput);
  const vk::SubmitInfo submitInfo{.waitSemaphoreCount = 1,
                                  .pWaitSemaphores = &*frame.presentCompleteSemaphore,
                                  .pWaitDstStageMask = &waitDestinationStageMask,
                                  .commandBufferCount = 1,
                                  .pCommandBuffers = &*frame.commandBuffer,
                                  .signalSemaphoreCount = 1,
                                  .pSignalSemaphores = &*renderFinishedSemaphores[imageIndex]};
  device.getQueue().submit(submitInfo, *frame.inFlightFence);
  frame.timestampsPending = timestampsSupported;
  meshPool.endFrame();

  const vk::PresentInfoKHR presentInfoKHR{.waitSemaphoreCount = 1,
                                          .pWaitSemaphores = &*renderFinishedSemaphores[imageIndex],
                                          .swapchainCount = 1,
                                          .pSwapchains = &*swapchain.getSwapChain(),
                                          .pImageIndices = &imageIndex};
  result = device.getQueue().presentKHR(presentInfoKHR);
  stats.presentMs = elapsedMs(presentStart, Clock::now());
  if (screenshotRecorded) {
    saveScreenshot();
  }

  // Due to VULKAN_HPP_HANDLE_ERROR_OUT_OF_DATE_AS_SUCCESS being defined, eErrorOutOfDateKHR can be
  // checked as a result here and does not need to be caught by an exception.
  if ((result == vk::Result::eSuboptimalKHR) || (result == vk::Result::eErrorOutOfDateKHR) || framebufferResized) {
    framebufferResized = false;
    recreateSwapchain();
  } else {
    // There are no other success codes than eSuccess; on any error code, presentKHR already threw an
    // exception.
    assert(result == vk::Result::eSuccess);
  }
  frameIndex = (frameIndex + 1) % MAX_FRAMES_IN_FLIGHT;
}

float Renderer::getRayShadowReach() const {
  return rayTracing && rayOptions.shadows ? rayOptions.distance + RAY_RANGE_MARGIN : 0.0f;
}

void Renderer::buildDraws(FrameData &frame, std::vector<DrawItem> const &drawList) {
  batches.clear();
  translucentBatches.clear();
  shadowBatches.clear();
  backdropBatches.clear();
  for (MirrorBatches &mirror : mirrorBatches) {
    mirror.opaque.clear();
    mirror.translucent.clear();
    mirror.backdrop.clear();
  }
  placements.clear();
  placements.reserve(drawList.size());

  // Group the draw items into batches that share a material and a pool page (in the shadow pass: only a
  // page), and count each batch's items. Consecutive items almost always share a batch, so the previous
  // one is tried first.
  auto findBatch = [](std::vector<Batch> &list, size_t &last, Material const *material, uint32_t page,
                      uint32_t layer = 0) {
    auto matches = [&](Batch const &batch) {
      return batch.material == material && batch.page == page && batch.layer == layer;
    };
    if (!list.empty() && matches(list[last])) {
      return static_cast<uint32_t>(last);
    }
    auto found = std::ranges::find_if(list, matches);
    if (found == list.end()) {
      list.push_back(Batch{.material = material, .page = page, .firstCommand = 0, .commandCount = 0, .layer = layer});
      found = list.end() - 1;
    }
    last = static_cast<size_t>(found - list.begin());
    return static_cast<uint32_t>(last);
  };

  // How many draw commands a pass makes of an item (one for every stretch of its faces that the pass draws, see faceRuns()),
  // and how many indices they draw.
  auto runsFor = [](DrawItem const &item, uint8_t directions, uint32_t &indices) {
    std::array<IndexRun, MAX_INDEX_RUNS> runs;
    int const count = faceRuns(item.mesh.faceGroups, item.mesh.indexCount, directions, runs);
    indices = 0;
    for (int run = 0; run < count; ++run) {
      indices += runs[static_cast<std::size_t>(run)].count;
    }
    return static_cast<uint32_t>(count);
  };

  // The main pass's batches are one for each pool page and depth bucket. Items of one bucket are not next to each other in the
  // list, so they are found by a table of where each is (its batch index plus one; zero: none yet) rather than by searching.
  uint32_t const pageCount = meshPool.getPageCount();
  // (The chunks that dissolve into the far terrain are the bucket after the last: they are drawn with a pipeline of their own, last.)
  std::vector<uint32_t> mainLookup(static_cast<std::size_t>(DEPTH_BUCKETS + 1) * pageCount, 0);
  auto findMainBatch = [&](Material const *material, uint32_t page, uint32_t bucket) {
    bucket = std::min<uint32_t>(bucket, DEPTH_BUCKETS);
    std::size_t const slot = static_cast<std::size_t>(bucket) * pageCount + page;
    uint32_t const known = page < pageCount ? mainLookup[slot] : 0;
    if (known != 0 && batches[known - 1].material == material) {
      return known - 1;
    }
    auto found = std::ranges::find_if(batches, [&](Batch const &batch) {
      return batch.material == material && batch.page == page && batch.layer == bucket;
    });
    if (found == batches.end()) {
      batches.push_back(Batch{.material = material, .page = page, .firstCommand = 0, .commandCount = 0, .layer = bucket});
      found = batches.end() - 1;
    }
    auto const index = static_cast<uint32_t>(found - batches.begin());
    if (known == 0 && page < pageCount) {
      mainLookup[slot] = index + 1;
    }
    return index;
  };

  size_t lastMainBatch = 0;
  size_t lastShadowBatch = 0;
  size_t lastBackdropBatch = 0;
  // The same for each mirror's three lists.
  std::array<std::array<size_t, 3>, MAX_MIRRORS> lastMirrorBatch{};
  uint32_t slotCount = 0;
  uint32_t mainCount = 0;
  uint32_t translucentCount = 0;
  uint32_t shadowCount = 0;
  uint32_t backdropCount = 0;
  uint32_t mirrorCount = 0;
  uint32_t commandTotal = 0;
  uint64_t mirrorTriangles = 0;
  // The see-through items (their places in the draw list): they are put in batches below, once they are in order.
  std::vector<uint32_t> translucentOrder;
  // The same for each reflection: an item, how many draw commands it makes there, and its batch.
  struct MirrorTranslucent {
    uint32_t item;
    uint32_t runs;
    uint32_t batch;
    float distance; // from the reflection's camera: what the entries are sorted by (kept here, as the draw items are big and far apart)
  };
  std::array<std::vector<MirrorTranslucent>, MAX_MIRRORS> mirrorTranslucentOrder;
  for (DrawItem const &item : drawList) {
    ItemPlacement placement{NO_BATCH, NO_BATCH, NO_BATCH, NO_BATCH, NO_BATCH, {}};
    placement.mirrorBatch.fill(NO_BATCH);
    bool inMirror = false;
    if (item.mesh.indexCount > 0) {
      uint32_t page = item.mesh.page;
      uint32_t indices = 0;
      uint32_t runs = 0;
      if ((item.passes & (DRAW_MAIN | DRAW_MAIN_FADE)) && item.material &&
          (runs = runsFor(item, item.mainDirections, indices)) > 0) {
        placement.mainBatch = findMainBatch(item.material, page, (item.passes & DRAW_MAIN_FADE) ? DEPTH_BUCKETS : item.depthBucket);
        batches[placement.mainBatch].commandCount += runs;
        commandTotal += runs;
        ++mainCount;
      }
      if ((item.passes & DRAW_TRANSLUCENT) && item.material) {
        placement.translucentBatch = 0; // (which batch is worked out below)
        translucentOrder.push_back(static_cast<uint32_t>(placements.size()));
        ++commandTotal;
        ++translucentCount;
      }
      // What the reflection rays can hit, and the lamps' shadows are cast by: the opaque faces of the chunks within their reach (the world marked them, whatever the
      // camera sees).
      if (item.traced && (tracedReflections || tracedLightShadows)) {
        // (When the sun's shadows are not traced, nothing else is in the structure to shadow what a reflection shows: these faces cast the shadows there.)
        uint8_t mask = tracedReflections ? RT_MASK_REFLECTION : 0;
        if (!tracedShadows || tracedLightShadows) {
          mask |= RT_MASK_SHADOW;
        }
        rayTracing->addMesh(item.mesh, item.model, mask);
      }
      if ((item.passes & DRAW_SHADOW) && tracedShadows) {
        // A mesh that casts a shadow is a copy in what the rays are traced against, not a draw into the shadow map (the nearer than a chunk's width past the
        // range ones are in: its box reaches into it).
        if (glm::distance(eyePosition, glm::vec3(item.model[3])) <= rayOptions.distance + RAY_RANGE_MARGIN) {
          rayTracing->addMesh(item.mesh, item.model, RT_MASK_SHADOW);
        }
      } else if ((item.passes & DRAW_SHADOW) && !item.rayOnly && sunShadow.enabled && (runs = runsFor(item, item.shadowDirections, indices)) > 0) {
        placement.shadowBatch = findBatch(shadowBatches, lastShadowBatch, nullptr, page);
        shadowBatches[placement.shadowBatch].commandCount += runs;
        commandTotal += runs;
        ++shadowCount;
      }
      if ((item.passes & DRAW_BACKDROP) && item.material) {
        placement.backdropBatch = findBatch(backdropBatches, lastBackdropBatch, item.material, page, item.layer);
        ++backdropBatches[placement.backdropBatch].commandCount;
        ++commandTotal;
        ++backdropCount;
      }
      // In each of the reflections it is in: what the item is (opaque, translucent, backdrop) says which list.
      uint8_t const mirrorKind = item.passes & (DRAW_MIRROR_OPAQUE | DRAW_MIRROR_TRANSLUCENT | DRAW_MIRROR_BACKDROP);
      if (mirrorKind != 0 && item.material) {
        for (int i = 0; i < mirrorViews.count; ++i) {
          if (!(item.mirrors & (1u << i))) {
            continue;
          }
          if (mirrorKind & DRAW_MIRROR_TRANSLUCENT) {
            // The see-through items of a reflection are put in batches below, once they are in order.
            runs = runsFor(item, item.mirrorDirections[static_cast<std::size_t>(i)], indices);
            if (runs > 0) {
              mirrorTranslucentOrder[static_cast<std::size_t>(i)].push_back(
                  {static_cast<uint32_t>(placements.size()), runs, 0, item.mirrorEyeDistance[static_cast<std::size_t>(i)]});
              commandTotal += runs;
              ++mirrorCount;
              mirrorTriangles += indices / 3;
              inMirror = true;
            }
            continue;
          }
          MirrorBatches &lists = mirrorBatches[static_cast<std::size_t>(i)];
          auto &last = lastMirrorBatch[static_cast<std::size_t>(i)];
          std::vector<Batch> *list = &lists.opaque;
          size_t *lastIndex = &last[0];
          uint32_t layer = 0;
          if (mirrorKind & DRAW_MIRROR_BACKDROP) {
            list = &lists.backdrop;
            lastIndex = &last[2];
            layer = item.layer;
          }
          runs = runsFor(item, item.mirrorDirections[static_cast<std::size_t>(i)], indices);
          if (runs == 0) {
            continue;
          }
          uint32_t batch = findBatch(*list, *lastIndex, item.material, page, layer);
          (*list)[batch].commandCount += runs;
          placement.mirrorBatch[static_cast<std::size_t>(i)] = batch;
          commandTotal += runs;
          ++mirrorCount;
          mirrorTriangles += indices / 3;
          inMirror = true;
        }
      }
      if (placement.mainBatch != NO_BATCH || placement.translucentBatch != NO_BATCH ||
          placement.shadowBatch != NO_BATCH || placement.backdropBatch != NO_BATCH || inMirror) {
        placement.slot = slotCount++;
      }
    }
    placements.push_back(placement);
  }

  // The meshes that are only for the rays' structures (the chunks the GPU draws on its own): the same two things the draw items above do for one with `traced` or
  // DRAW_SHADOW, from a smaller record.
  if (rayItems && (tracedShadows || tracedReflections || tracedLightShadows)) {
    float const shadowReach = rayOptions.distance + RAY_RANGE_MARGIN;
    float const shadowReach2 = shadowReach * shadowReach;
    uint8_t tracedMask = tracedReflections ? RT_MASK_REFLECTION : 0;
    if (!tracedShadows || tracedLightShadows) {
      tracedMask |= RT_MASK_SHADOW;
    }
    // (What is made of each, and the structures found for them, is done in record(), on the workers.)
    rayTracing->addItems(*rayItems, tracedMask, tracedReflections || tracedLightShadows, tracedShadows, shadowReach2);
  }

  // The main pass draws the nearest batches first: what they cover is not shaded again for what lies behind. (A stable sort by
  // depth bucket; the items' batch indices are put right.)
  if (batches.size() > 1) {
    std::vector<uint32_t> order(batches.size());
    for (uint32_t i = 0; i < order.size(); ++i) {
      order[i] = i;
    }
    std::ranges::stable_sort(order, [this](uint32_t a, uint32_t b) { return batches[a].layer < batches[b].layer; });
    std::vector<uint32_t> newIndex(batches.size());
    std::vector<Batch> sorted;
    sorted.reserve(batches.size());
    for (uint32_t i = 0; i < order.size(); ++i) {
      newIndex[order[i]] = i;
      sorted.push_back(batches[order[i]]);
    }
    batches = std::move(sorted);
    for (ItemPlacement &placement : placements) {
      if (placement.mainBatch != NO_BATCH) {
        placement.mainBatch = newIndex[placement.mainBatch];
      }
    }
  }

  // The see-through items are blended over what is already there, so what is behind has to be drawn first: the farthest first (it is
  // where two of them are seen one through the other, like the ice over the water, and are in chunks that are not drawn in the order
  // that suits them, that a line shows along the border). A batch is a stretch of items in this order that share a page.
  // (Sorted by distances copied next to the item numbers: the draw items are big and far apart in memory, so sorting through them is slow.)
  {
    sortScratch.clear();
    for (uint32_t const i : translucentOrder) {
      sortScratch.emplace_back(drawList[i].eyeDistance, i);
    }
    // (The same order a stable sort gives: farthest first, and the items that are as far in the order they were in, which their numbers are.)
    std::ranges::sort(sortScratch, [](std::pair<float, uint32_t> const &a, std::pair<float, uint32_t> const &b) {
      return a.first > b.first || (a.first == b.first && a.second < b.second);
    });
    for (std::size_t k = 0; k < translucentOrder.size(); ++k) {
      translucentOrder[k] = sortScratch[k].second;
    }
  }
  for (uint32_t const i : translucentOrder) {
    DrawItem const &item = drawList[i];
    if (translucentBatches.empty() || translucentBatches.back().material != item.material ||
        translucentBatches.back().page != item.mesh.page) {
      translucentBatches.push_back(Batch{.material = item.material, .page = item.mesh.page, .firstCommand = 0, .commandCount = 0});
    }
    ++translucentBatches.back().commandCount;
    placements[i].translucentBatch = static_cast<uint32_t>(translucentBatches.size() - 1);
  }
  // Each reflection blends its see-through items the same way, so it draws them from the farthest to the nearest of its own camera.
  for (int mirror = 0; mirror < mirrorViews.count; ++mirror) {
    auto const index = static_cast<std::size_t>(mirror);
    std::vector<MirrorTranslucent> &order = mirrorTranslucentOrder[index];
    std::ranges::sort(order, [](MirrorTranslucent const &a, MirrorTranslucent const &b) { return a.distance > b.distance || (a.distance == b.distance && a.item < b.item); });
    std::vector<Batch> &list = mirrorBatches[index].translucent;
    for (MirrorTranslucent &entry : order) {
      DrawItem const &item = drawList[entry.item];
      if (list.empty() || list.back().material != item.material || list.back().page != item.mesh.page) {
        list.push_back(Batch{.material = item.material, .page = item.mesh.page, .firstCommand = 0, .commandCount = 0});
      }
      list.back().commandCount += entry.runs;
      entry.batch = static_cast<uint32_t>(list.size() - 1);
    }
  }

  stats.drawCalls = 0;
  stats.drawCommands = commandTotal;
  stats.meshesDrawn = mainCount + translucentCount + backdropCount;
  stats.triangles = 0;
  stats.shadowDrawCalls = 0;
  stats.shadowMeshes = shadowCount;
  stats.shadowTriangles = 0;
  stats.mirrorPasses = static_cast<uint32_t>(mirrorViews.count);
  stats.mirrorArea = 1.0f;
  stats.mirrorTriangles = mirrorTriangles;
  if (slotCount == 0) {
    return;
  }

  // Every batch gets a contiguous run of the frame's draw commands: the opaque ones first, then the
  // translucent, then the shadow pass's, then the backdrop's, then the reflections'. commandCount is reused as the
  // running fill position below, and ends up as the batch's size again.
  std::vector<std::vector<Batch> *> lists = {&batches, &translucentBatches, &shadowBatches, &backdropBatches};
  for (MirrorBatches &mirror : mirrorBatches) {
    lists.push_back(&mirror.opaque);
    lists.push_back(&mirror.translucent);
    lists.push_back(&mirror.backdrop);
  }
  uint32_t nextCommand = 0;
  for (auto *list : lists) {
    for (Batch &batch : *list) {
      batch.firstCommand = nextCommand;
      nextCommand += batch.commandCount;
      batch.commandCount = 0;
    }
  }

  // The fence wait means the GPU is done with this frame slot's buffers, so they can be replaced. There are
  // never more instance slots than draw commands.
  uint32_t commandCount = commandTotal;
  if (commandCount > frame.drawCapacity) {
    uint32_t capacity = std::max({commandCount, frame.drawCapacity * 2, MIN_DRAW_CAPACITY});
    constexpr auto hostVisible = vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
    frame.indirectBuffer = Buffer(device, vk::DeviceSize{capacity} * sizeof(vk::DrawIndexedIndirectCommand),
                                  vk::BufferUsageFlagBits::eIndirectBuffer, hostVisible);
    frame.instanceBuffer = Buffer(device, vk::DeviceSize{capacity} * sizeof(InstanceData),
                                  vk::BufferUsageFlagBits::eVertexBuffer, hostVisible);
    frame.drawCapacity = capacity;
  }

  auto *commands = static_cast<vk::DrawIndexedIndirectCommand *>(frame.indirectBuffer.map());
  auto *instances = static_cast<InstanceData *>(frame.instanceBuffer.map());
  // A draw's firstInstance picks its element of the instance buffer, so all the passes' commands for an item
  // name the same slot. A pass that leaves some of the item's faces out draws the rest in a command for each stretch.
  auto writeRuns = [&](DrawItem const &item, uint32_t slot, Batch &batch, uint8_t directions) {
    std::array<IndexRun, MAX_INDEX_RUNS> runs;
    int const count = faceRuns(item.mesh.faceGroups, item.mesh.indexCount, directions, runs);
    uint32_t indices = 0;
    for (int run = 0; run < count; ++run) {
      IndexRun const &stretch = runs[static_cast<std::size_t>(run)];
      commands[batch.firstCommand + batch.commandCount++] =
          vk::DrawIndexedIndirectCommand{.indexCount = stretch.count,
                                         .instanceCount = 1,
                                         .firstIndex = item.mesh.firstIndex + stretch.first,
                                         .vertexOffset = item.mesh.vertexOffset,
                                         .firstInstance = slot};
      indices += stretch.count;
    }
    return indices;
  };
  for (size_t i = 0; i < drawList.size(); ++i) {
    ItemPlacement const &placement = placements[i];
    if (placement.slot == NO_BATCH) {
      continue;
    }
    DrawItem const &item = drawList[i];
    // The mesh's vertices hold positions in its own units; scaling the model matrix's columns turns them into blocks.
    glm::mat4 model = item.model;
    if (item.mesh.scale != 1.0f) {
      for (int column = 0; column < 3; ++column) {
        model[column] *= item.mesh.scale;
      }
    }
    instances[placement.slot].model = model;

    auto writeCommands = [&](Batch &batch, uint8_t directions) { return writeRuns(item, placement.slot, batch, directions); };
    if (placement.mainBatch != NO_BATCH) {
      stats.triangles += writeCommands(batches[placement.mainBatch], item.mainDirections) / 3;
    }
    if (placement.shadowBatch != NO_BATCH) {
      stats.shadowTriangles += writeCommands(shadowBatches[placement.shadowBatch], item.shadowDirections) / 3;
    }
    if (placement.backdropBatch != NO_BATCH) {
      stats.triangles += writeCommands(backdropBatches[placement.backdropBatch], ALL_FACE_DIRECTIONS) / 3;
    }
    uint8_t const mirrorKind = item.passes & (DRAW_MIRROR_OPAQUE | DRAW_MIRROR_TRANSLUCENT | DRAW_MIRROR_BACKDROP);
    for (int mirror = 0; mirror < mirrorViews.count; ++mirror) {
      uint32_t batch = placement.mirrorBatch[static_cast<std::size_t>(mirror)];
      if (batch == NO_BATCH) {
        continue;
      }
      MirrorBatches &mirrorLists = mirrorBatches[static_cast<std::size_t>(mirror)];
      // (The see-through items of a reflection are written below, in their order.)
      writeCommands((mirrorKind & DRAW_MIRROR_BACKDROP) ? mirrorLists.backdrop[batch] : mirrorLists.opaque[batch],
                    item.mirrorDirections[static_cast<std::size_t>(mirror)]);
    }
  }

  // The see-through items' commands, in the order they are drawn in (the batches are stretches of it).
  for (uint32_t const i : translucentOrder) {
    DrawItem const &item = drawList[i];
    ItemPlacement const &placement = placements[i];
    Batch &batch = translucentBatches[placement.translucentBatch];
    commands[batch.firstCommand + batch.commandCount++] =
        vk::DrawIndexedIndirectCommand{.indexCount = item.mesh.indexCount,
                                       .instanceCount = 1,
                                       .firstIndex = item.mesh.firstIndex,
                                       .vertexOffset = item.mesh.vertexOffset,
                                       .firstInstance = placement.slot};
    stats.triangles += item.mesh.indexCount / 3;
  }
  // The same for the reflections'.
  for (int mirror = 0; mirror < mirrorViews.count; ++mirror) {
    auto const index = static_cast<std::size_t>(mirror);
    for (MirrorTranslucent const &entry : mirrorTranslucentOrder[index]) {
      DrawItem const &item = drawList[entry.item];
      writeRuns(item, placements[entry.item].slot, mirrorBatches[index].translucent[entry.batch], item.mirrorDirections[index]);
    }
  }
}

void Renderer::uploadDebugLines(FrameData &frame) {
  frame.debugVertexCount = static_cast<uint32_t>(debugVertices.size());
  if (debugVertices.empty()) {
    return;
  }
  // The fence wait means the GPU is done with this frame slot's buffer, so it can be replaced.
  if (frame.debugVertexCount > frame.debugCapacity) {
    uint32_t capacity = std::max(frame.debugVertexCount, frame.debugCapacity * 2);
    frame.debugBuffer = Buffer(device, vk::DeviceSize{capacity} * sizeof(DebugLineVertex),
                               vk::BufferUsageFlagBits::eVertexBuffer,
                               vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    frame.debugCapacity = capacity;
  }
  std::memcpy(frame.debugBuffer.map(), debugVertices.data(), debugVertices.size() * sizeof(DebugLineVertex));
  debugVertices.clear();
}

void Renderer::recordShadowPass(FrameData const &frame) {
  vk::raii::CommandBuffer const &commandBuffer = frame.commandBuffer;
  ShadowMap const &shadowMap = shadowMaps[frameIndex];

  // Nothing of this frame slot's previous use is still running (its fence was waited on), so the old contents
  // can be discarded.
  transitionImageLayout(commandBuffer, shadowMap.getImage(), vk::ImageLayout::eUndefined,
                        vk::ImageLayout::eDepthAttachmentOptimal, {}, vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
                        vk::PipelineStageFlagBits2::eTopOfPipe,
                        vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests,
                        vk::ImageAspectFlagBits::eDepth);

  vk::RenderingAttachmentInfo depthAttachmentInfo = {.imageView = shadowMap.getImageView(),
                                                     .imageLayout = vk::ImageLayout::eDepthAttachmentOptimal,
                                                     .loadOp = vk::AttachmentLoadOp::eClear,
                                                     .storeOp = vk::AttachmentStoreOp::eStore,
                                                     .clearValue = vk::ClearDepthStencilValue(1.0f, 0)};
  vk::Extent2D extent{shadowMap.getSize(), shadowMap.getSize()};
  vk::RenderingInfo renderingInfo = {.renderArea = {.offset = {0, 0}, .extent = extent},
                                     .layerCount = 1,
                                     .colorAttachmentCount = 0,
                                     .pDepthAttachment = &depthAttachmentInfo};
  commandBuffer.beginRendering(renderingInfo);

  bool const modelShadows = sunShadow.enabled && modelRenderer.hasInstances();
  bool const gpuShadows = gpuDraws.hasFrame(frameIndex) && sunShadow.enabled;
  if (!shadowBatches.empty() || modelShadows || gpuShadows) {
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline.getShadowPipeline());
    // Unlike the scene, the shadow map isn't drawn with a flipped viewport: the shader turns clip space into
    // texture coordinates the same way this maps it to texels.
    commandBuffer.setViewport(0, vk::Viewport(0.0f, 0.0f, static_cast<float>(extent.width),
                                              static_cast<float>(extent.height), 0.0f, 1.0f));
    commandBuffer.setScissor(0, vk::Rect2D(vk::Offset2D(0, 0), extent));
    commandBuffer.setCullMode(shadowCullMode);
    commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *pipeline.getPipelineLayout(), 0,
                                     *globalDescriptorSets[frameIndex], nullptr);

    for (Batch const &batch : shadowBatches) {
      std::array<vk::Buffer, 2> vertexBuffers = {meshPool.getVertexBuffer(batch.page),
                                                 frame.instanceBuffer.getBuffer()};
      std::array<vk::DeviceSize, 2> vertexOffsets = {0, 0};
      commandBuffer.bindVertexBuffers(0, vertexBuffers, vertexOffsets);
      commandBuffer.bindIndexBuffer(meshPool.getIndexBuffer(batch.page), 0, vk::IndexType::eUint32);
      for (uint32_t drawn = 0; drawn < batch.commandCount; drawn += maxDrawIndirectCount) {
        uint32_t count = std::min(batch.commandCount - drawn, maxDrawIndirectCount);
        commandBuffer.drawIndexedIndirect(
            frame.indirectBuffer.getBuffer(),
            vk::DeviceSize{batch.firstCommand + drawn} * sizeof(vk::DrawIndexedIndirectCommand), count,
            sizeof(vk::DrawIndexedIndirectCommand));
        stats.shadowDrawCalls++;
      }
    }
    if (gpuShadows) {
      stats.shadowDrawCalls += gpuDraws.recordDraws(commandBuffer, frameIndex, GpuDraws::Pass::Shadow);
    }
    if (modelShadows) {
      modelRenderer.recordShadow(commandBuffer, frameIndex);
    }
  }
  commandBuffer.endRendering();

  // The scene's fragment shader samples the map next.
  transitionImageLayout(commandBuffer, shadowMap.getImage(), vk::ImageLayout::eDepthAttachmentOptimal,
                        vk::ImageLayout::eDepthStencilReadOnlyOptimal,
                        vk::AccessFlagBits2::eDepthStencilAttachmentWrite, vk::AccessFlagBits2::eShaderRead,
                        vk::PipelineStageFlagBits2::eLateFragmentTests,
                        vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader,
                        vk::ImageAspectFlagBits::eDepth);
}

// While the shadows are traced the map is not drawn, but the descriptors still name it, in the layout they say: it is put there (what it holds is never read).
void Renderer::recordUnusedShadowMap(FrameData const &frame) {
  transitionImageLayout(frame.commandBuffer, shadowMaps[frameIndex].getImage(), vk::ImageLayout::eUndefined, vk::ImageLayout::eDepthStencilReadOnlyOptimal, {},
                        vk::AccessFlagBits2::eShaderRead, vk::PipelineStageFlagBits2::eTopOfPipe,
                        vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader, vk::ImageAspectFlagBits::eDepth);
}

void Renderer::setRayTracing(RayTracingOptions const &options) {
  rayOptions = options;
  rayOptions.sunSize = std::clamp(rayOptions.sunSize, 0.0f, 10.0f);
  rayOptions.shadowRays = std::clamp(rayOptions.shadowRays, 1, 32);
  rayOptions.distance = std::clamp(rayOptions.distance, 32.0f, 4096.0f);
  rayOptions.reflectionDistance = std::clamp(rayOptions.reflectionDistance, 16.0f, 4096.0f);
  rayOptions.buildBudgetMs = std::clamp(rayOptions.buildBudgetMs, 0.0f, 16.0f);
  rayOptions.memoryMegabytes = std::clamp(rayOptions.memoryMegabytes, 0, 65536);
  if (rayTracing) {
    rayTracing->setBuildCpuBudget(rayOptions.buildBudgetMs);
    rayTracing->setMemoryBudget(uint64_t{static_cast<uint32_t>(rayOptions.memoryMegabytes)} << 20);
  }
  if (!rayTracing) {
    rayOptions.shadows = false;
    rayOptions.reflections = false;
    rayOptions.lightShadows = false;
  }
  // The shaders with the ray queries cost registers even where they are not used: they are only loaded while something needs them.
  if ((rayOptions.shadows || rayOptions.reflections || rayOptions.lightShadows) != usingRayTracingShaders) {
    pipelinesStale = true;
  }
}

// What was asked for since the last frame and has to be made again: they are done between frames, with the GPU idle.
// The upscaler's passes make linear float pictures in the HDR mode, the display's 8-bit values otherwise.
void Renderer::createUpscaler() {
  bool const hdr = swapchain.isHdr();
  upscaler = std::make_unique<Upscaler>(device, shaderDirectory, hdr ? vk::Format::eR16G16B16A16Sfloat : swapchain.getSurfaceFormat().format, MAX_FRAMES_IN_FLIGHT, hdr);
}

std::string Renderer::getHdrProblem() const {
  if (!hdrRequested || swapchain.isHdr()) {
    return std::string();
  }
  if (!swapchain.isHdrSupported()) {
    return "the display driver offers no HDR format (scRGB) for this window";
  }
  if (hdrDisplay.known && !hdrDisplay.hdrOn) {
    return "the monitor is not in HDR mode (Windows: Settings > System > Display > Use HDR)";
  }
  if (!hdrOutput || !hdrOutput->isSupported()) {
    return "the HDR output shader (hdr.spv) was not found";
  }
  return std::string();
}

void Renderer::applyPendingChanges() {
  {
    // The HDR output mode. The system is asked about the monitor now and then, and only while the mode is asked for (the question builds a DXGI factory: a few
    // milliseconds, not for a player who does not use it): a picture made for HDR shows wrong on a monitor that is not in HDR mode (the values above white clip), so
    // the mode follows the monitor's own HDR switch both ways.
    using namespace std::chrono_literals;
    auto const now = std::chrono::steady_clock::now();
    if (hdrRequested && now - hdrDisplayChecked >= (swapchain.isHdr() ? 1500ms : 3000ms)) {
      hdrDisplayChecked = now;
      hdrDisplay = queryHdrDisplay(window);
      // (GAME_HDR_DISPLAY=off pretends the monitor is not in HDR mode, to try what the game does then; =on that it is.)
      if (char const *pretend = std::getenv("GAME_HDR_DISPLAY")) {
        hdrDisplay.known = true;
        hdrDisplay.hdrOn = std::strcmp(pretend, "off") != 0;
      }
      static bool const timed = [&] {
        auto const took = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - now).count();
        std::cout << "HDR: monitor " << (hdrDisplay.known ? (hdrDisplay.hdrOn ? "is in HDR mode" : "is not in HDR mode") : "not known") << ", peak " << hdrDisplay.peakNits
                  << " nits, SDR white " << hdrDisplay.sdrWhiteNits << " nits (asking took " << took << " ms)" << std::endl;
        return true;
      }();
      (void)timed;
    }
    bool wanted = hdrRequested && swapchain.isHdrSupported() && (!hdrDisplay.known || hdrDisplay.hdrOn);
    if (wanted && !hdrOutput) {
      hdrOutput = std::make_unique<HdrOutput>(device, shaderDirectory, vk::Format::eR16G16B16A16Sfloat, MAX_FRAMES_IN_FLIGHT);
    }
    if (wanted && !hdrOutput->isSupported()) {
      wanted = false;
    }
    if (wanted != swapchain.isHdr()) {
      device.waitIdle();
      swapchain.setHdrRequested(wanted);
      recreateSwapchain();
      // Everything that was made in the scene's format is made again: the upscaler's pictures, the pipelines (below), the temporal history, and the libraries'
      // features (they were made for the other format's pictures).
      createUpscaler();
      if (dlss && dlss->hasFeature()) {
        dlss->releaseFeature();
      }
      if (xess && xess->hasFeature()) {
        xess->releaseFeature();
      }
      if (fsr3 && fsr3->hasFeature()) {
        fsr3->releaseFeature();
      }
      previousViewValid = false;
      pipelinesStale = true;
      std::cout << "HDR: " << (swapchain.isHdr() ? "on" : "off") << " (paper white " << getHdrPaperWhiteNits() << " nits, peak " << getHdrPeakNits() << " nits)"
                << std::endl;
    }
  }
  {
    // The temporal upscalers anti-alias by themselves (the jitter puts a different sample in each pixel every frame): with them the scene is drawn with the
    // fewest samples it can be (2), which costs the GPU a good part of what the render scale saves again.
    bool const temporal = usesTemporalHistory(getUpscaleMode());
    uint32_t const wanted = temporal ? (msaaRequest == 0 ? 2u : std::min(msaaRequest, 2u)) : msaaRequest;
    if (!appliedMsaaLimit || *appliedMsaaLimit != wanted) {
      vk::SampleCountFlagBits const before = device.getMsaaSamples();
      device.setMsaaLimit(wanted);
      appliedMsaaLimit = wanted;
      if (device.getMsaaSamples() != before) {
        // The multisampled pictures (the scene's, and the reflections') and every pipeline that draws into them were made for the old count.
        recreateSwapchain();
        pipelinesStale = true;
      }
    }
  }
  // DLSS is started when it is first chosen, and let go of when it failed. Its feature (the network and the history: a good many megabytes) is not kept
  // while another upscaler is in use.
  if (dlss && dlssFailed) {
    device.waitIdle();
    dlss.reset();
  }
  if (dlss && dlss->getPreset() != dlssPresetRequest) {
    // (A different network is a different feature: made again by the next frame that draws with it.)
    device.waitIdle();
    dlss->releaseFeature();
    dlss->setPreset(dlssPresetRequest);
  }
  if (dlss && dlss->hasFeature() && getUpscaleMode() != UpscaleMode::Dlss) {
    device.waitIdle();
    dlss->releaseFeature();
  }
  if (getRequestedUpscaleMode() == UpscaleMode::Dlss && !dlss && isDlssSupported()) {
    device.waitIdle();
    dlssProblem.clear();
    dlss = Dlss::create(*context.getInstance(), *device.getPhysicalDevice(), *device.getDevice(), context.getInstance().getDispatcher()->vkGetInstanceProcAddr,
                        device.getDevice().getDispatcher()->vkGetDeviceProcAddr, dlssProblem);
    if (dlss) {
      dlss->setPreset(dlssPresetRequest);
      std::cerr << "DLSS: started" << std::endl;
    } else {
      std::cerr << "DLSS: " << dlssProblem << std::endl;
      dlssFailed = true;
    }
  }
  // XeSS is started when it is first chosen too (it loads its library), and let go of when it failed or another upscaler is in use.
  if (xess && xessFailed) {
    device.waitIdle();
    xess.reset();
  }
  if (xess && xess->hasFeature() && getUpscaleMode() != UpscaleMode::Xess) {
    device.waitIdle();
    xess->releaseFeature();
  }
  if (getRequestedUpscaleMode() == UpscaleMode::Xess && !xess && isXessSupported()) {
    device.waitIdle();
    xessProblem.clear();
    xess = Xess::create(*context.getInstance(), *device.getPhysicalDevice(), *device.getDevice(), xessProblem);
    if (xess) {
      std::cerr << "XeSS: started" << std::endl;
    } else {
      std::cerr << "XeSS: " << xessProblem << std::endl;
      xessFailed = true;
    }
  }
  // FSR 3 the same.
  if (fsr3 && fsr3Failed) {
    device.waitIdle();
    fsr3.reset();
  }
  if (fsr3 && fsr3->hasFeature() && getUpscaleMode() != UpscaleMode::Fsr3) {
    device.waitIdle();
    fsr3->releaseFeature();
  }
  if (getRequestedUpscaleMode() == UpscaleMode::Fsr3 && !fsr3 && isFsr3Supported()) {
    device.waitIdle();
    fsr3Problem.clear();
    fsr3 = Fsr3::create(*device.getPhysicalDevice(), *device.getDevice(), context.getInstance().getDispatcher()->vkGetDeviceProcAddr, fsr3Problem);
    if (fsr3) {
      std::cerr << "FSR 3: started" << std::endl;
    } else {
      std::cerr << "FSR 3: " << fsr3Problem << std::endl;
      fsr3Failed = true;
    }
  }
  bool const keepsScene = usesTemporalHistory(getUpscaleMode());
  if (swapchain.isKeepingSceneImage() != keepsScene) {
    // The temporal upscalers read a picture of the scene of their own, which is drawn at the window's size too.
    device.waitIdle();
    swapchain.setKeepSceneImage(device, keepsScene);
    createMirrorTargets();
  }
  if (pendingRenderScale) {
    float const scale = *pendingRenderScale;
    pendingRenderScale.reset();
    if (swapchain.supportsScaling() && std::abs(scale - swapchain.getRenderScale()) > 1e-3f) {
      device.waitIdle();
      swapchain.setRenderScale(device, scale);
      createMirrorTargets(); // (the reflections' pictures are a share of the scene's)
    }
  }
  if (pendingShadowMapSize) {
    uint32_t const size = *pendingShadowMapSize;
    pendingShadowMapSize.reset();
    if (size != shadowMapSize) {
      device.waitIdle();
      shadowMapSize = size;
      shadowMaps.clear();
      for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
        shadowMaps.emplace_back(device, shadowMapSize);
      }
      updateShadowDescriptors();
    }
  }
  if (pendingAnisotropy) {
    float const level = *pendingAnisotropy;
    pendingAnisotropy.reset();
    if (std::abs(level - anisotropy) > 1e-3f) {
      device.waitIdle();
      anisotropy = level;
      for (std::shared_ptr<Material> const &material : materials) {
        material->setAnisotropy(device, level);
      }
      modelRenderer.setAnisotropy(level);
    }
  }
  if (pipelinesStale) {
    rebuildPipelines();
  }
}

// The descriptor sets name the shadow map of their frame slot: the maps were made again.
void Renderer::updateShadowDescriptors() {
  for (uint32_t frame = 0; frame < MAX_FRAMES_IN_FLIGHT; ++frame) {
    vk::DescriptorImageInfo shadowInfo{.sampler = shadowMaps[frame].getSampler(),
                                       .imageView = shadowMaps[frame].getImageView(),
                                       .imageLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal};
    auto write = [&](vk::DescriptorSet set) {
      device.getDevice().updateDescriptorSets(vk::WriteDescriptorSet{.dstSet = set,
                                                                     .dstBinding = 1,
                                                                     .dstArrayElement = 0,
                                                                     .descriptorCount = 1,
                                                                     .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                                                                     .pImageInfo = &shadowInfo},
                                              {});
    };
    write(*globalDescriptorSets[frame]);
    for (uint32_t mirror = 0; mirror < MAX_MIRRORS; ++mirror) {
      write(*mirrorDescriptorSets[frame * MAX_MIRRORS + mirror]);
    }
  }
}

// Makes the pipelines again, for the shaders that are wanted (or the sample count, which only the pipelines and the pictures depend on).
void Renderer::rebuildPipelines() {
  device.waitIdle();
  usingRayTracingShaders = rayTracing && (rayOptions.shadows || rayOptions.reflections || rayOptions.lightShadows);
  pipeline.recreate(device, swapchain, shaderDirectory, usingRayTracingShaders);
  modelRenderer.recreatePipelines(swapchain, shaderDirectory, usingRayTracingShaders);
  airMap.recreatePipeline(shaderDirectory, usingRayTracingShaders);
  pipelinesStale = false;
}

void Renderer::recordBatch(FrameData const &frame, Batch const &batch, Material const *&boundMaterial) {
  vk::raii::CommandBuffer const &commandBuffer = frame.commandBuffer;
  if (batch.material != boundMaterial) {
    commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *pipeline.getPipelineLayout(), 1,
                                     batch.material->getDescriptorSet(), nullptr);
    boundMaterial = batch.material;
  }
  // The page's vertices at binding 0, this frame's per-draw data at binding 1.
  std::array<vk::Buffer, 2> vertexBuffers = {meshPool.getVertexBuffer(batch.page), frame.instanceBuffer.getBuffer()};
  std::array<vk::DeviceSize, 2> vertexOffsets = {0, 0};
  commandBuffer.bindVertexBuffers(0, vertexBuffers, vertexOffsets);
  commandBuffer.bindIndexBuffer(meshPool.getIndexBuffer(batch.page), 0, vk::IndexType::eUint32);

  // One indirect draw call draws the batch's meshes (more only if the device limits how many one call may draw).
  for (uint32_t drawn = 0; drawn < batch.commandCount; drawn += maxDrawIndirectCount) {
    uint32_t count = std::min(batch.commandCount - drawn, maxDrawIndirectCount);
    commandBuffer.drawIndexedIndirect(frame.indirectBuffer.getBuffer(),
                                      vk::DeviceSize{batch.firstCommand + drawn} * sizeof(vk::DrawIndexedIndirectCommand),
                                      count, sizeof(vk::DrawIndexedIndirectCommand));
    stats.drawCalls++;
  }
}

// The main pass's batches: the nearest first, and at the end the chunks that dissolve into the far terrain, with their pipeline.
void Renderer::recordMainBatches(FrameData const &frame) {
  Material const *boundMaterial = nullptr;
  // The chunks' opaque meshes that the GPU culled and made the commands of go first (what the CPU draws after them is the plants and what else
  // is in its draw list).
  bool const gpuFrame = gpuDraws.hasFrame(frameIndex) && gpuDraws.material();
  if (gpuFrame) {
    frame.commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *pipeline.getPipelineLayout(), 1,
                                           gpuDraws.material()->getDescriptorSet(), nullptr);
    boundMaterial = gpuDraws.material();
    stats.drawCalls += gpuDraws.recordDraws(frame.commandBuffer, frameIndex, GpuDraws::Pass::Main);
  }
  std::size_t index = 0;
  for (; index < batches.size() && batches[index].layer < DEPTH_BUCKETS; ++index) {
    recordBatch(frame, batches[index], boundMaterial);
  }
  if (index < batches.size() || gpuFrame) {
    frame.commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline.getFadePipeline(lampsActive));
    if (gpuFrame) {
      stats.drawCalls += gpuDraws.recordDraws(frame.commandBuffer, frameIndex, GpuDraws::Pass::Fade);
    }
    for (; index < batches.size(); ++index) {
      recordBatch(frame, batches[index], boundMaterial);
    }
  }
}

void Renderer::recordBatches(FrameData const &frame, std::vector<Batch> const &list) {
  Material const *boundMaterial = nullptr;
  for (Batch const &batch : list) {
    recordBatch(frame, batch, boundMaterial);
  }
}

void Renderer::recordPrecipitation(FrameData const &frame) {
  if (!weather.enabled) {
    return;
  }
  vk::raii::CommandBuffer const &commandBuffer = frame.commandBuffer;
  commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline.getPrecipitationPipeline());
  commandBuffer.draw(6, PRECIPITATION_BOXES * PRECIPITATION_PER_BOX, 0, 0);
  stats.drawCalls++;
}

void Renderer::recordLampGlow(FrameData const &frame) {
  if (lampGlow <= 0.0f || frameLights.empty()) {
    return;
  }
  vk::raii::CommandBuffer const &commandBuffer = frame.commandBuffer;
  commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline.getGlowPipeline());
  commandBuffer.draw(6, static_cast<uint32_t>(frameLights.size()), 0, 0);
  stats.drawCalls++;
}

void Renderer::recordParticles(FrameData const &frame) {
  if (particleAmount <= 0.0f || frameEmitters.empty()) {
    return;
  }
  vk::raii::CommandBuffer const &commandBuffer = frame.commandBuffer;
  commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline.getParticlePipeline());
  commandBuffer.draw(6, static_cast<uint32_t>(frameEmitters.size()) * PARTICLES_PER_EMITTER, 0, 0);
  stats.drawCalls++;
}

void Renderer::recordClouds(FrameData const &frame, float eyeHeight) {
  if (!clouds.enabled || clouds.opacity <= 0.0f) {
    return;
  }
  vk::raii::CommandBuffer const &commandBuffer = frame.commandBuffer;
  commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline.getCloudPipeline());
  commandBuffer.bindVertexBuffers(0, cloudVertexBuffer.getBuffer(), vk::DeviceSize{0});
  commandBuffer.bindIndexBuffer(cloudIndexBuffer.getBuffer(), 0, vk::IndexType::eUint32);

  // Blending needs the farthest sheet first. Whether that is the lowest or the highest depends on which side of
  // them the camera is on.
  std::array<uint32_t, Clouds::LAYERS> order;
  for (uint32_t sheet = 0; sheet < order.size(); ++sheet) {
    order[sheet] = sheet;
  }
  // (A blocky cloud is a slab: its middle is what counts.)
  float const middle = clouds.blocky ? 0.5f * clouds.thickness : 0.0f;
  auto distanceFromCamera = [&](uint32_t sheet) {
    return std::abs(clouds.altitude + middle + static_cast<float>(sheet) * clouds.layerSpacing - eyeHeight);
  };
  std::ranges::sort(order, [&](uint32_t a, uint32_t b) { return distanceFromCamera(a) > distanceFromCamera(b); });
  for (uint32_t sheet : order) {
    commandBuffer.drawIndexed(6, 1, sheet * 6, 0, 0);
    stats.drawCalls++;
  }
}

void Renderer::recordSky(FrameData const &frame) {
  vk::raii::CommandBuffer const &commandBuffer = frame.commandBuffer;
  commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline.getSkyPipeline());
  commandBuffer.draw(3, 1, 0, 0);
  stats.drawCalls++;
  // What is drawn next (the backdrop, the chunks) expects the scene pipeline to be bound.
  commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline.getPipeline(lampsActive));
}

void Renderer::recordMirrors(FrameData const &frame) {
  int const count = mirrorViews.count;
  if (count == 0) {
    return; // the pictures stay as they were: in the layout the water's descriptors say they are in
  }
  vk::raii::CommandBuffer const &commandBuffer = frame.commandBuffer;
  vk::Extent2D const extent = mirrorMap.getExtent();

  // This frame slot's pictures were last read by a frame that is finished (its fence was waited on), so their contents can
  // be thrown away. Every layer becomes something to draw into (the layers of mirrors there are not this frame are never
  // drawn, and are read by no water).
  transitionImageLayout(commandBuffer, mirrorMap.getImage(frameIndex), vk::ImageLayout::eUndefined,
                        vk::ImageLayout::eColorAttachmentOptimal, {}, vk::AccessFlagBits2::eColorAttachmentWrite,
                        vk::PipelineStageFlagBits2::eNone, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        vk::ImageAspectFlagBits::eColor, MAX_MIRRORS);

  // What is not covered by anything is the sky, which has no alpha: the water uses that to know where to add the sun and the
  // moon (see the scene shader).
  vk::ClearValue clearColor =
      vk::ClearColorValue(lighting.skyColor.r, lighting.skyColor.g, lighting.skyColor.b, 0.0f);
  vk::ClearValue clearDepth = vk::ClearDepthStencilValue(1.0f, 0);

  float areaShare = 0.0f;
  for (int mirror = 0; mirror < count; ++mirror) {
    // Only the part of the picture that the water on the screen reads is drawn (the rest is never looked at: see MirrorView::area).
    vk::Rect2D const area = mirrorRect(mirrorViews.views[static_cast<std::size_t>(mirror)].area, extent);
    areaShare += static_cast<float>(area.extent.width) * static_cast<float>(area.extent.height) /
                 (static_cast<float>(extent.width) * static_cast<float>(extent.height));
    // The multisampled pictures are shared by the reflections in turn, and thrown away after each: this one waits for the
    // one before to be finished with them.
    transitionImageLayout(commandBuffer, mirrorMap.getColorImage().getImage(), vk::ImageLayout::eUndefined,
                          vk::ImageLayout::eColorAttachmentOptimal, vk::AccessFlagBits2::eColorAttachmentWrite,
                          vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                          vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::ImageAspectFlagBits::eColor);
    transitionImageLayout(commandBuffer, mirrorMap.getDepthImage().getImage(), vk::ImageLayout::eUndefined,
                          vk::ImageLayout::eDepthAttachmentOptimal, vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
                          vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
                          vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests,
                          vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests,
                          vk::ImageAspectFlagBits::eDepth);

    vk::RenderingAttachmentInfo colorAttachmentInfo = {.imageView = mirrorMap.getColorImage().getImageView(),
                                                       .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
                                                       .resolveMode = vk::ResolveModeFlagBits::eAverage,
                                                       .resolveImageView = mirrorMap.getLayerView(frameIndex, mirror),
                                                       .resolveImageLayout = vk::ImageLayout::eColorAttachmentOptimal,
                                                       .loadOp = vk::AttachmentLoadOp::eClear,
                                                       .storeOp = vk::AttachmentStoreOp::eDontCare,
                                                       .clearValue = clearColor};
    vk::RenderingAttachmentInfo depthAttachmentInfo = {.imageView = mirrorMap.getDepthImage().getImageView(),
                                                       .imageLayout = vk::ImageLayout::eDepthAttachmentOptimal,
                                                       .loadOp = vk::AttachmentLoadOp::eClear,
                                                       .storeOp = vk::AttachmentStoreOp::eDontCare,
                                                       .clearValue = clearDepth};
    vk::RenderingInfo renderingInfo = {.renderArea = area,
                                       .layerCount = 1,
                                       .colorAttachmentCount = 1,
                                       .pColorAttachments = &colorAttachmentInfo,
                                       .pDepthAttachment = &depthAttachmentInfo};
    commandBuffer.beginRendering(renderingInfo);
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline.getPipeline(lampsActive));
    commandBuffer.setViewport(0, vk::Viewport(0.0f, static_cast<float>(extent.height), static_cast<float>(extent.width),
                                              -static_cast<float>(extent.height), 0.0f, 1.0f));
    commandBuffer.setScissor(0, area);
    // This mirror's own uniforms: the mirrored camera, and the cut at the water's plane.
    commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *pipeline.getPipelineLayout(), 0,
                                     *mirrorDescriptorSets[frameIndex * MAX_MIRRORS + static_cast<uint32_t>(mirror)],
                                     nullptr);

    // The same as the main pass, in the same order: the sky, the far terrain, the chunks, what is see-through, the clouds.
    MirrorBatches const &lists = mirrorBatches[static_cast<std::size_t>(mirror)];
    if (sky.enabled) {
      recordSky(frame);
    }
    recordBackdrop(frame, lists.backdrop, area);
    if (gpuDraws.hasFrame(frameIndex) && gpuDraws.material()) {
      commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *pipeline.getPipelineLayout(), 1,
                                       gpuDraws.material()->getDescriptorSet(), nullptr);
      stats.drawCalls += gpuDraws.recordDraws(commandBuffer, frameIndex, GpuDraws::Pass::Mirror0, static_cast<uint32_t>(mirror));
    }
    recordBatches(frame, lists.opaque);
    modelRenderer.recordScene(commandBuffer, frameIndex, false);
    if (!lists.translucent.empty()) {
      commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline.getTranslucentPipeline(lampsActive));
      recordBatches(frame, lists.translucent);
    }
    recordClouds(frame, mirrorViews.views[static_cast<std::size_t>(mirror)].eye.z);
    commandBuffer.endRendering();
  }
  stats.mirrorArea = areaShare / static_cast<float>(count);

  // The water reads the pictures next.
  transitionImageLayout(commandBuffer, mirrorMap.getImage(frameIndex), vk::ImageLayout::eColorAttachmentOptimal,
                        vk::ImageLayout::eShaderReadOnlyOptimal, vk::AccessFlagBits2::eColorAttachmentWrite,
                        vk::AccessFlagBits2::eShaderSampledRead, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        vk::PipelineStageFlagBits2::eFragmentShader, vk::ImageAspectFlagBits::eColor, MAX_MIRRORS);
}

void Renderer::recordBackdrop(FrameData const &frame, std::vector<Batch> const &list, vk::Rect2D area) {
  if (list.empty()) {
    return;
  }
  vk::raii::CommandBuffer const &commandBuffer = frame.commandBuffer;
  uint32_t highest = 0;
  for (Batch const &batch : list) {
    highest = std::max(highest, batch.layer);
  }

  // The highest layer first. After each, the depth buffer is cleared: what comes next paints over this layer wherever
  // it has anything to paint (the layers are nested, the finer one nearer to the camera), so the layers can overlap
  // without their surfaces fighting for depth.
  Material const *boundMaterial = nullptr;
  for (uint32_t layer = highest + 1; layer-- > 0;) {
    bool drawn = false;
    for (Batch const &batch : list) {
      if (batch.layer == layer) {
        recordBatch(frame, batch, boundMaterial);
        drawn = true;
      }
    }
    if (drawn) {
      vk::ClearAttachment clear{.aspectMask = vk::ImageAspectFlagBits::eDepth,
                                .clearValue = vk::ClearDepthStencilValue(1.0f, 0)};
      vk::ClearRect rect{.rect = area, .baseArrayLayer = 0, .layerCount = 1};
      commandBuffer.clearAttachments(clear, rect);
    }
  }
}

// Copies the swap chain image, as it is now, into a buffer that the CPU can read (saveScreenshot() does, once the frame is done).
void Renderer::recordScreenshot(vk::raii::CommandBuffer const &commandBuffer, uint32_t imageIndex) {
  vk::Extent2D const extent = swapchain.getExtent();
  screenshotWasHdr = swapchain.isHdr();
  vk::DeviceSize const bytes = vk::DeviceSize{extent.width} * extent.height * (screenshotWasHdr ? 8 : 4);
  if (screenshotBuffer.getSize() < bytes) {
    screenshotBuffer = Buffer(device, bytes, vk::BufferUsageFlagBits::eTransferDst,
                              vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
  }
  vk::Image const image = swapchain.getImages()[imageIndex];
  transitionImageLayout(commandBuffer, image, vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eTransferSrcOptimal,
                        vk::AccessFlagBits2::eColorAttachmentWrite, vk::AccessFlagBits2::eTransferRead, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        vk::PipelineStageFlagBits2::eCopy, vk::ImageAspectFlagBits::eColor);
  vk::BufferImageCopy const region{.imageSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor, .mipLevel = 0, .baseArrayLayer = 0, .layerCount = 1},
                                   .imageExtent = {extent.width, extent.height, 1}};
  commandBuffer.copyImageToBuffer(image, vk::ImageLayout::eTransferSrcOptimal, screenshotBuffer.getBuffer(), region);
  // Back to what it was, for what comes after (the overlay, or presenting).
  transitionImageLayout(commandBuffer, image, vk::ImageLayout::eTransferSrcOptimal, vk::ImageLayout::eColorAttachmentOptimal, vk::AccessFlagBits2::eTransferRead,
                        vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eCopy,
                        vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::ImageAspectFlagBits::eColor);
  screenshotRecorded = true;
}

void Renderer::saveScreenshot() {
  device.getDevice().waitIdle();
  vk::Extent2D const extent = swapchain.getExtent();
  auto const *pixels = static_cast<uint8_t const *>(screenshotBuffer.map());
  // The swap chain's bytes are blue first, or red first; the file wants red first and no alpha.
  bool const blueFirst = swapchain.getSurfaceFormat().format != vk::Format::eR8G8B8A8Srgb && swapchain.getSurfaceFormat().format != vk::Format::eR8G8B8A8Unorm;
  std::vector<uint8_t> rgb(std::size_t{extent.width} * extent.height * 3);
  if (screenshotWasHdr) {
    // scRGB, 16-bit floats (red, green, blue, alpha): what a file of 8 bits shows is the SDR picture of it, white at 1.0 (the paper white is taken off, and what is
    // above white clips) with the sRGB curve.
    auto const *halves = reinterpret_cast<uint16_t const *>(pixels);
    auto halfToFloat = [](uint16_t h) {
      uint32_t const sign = (h >> 15) & 1u;
      uint32_t const exponent = (h >> 10) & 0x1Fu;
      uint32_t const mantissa = h & 0x3FFu;
      float value;
      if (exponent == 0) {
        value = std::ldexp(static_cast<float>(mantissa), -24);
      } else if (exponent == 31) {
        value = mantissa == 0 ? 65504.0f : 0.0f; // (an infinity clips; a NaN is nothing)
      } else {
        value = std::ldexp(static_cast<float>(mantissa | 0x400u), static_cast<int>(exponent) - 25);
      }
      return sign != 0 ? -value : value;
    };
    float const toSdr = 1.0f / std::max(screenshotPaperScale, 1e-3f);
    auto encode = [&](uint16_t h) {
      float const linear = std::clamp(halfToFloat(h) * toSdr, 0.0f, 1.0f);
      float const gamma = linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
      return static_cast<uint8_t>(std::clamp(gamma * 255.0f + 0.5f, 0.0f, 255.0f));
    };
    // (How much of the picture is above white, by its brightest channel, in units of paper white: what the 8-bit file can't show.)
    std::array<std::size_t, 5> above{};
    float brightest = 0.0f;
    // GAME_SHOT_HDR_MAP=1 also writes where it is, as a picture of its own (<file>.hdrmap.png): what is at or under white in a dim gray, what is above it from red (just over) through
    // yellow to white (the headroom and over), for looking at the highlights that the 8-bit file clips.
    bool const wantMap = std::getenv("GAME_SHOT_HDR_MAP") != nullptr;
    std::vector<uint8_t> map(wantMap ? rgb.size() : 0);
    float const mapTop = std::max(getHdrPeakNits() / getHdrPaperWhiteNits(), 1.5f);
    for (std::size_t i = 0; i < std::size_t{extent.width} * extent.height; ++i) {
      rgb[i * 3 + 0] = encode(halves[i * 4 + 0]);
      rgb[i * 3 + 1] = encode(halves[i * 4 + 1]);
      rgb[i * 3 + 2] = encode(halves[i * 4 + 2]);
      float const m = std::max({halfToFloat(halves[i * 4 + 0]), halfToFloat(halves[i * 4 + 1]), halfToFloat(halves[i * 4 + 2])}) * toSdr;
      brightest = std::max(brightest, m);
      if (m > 1.0f) {
        ++above[m > 4.0f ? 4 : m > 2.0f ? 3 : m > 1.5f ? 2 : m > 1.2f ? 1 : 0];
      }
      if (wantMap) {
        if (m <= 1.0f) {
          for (int c = 0; c < 3; ++c) {
            map[i * 3 + static_cast<std::size_t>(c)] = static_cast<uint8_t>(rgb[i * 3 + static_cast<std::size_t>(c)] * 4 / 10);
          }
        } else {
          float const t = std::clamp((m - 1.0f) / (mapTop - 1.0f), 0.0f, 1.0f);
          map[i * 3 + 0] = 255;
          map[i * 3 + 1] = static_cast<uint8_t>(std::clamp(t * 2.0f, 0.0f, 1.0f) * 255.0f);
          map[i * 3 + 2] = static_cast<uint8_t>(std::clamp(t * 2.0f - 1.0f, 0.0f, 1.0f) * 255.0f);
        }
      }
    }
    if (wantMap) {
      writePng(std::filesystem::path(screenshotRequest->path.string() + ".hdrmap.png"), extent.width, extent.height, map);
    }
    float const total = static_cast<float>(std::size_t{extent.width} * extent.height);
    char line[320];
    std::snprintf(line, sizeof(line), "Screenshot (HDR): above white: %.2f%% in 1-1.2, %.2f%% in 1.2-1.5, %.2f%% in 1.5-2, %.2f%% in 2-4, %.3f%% over 4; brightest %.2f x paper white\n",
                100.0f * static_cast<float>(above[0]) / total, 100.0f * static_cast<float>(above[1]) / total, 100.0f * static_cast<float>(above[2]) / total,
                100.0f * static_cast<float>(above[3]) / total, 100.0f * static_cast<float>(above[4]) / total, brightest);
    std::cout << line << std::endl;
  } else {
    for (std::size_t i = 0; i < std::size_t{extent.width} * extent.height; ++i) {
      rgb[i * 3 + 0] = pixels[i * 4 + (blueFirst ? 2 : 0)];
      rgb[i * 3 + 1] = pixels[i * 4 + 1];
      rgb[i * 3 + 2] = pixels[i * 4 + (blueFirst ? 0 : 2)];
    }
  }
  if (writePng(screenshotRequest->path, extent.width, extent.height, rgb)) {
    std::cout << "Screenshot: " << screenshotRequest->path.string() << " (" << extent.width << "x" << extent.height << ")" << std::endl;
  } else {
    std::cerr << "Screenshot: could not write " << screenshotRequest->path.string() << std::endl;
  }
  screenshotRequest.reset();
  screenshotRecorded = false;
}

void Renderer::recordCommandBuffer(FrameData &frame, uint32_t imageIndex, std::vector<DrawItem> const &drawList) {
  vk::raii::CommandBuffer const &commandBuffer = frame.commandBuffer;

  bool const tracing = tracedShadows || tracedReflections || tracedLightShadows;
  if (tracing) {
    // (A frame that keeps the list is given no meshes for it: the world's chunks are what the list holds, see World::isTracedSetKept().)
    rayTracing->beginFrame(frameCounter, eyePosition, tracedSetKept);
  }
  auto buildStart = std::chrono::steady_clock::now();
  buildDraws(frame, drawList);
  stats.buildDrawsMs =
      std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - buildStart).count();
  // What the GPU draws itself (see GpuDraws): its counts, from a frame or two ago, are added to what the CPU's lists come to.
  stats.gpuDraws = gpuDraws.isFrameActive() && canDrawOnGpu();
  stats.gpuDrawEntries = gpuDraws.getUsed();
  if (stats.gpuDraws) {
    stats.triangles += gpuDrawStats.mainTriangles;
    stats.meshesDrawn += gpuDrawStats.mainMeshes;
    stats.drawCommands += gpuDrawStats.commands;
    stats.shadowTriangles += gpuDrawStats.shadowTriangles;
    stats.shadowMeshes += gpuDrawStats.shadowCasters;
    stats.mirrorTriangles += gpuDrawStats.mirrorTriangles;
  }
  uploadDebugLines(frame);
  // The copies of models: sorted, culled against the camera and written into this frame slot's instance buffer.
  modelRenderer.prepare(frameIndex, frameViewProjection, temporalFrame, previousViewValid ? previousViewProjection : frameViewProjection);
  stats.modelInstances = modelRenderer.getInstanceCount();
  stats.modelsDrawn = modelRenderer.getVisibleCount();
  if (tracing) {
    // The copies of models cast shadows wherever they are (in range), seen or not, and are in the reflections.
    float const reach = std::max({tracedShadows ? rayOptions.distance : 0.0f, tracedReflections ? rayOptions.reflectionDistance : 0.0f,
                                  tracedLightShadows ? LAMP_SHADOW_REACH : 0.0f}) + RAY_RANGE_MARGIN;
    uint8_t const mask = static_cast<uint8_t>((tracedShadows || tracedLightShadows ? RT_MASK_SHADOW : 0) | (tracedReflections ? RT_MASK_REFLECTION : 0));
    for (ModelRenderer::Instance const &instance : modelRenderer.getInstances()) {
      if (glm::distance(eyePosition, glm::vec3(instance.transform[3])) <= reach) {
        rayTracing->addModel(*instance.model, instance.transform, mask);
      }
    }
  }

  commandBuffer.begin({});

  // Read the GPU's clock at the start of a stretch of work; the difference between two of these is how long the GPU
  // took for what was recorded between them.
  auto stamp = [&](uint32_t which, vk::PipelineStageFlagBits stage) {
    if (timestampsSupported) {
      commandBuffer.writeTimestamp(stage, *timestampQueryPool, frameIndex * TIMESTAMPS_PER_FRAME + which);
    }
  };
  if (timestampsSupported) {
    commandBuffer.resetQueryPool(*timestampQueryPool, frameIndex * TIMESTAMPS_PER_FRAME, TIMESTAMPS_PER_FRAME);
  }
  stamp(STAMP_START, vk::PipelineStageFlagBits::eTopOfPipe);

  // Copy the meshes created since the last frame into the pool before anything draws them.
  meshPool.recordUploads(commandBuffer);
  stamp(STAMP_UPLOADS_DONE, vk::PipelineStageFlagBits::eBottomOfPipe);

  // The chunks' opaque meshes are culled and their draw commands made, for every pass that draws them (the shadow map first).
  if (gpuDraws.isFrameActive() && canDrawOnGpu()) {
    gpuDraws.record(commandBuffer, frameIndex);
  } else {
    gpuDraws.skip(frameIndex);
  }
  stamp(STAMP_CULL_DONE, vk::PipelineStageFlagBits::eBottomOfPipe);

  if (tracing) {
    // The acceleration structures the shaders trace rays against, in the place of the shadow pass (which is what this stretch of the frame is timed as).
    rayTracing->record(commandBuffer, frameIndex);
    stats.rayTracing = rayTracing->getStats();
    tracedSetBuilt = rayTracing->builtMeshSet();
    tracedSetLacking = rayTracing->lackedMeshSet();
  } else {
    stats.rayTracing = RayTracingStats{};
    tracedSetBuilt = false;
    tracedSetLacking = false;
  }
  if (tracedShadows) {
    recordUnusedShadowMap(frame);
  } else {
    recordShadowPass(frame);
    if (sunShadow.enabled && shadowReducer.isSupported()) {
      // The shadow map is left readable: shrink it to a picture of what the sun sees, for skipping chunks it can't.
      shadowReducer.record(commandBuffer, frameIndex, shadowMaps[frameIndex].getImageView(),
                           vk::Extent2D{shadowMapSize, shadowMapSize}, sunShadow.viewProjection, glm::mat4(1.0f));
    }
  }
  stats.tracedShadows = tracedShadows;
  stamp(STAMP_SHADOW_DONE, vk::PipelineStageFlagBits::eBottomOfPipe);

  // The clouds' pattern, for the clouds themselves, the shade they cast on the ground and their mirror image in the water.
  // Nothing reads it unless the clouds are drawn, blocky.
  cloudMap.record(commandBuffer, frameIndex, *globalDescriptorSets[frameIndex],
                  clouds.enabled && clouds.opacity > 0.0f && clouds.blocky);

  // The sky's colors, for the surfaces that mirror it (the world's materials, the models).
  skyMap.record(commandBuffer, frameIndex, *globalDescriptorSets[frameIndex]);

  // How much of the air the sun lights, for the shafts of light: they need the shadow map and the clouds' pattern, and are only
  // worked out while the sun is up.
  airMap.record(commandBuffer, frameIndex, *globalDescriptorSets[frameIndex],
                atmosphere.enabled && atmosphere.shafts && atmosphere.shaftStrength > 0.0f && sunDirection.z > -0.15f);

  // The reflections of the water: the world seen from the other side of each water plane, for the scene's water to show.
  recordMirrors(frame);
  stamp(STAMP_MIRROR_DONE, vk::PipelineStageFlagBits::eBottomOfPipe);

  // Before starting rendering, transition the swapchain image to vk::ImageLayout::eColorAttachmentOptimal
  transitionImageLayout(commandBuffer, swapchain.getImages()[imageIndex], vk::ImageLayout::eUndefined,
                        vk::ImageLayout::eColorAttachmentOptimal,
                        {}, // srcAccessMask (no need to wait for previous operations)
                        vk::AccessFlagBits2::eColorAttachmentWrite,         // dstAccessMask
                        vk::PipelineStageFlagBits2::eColorAttachmentOutput, // srcStage
                        vk::PipelineStageFlagBits2::eColorAttachmentOutput, // dstStage
                        vk::ImageAspectFlagBits::eColor);

  // Transition the multisampled color image to vk::ImageLayout::eColorAttachmentOptimal
  transitionImageLayout(commandBuffer, swapchain.getColorImage().getImage(), vk::ImageLayout::eUndefined,
                        vk::ImageLayout::eColorAttachmentOptimal, vk::AccessFlagBits2::eColorAttachmentWrite,
                        vk::AccessFlagBits2::eColorAttachmentWrite,
                        vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::ImageAspectFlagBits::eColor);

  // Transition the depth image to vk::ImageLayout::eDepthAttachmentOptimal
  transitionImageLayout(commandBuffer, swapchain.getDepthImage().getImage(), vk::ImageLayout::eUndefined,
                        vk::ImageLayout::eDepthAttachmentOptimal, vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
                        vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
                        vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests,
                        vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests,
                        vk::ImageAspectFlagBits::eDepth);

  // The submission waits for the swap chain image at the color attachment output stage, and a timestamp written at
  // that stage waits with it: so the time since the shadow pass ended is the GPU waiting for the display.
  // The depth the scene pass resolves into, which the occlusion pass reads afterwards. The last frame's occlusion pass may
  // still be reading it, so the writes wait for that.
  bool const occlusionPass = occlusionReducer.isSupported();
  if (occlusionPass) {
    transitionImageLayout(commandBuffer, swapchain.getResolvedDepthImage().getImage(), vk::ImageLayout::eUndefined,
                          vk::ImageLayout::eDepthAttachmentOptimal, {},
                          vk::AccessFlagBits2::eDepthStencilAttachmentWrite | vk::AccessFlagBits2::eColorAttachmentWrite,
                          vk::PipelineStageFlagBits2::eComputeShader,
                          vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests |
                              vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                          vk::ImageAspectFlagBits::eDepth);
  }

  stamp(STAMP_IMAGE_READY, vk::PipelineStageFlagBits::eColorAttachmentOutput);

  // The wireframe debug view: outlines over the scene, or on their own (over a dark background, so that they show).
  bool const wireOverlay = wireframeMode == WireframeMode::Overlay && pipeline.hasWireframe();
  bool const wireOnly = wireframeMode == WireframeMode::Only && pipeline.hasWireframe();

  vk::ClearValue clearColor = wireOnly ? vk::ClearColorValue(0.02f, 0.02f, 0.03f, 1.0f)
                                       : vk::ClearColorValue(lighting.skyColor.r, lighting.skyColor.g,
                                                             lighting.skyColor.b, 1.0f);
  vk::ClearValue clearDepth = vk::ClearDepthStencilValue(1.0f, 0);

  // The scene is drawn this big: the window's size, or smaller (then resolved into a picture of its own and stretched into the swap chain image below).
  vk::Extent2D const renderExtent = swapchain.getRenderExtent();
  bool const scaled = swapchain.isScaled();
  // (In the HDR mode the scene is never resolved into the swap chain image: the output pass makes that from the scene's picture.)
  bool const hdr = swapchain.isHdr();
  bool const sceneInImage = swapchain.hasSceneImage();
  if (sceneInImage) {
    transitionImageLayout(commandBuffer, swapchain.getSceneImage().getImage(), vk::ImageLayout::eUndefined, vk::ImageLayout::eColorAttachmentOptimal, {},
                          vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                          vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::ImageAspectFlagBits::eColor);
  }

  // Color attachment (multisampled) with resolve attachment
  vk::RenderingAttachmentInfo colorAttachmentInfo = {.imageView = swapchain.getColorImage().getImageView(),
                                                     .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
                                                     .resolveMode = vk::ResolveModeFlagBits::eAverage,
                                                     .resolveImageView = sceneInImage ? swapchain.getSceneImage().getImageView() : *swapchain.getImageViews()[imageIndex],
                                                     .resolveImageLayout = vk::ImageLayout::eColorAttachmentOptimal,
                                                     .loadOp = vk::AttachmentLoadOp::eClear,
                                                     // Only the resolved image is used afterwards (the overlay draws
                                                     // onto that), so the multisampled one needn't be written out.
                                                     .storeOp = vk::AttachmentStoreOp::eDontCare,
                                                     .clearValue = clearColor};

  // Depth attachment
  vk::RenderingAttachmentInfo depthAttachmentInfo = {.imageView = swapchain.getDepthImage().getImageView(),
                                                     .imageLayout = vk::ImageLayout::eDepthAttachmentOptimal,
                                                     .loadOp = vk::AttachmentLoadOp::eClear,
                                                     .storeOp = vk::AttachmentStoreOp::eDontCare,
                                                     .clearValue = clearDepth};
  if (occlusionPass) {
    depthAttachmentInfo.resolveMode = occlusionReducer.getResolveMode();
    depthAttachmentInfo.resolveImageView = swapchain.getResolvedDepthImage().getImageView();
    depthAttachmentInfo.resolveImageLayout = vk::ImageLayout::eDepthAttachmentOptimal;
  }

  vk::RenderingInfo renderingInfo = {.renderArea = {.offset = {0, 0}, .extent = renderExtent},
                                     .layerCount = 1,
                                     .colorAttachmentCount = 1,
                                     .pColorAttachments = &colorAttachmentInfo,
                                     .pDepthAttachment = &depthAttachmentInfo};

  commandBuffer.beginRendering(renderingInfo);
  commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics,
                             wireOnly ? *pipeline.getWireframeOnlyPipeline() : *pipeline.getPipeline(lampsActive));
  // Negative height flips Y for Vulkan.
  commandBuffer.setViewport(0, vk::Viewport(0.0f, static_cast<float>(renderExtent.height), static_cast<float>(renderExtent.width),
                                            -static_cast<float>(renderExtent.height), 0.0f, 1.0f));
  commandBuffer.setScissor(0, vk::Rect2D(vk::Offset2D(0, 0), renderExtent));
  commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *pipeline.getPipelineLayout(), 0,
                                   *globalDescriptorSets[frameIndex], nullptr);

  stats.overlayMs = 0.0f;
  if (!wireOnly && sky.enabled) {
    recordSky(frame);
  }
  stamp(STAMP_SKY_DONE, vk::PipelineStageFlagBits::eBottomOfPipe);
  recordBackdrop(frame, backdropBatches, vk::Rect2D(vk::Offset2D(0, 0), renderExtent));
  stamp(STAMP_BACKDROP_DONE, vk::PipelineStageFlagBits::eBottomOfPipe);
  if (wireOnly) {
    // The outlines write no depth, and occlusion culling works from the depth of what was drawn: draw the chunks' depth
    // invisibly first, so that what is outlined is what is left after every kind of culling, as in the normal view.
    uint32_t const drawCalls = stats.drawCalls;
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline.getWireframeDepthPipeline());
    recordBatches(frame, batches);
    stats.drawCalls = drawCalls;
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline.getWireframeOnlyPipeline());
    recordBatches(frame, batches);
  } else {
    recordMainBatches(frame);
    // The models go after the world's opaque surfaces: what they would be hidden behind is already in the depth buffer.
    modelRenderer.recordScene(commandBuffer, frameIndex, true);
  }
  stamp(STAMP_OPAQUE_DONE, vk::PipelineStageFlagBits::eBottomOfPipe);
  if (!translucentBatches.empty()) {
    // See-through surfaces go on top of everything opaque. The dynamic viewport and scissor and the bound
    // descriptor sets carry over: the layouts are the same. (The outlines have nothing to blend.)
    if (!wireOnly) {
      commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline.getTranslucentPipeline(lampsActive));
    }
    recordBatches(frame, translucentBatches);
  }
  stamp(STAMP_TRANSLUCENT_DONE, vk::PipelineStageFlagBits::eBottomOfPipe);
  if (!wireOnly) {
    // The halos of the lamps: added over what is there, behind the rain and the clouds.
    recordLampGlow(frame);
    // The smoke, the steam and the sparks of the machines: blended over what is there, behind the rain and the clouds.
    recordParticles(frame);
    // The rain falls under the clouds: seen from above them it is behind them (drawn before they are blended over it), and seen from
    // below it is in front of them.
    bool const aboveClouds = clouds.enabled && eyePosition.z > weather.top;
    if (aboveClouds) {
      recordPrecipitation(frame);
    }
    recordClouds(frame, eyePosition.z);
    if (!aboveClouds) {
      recordPrecipitation(frame);
    }
  }
  stamp(STAMP_CLOUDS_DONE, vk::PipelineStageFlagBits::eBottomOfPipe);
  if (wireOverlay) {
    // The outlines of what was drawn, over it. The far terrain isn't outlined: it is drawn in layers with the depth
    // cleared between them, so there is no depth to hide the lines by. They are extra draws of the same meshes, not
    // counted as draw calls of the frame.
    uint32_t const drawCalls = stats.drawCalls;
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline.getWireframeOverlayPipeline());
    recordBatches(frame, batches);
    recordBatches(frame, translucentBatches);
    stats.drawCalls = drawCalls;
  }
  if (frame.debugVertexCount > 0) {
    // Debug lines go on top of everything. The bound descriptor set 0 (the camera) carries over.
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline.getLinePipeline());
    commandBuffer.setDepthTestEnable(debugLineDepthTest ? vk::True : vk::False);
    commandBuffer.bindVertexBuffers(0, frame.debugBuffer.getBuffer(), vk::DeviceSize{0});
    commandBuffer.draw(frame.debugVertexCount, 1, 0, 0);
  }
  commandBuffer.endRendering();
  if (occlusionPass) {
    // The scene pass has resolved its depth into the image: from now on it is read, by the occlusion pass.
    // (Read by the occlusion pass, and, when objects' motion vectors are drawn, as the depth that tests them.)
    transitionImageLayout(commandBuffer, swapchain.getResolvedDepthImage().getImage(),
                          vk::ImageLayout::eDepthAttachmentOptimal, vk::ImageLayout::eDepthStencilReadOnlyOptimal,
                          vk::AccessFlagBits2::eDepthStencilAttachmentWrite | vk::AccessFlagBits2::eColorAttachmentWrite,
                          vk::AccessFlagBits2::eShaderSampledRead | vk::AccessFlagBits2::eDepthStencilAttachmentRead,
                          vk::PipelineStageFlagBits2::eAllGraphics,
                          vk::PipelineStageFlagBits2::eComputeShader | vk::PipelineStageFlagBits2::eFragmentShader |
                              vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests,
                          vk::ImageAspectFlagBits::eDepth);
    occlusionReducer.record(commandBuffer, frameIndex, swapchain.getResolvedDepthImage().getImageView(),
                            renderExtent, frameViewProjection, frameProjection);
  }
  stamp(STAMP_UPSCALE_START, vk::PipelineStageFlagBits::eBottomOfPipe);
  // Where the upscalers' last pass draws: the swap chain image, or in the HDR mode a float picture of the window's size that the output pass reads.
  vk::ImageView const upscaleTarget = hdr ? swapchain.getOutputImage().getImageView() : *swapchain.getImageViews()[imageIndex];
  bool const upscaledToOutput = hdr && scaled && ((temporalFrame && occlusionPass) || getUpscaleMode() == UpscaleMode::Fsr1);
  if (upscaledToOutput) {
    // (What the output pass of the frame before read of it is over: it is earlier in the queue.)
    transitionImageLayout(commandBuffer, swapchain.getOutputImage().getImage(), vk::ImageLayout::eUndefined, vk::ImageLayout::eColorAttachmentOptimal,
                          vk::AccessFlagBits2::eShaderSampledRead, vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eFragmentShader,
                          vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::ImageAspectFlagBits::eColor);
  }
  if (scaled && temporalFrame && occlusionPass) {
    // The temporal upscaler: motion vectors from the depth and the two cameras, this frame's samples blended into the history, sharpened into the swap chain image.
    vk::Format const format = swapchain.getSurfaceFormat().format;
    // (RCAS writes linear values for an sRGB swap chain, which encodes them, and for the HDR mode's float picture, which keeps them.)
    bool const srgb = hdr || format == vk::Format::eB8G8R8A8Srgb || format == vk::Format::eR8G8B8A8Srgb;
    TemporalInputs inputs;
    inputs.color = swapchain.getSceneGammaView();
    inputs.colorImage = swapchain.getSceneImage().getImage();
    inputs.depth = swapchain.getResolvedDepthImage().getImageView();
    inputs.depthImage = swapchain.getResolvedDepthImage().getImage();
    inputs.depthFormat = swapchain.getDepthFormat();
    inputs.colorFormat = swapchain.getSceneGammaFormat();
    inputs.renderExtent = renderExtent;
    // This frame's clip space (jittered) to the last frame's (not): worked out in double, since a world position is large next to what the matrices resolve.
    glm::dmat4 const jitteredViewProjection = glm::dmat4(jitteredProjection) * glm::dmat4(frameView);
    inputs.reproject = glm::mat4(glm::dmat4(previousViewProjection) * glm::inverse(jitteredViewProjection));
    inputs.jitterPixels = jitterPixels;
    inputs.jitterNdc = jitterNdc;
    inputs.reset = temporalReset;
    {
      // The camera's planes and field of view, from the projection (a right handed one with depth from 0 to 1: glm::perspective).
      float const a = frameProjection[2][2];
      float const b = frameProjection[3][2];
      if (std::abs(a) > 1e-9f && std::abs(a + 1.0f) > 1e-9f) {
        inputs.cameraNear = std::abs(b / a);
        inputs.cameraFar = std::abs(b / (a + 1.0f));
      }
      if (std::abs(frameProjection[1][1]) > 1e-6f) {
        inputs.cameraFovY = 2.0f * std::atan(1.0f / std::abs(frameProjection[1][1]));
      }
    }
    // What moves by itself (the models: machines' parts, the items on the belts) has vectors of its own.
    static bool const noModelMotion = std::getenv("GAME_NO_MODEL_MOTION") != nullptr; // (to compare: the camera's vectors alone)
    if (modelRenderer.hasInstances() && !noModelMotion) {
      inputs.drawObjectMotion = [this, renderExtent](vk::raii::CommandBuffer const &commands, vk::ImageView motionView) {
        modelRenderer.recordMotion(commands, frameIndex, renderExtent, jitterNdc, motionView, swapchain.getResolvedDepthImage().getImageView());
      };
    }
    TemporalBackend *backend = nullptr;
    if (getUpscaleMode() == UpscaleMode::Dlss && dlss) {
      backend = dlss.get();
    } else if (getUpscaleMode() == UpscaleMode::Xess && xess) {
      backend = xess.get();
    } else if (getUpscaleMode() == UpscaleMode::Fsr3 && fsr3) {
      backend = fsr3.get();
    }
    if (backend) {
      if (!upscaler->recordBackend(commandBuffer, frameIndex, inputs, *backend, upscaleTarget, swapchain.getExtent(), upscaleSharpness, srgb)) {
        // (This frame's picture is lost: the swap chain image is as the scene left it. The built-in upscaler takes over from the next frame.)
        if (backend == dlss.get()) {
          dlssFailed = true;
          dlssProblem = "DLSS failed while drawing";
        } else if (backend == xess.get()) {
          xessFailed = true;
          xessProblem = "XeSS failed while drawing";
        } else {
          fsr3Failed = true;
          fsr3Problem = "FSR 3 failed while drawing";
        }
      }
    } else {
      upscaler->recordTemporal(commandBuffer, frameIndex, inputs, upscaleTarget, swapchain.getExtent(), upscaleSharpness, srgb);
    }
    previousViewProjection = frameViewProjection;
    previousEye = eyePosition;
    previousViewValid = true;
  } else if (scaled && getUpscaleMode() == UpscaleMode::Fsr1) {
    // The scene was drawn smaller than the window: FSR 1 makes the window's picture of it (EASU) and sharpens that into the swap chain image (RCAS).
    vk::Format const format = swapchain.getSurfaceFormat().format;
    bool const srgb = hdr || format == vk::Format::eB8G8R8A8Srgb || format == vk::Format::eR8G8B8A8Srgb;
    upscaler->record(commandBuffer, frameIndex, swapchain.getSceneGammaView(), swapchain.getSceneImage().getImage(), renderExtent,
                     upscaleTarget, swapchain.getExtent(), upscaleSharpness, srgb);
  } else if (scaled && !hdr) {
    // The scene was drawn smaller than the window: stretch it into the swap chain image (the menus are drawn over it, at the window's size).
    vk::Image const target = swapchain.getImages()[imageIndex];
    transitionImageLayout(commandBuffer, swapchain.getSceneImage().getImage(), vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eTransferSrcOptimal,
                          vk::AccessFlagBits2::eColorAttachmentWrite, vk::AccessFlagBits2::eTransferRead, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                          vk::PipelineStageFlagBits2::eBlit, vk::ImageAspectFlagBits::eColor);
    transitionImageLayout(commandBuffer, target, vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eTransferDstOptimal, {},
                          vk::AccessFlagBits2::eTransferWrite, vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::PipelineStageFlagBits2::eBlit,
                          vk::ImageAspectFlagBits::eColor);
    vk::ImageBlit region{.srcSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor, .mipLevel = 0, .baseArrayLayer = 0, .layerCount = 1},
                         .dstSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor, .mipLevel = 0, .baseArrayLayer = 0, .layerCount = 1}};
    region.srcOffsets[1] = vk::Offset3D{static_cast<int32_t>(renderExtent.width), static_cast<int32_t>(renderExtent.height), 1};
    region.dstOffsets[1] = vk::Offset3D{static_cast<int32_t>(swapchain.getExtent().width), static_cast<int32_t>(swapchain.getExtent().height), 1};
    commandBuffer.blitImage(swapchain.getSceneImage().getImage(), vk::ImageLayout::eTransferSrcOptimal, target, vk::ImageLayout::eTransferDstOptimal, region,
                            vk::Filter::eLinear);
    transitionImageLayout(commandBuffer, target, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eColorAttachmentOptimal, vk::AccessFlagBits2::eTransferWrite,
                          vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eBlit, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                          vk::ImageAspectFlagBits::eColor);
  }
  stamp(STAMP_SCENE_DONE, vk::PipelineStageFlagBits::eBottomOfPipe);

  if (hdr) {
    // The HDR mode: the menus are drawn into a picture of their own (cleared to nothing), and the output pass makes the swap chain's picture from the scene's (or the
    // upscaler's) and theirs.
    auto overlayStart = std::chrono::steady_clock::now();
    vk::ImageView sourceView;
    vk::Extent2D sourceExtent;
    if (upscaledToOutput) {
      transitionImageLayout(commandBuffer, swapchain.getOutputImage().getImage(), vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eShaderReadOnlyOptimal,
                            vk::AccessFlagBits2::eColorAttachmentWrite, vk::AccessFlagBits2::eShaderSampledRead, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                            vk::PipelineStageFlagBits2::eFragmentShader, vk::ImageAspectFlagBits::eColor);
      sourceView = swapchain.getOutputImage().getImageView();
      sourceExtent = swapchain.getExtent();
    } else {
      // (Drawn at the window's size, or smaller and then stretched by the output pass's linear filter: the bilinear upscaler.)
      transitionImageLayout(commandBuffer, swapchain.getSceneImage().getImage(), vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eShaderReadOnlyOptimal,
                            vk::AccessFlagBits2::eColorAttachmentWrite, vk::AccessFlagBits2::eShaderSampledRead, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                            vk::PipelineStageFlagBits2::eFragmentShader, vk::ImageAspectFlagBits::eColor);
      sourceView = swapchain.getSceneImage().getImageView();
      sourceExtent = renderExtent;
    }
    (void)sourceExtent;

    vk::Image const uiImage = swapchain.getUiImage().getImage();
    transitionImageLayout(commandBuffer, uiImage, vk::ImageLayout::eUndefined, vk::ImageLayout::eColorAttachmentOptimal, vk::AccessFlagBits2::eShaderSampledRead,
                          vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eFragmentShader,
                          vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::ImageAspectFlagBits::eColor);
    vk::RenderingAttachmentInfo uiAttachment = {.imageView = swapchain.getUiImage().getImageView(),
                                                .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
                                                .loadOp = vk::AttachmentLoadOp::eClear,
                                                .storeOp = vk::AttachmentStoreOp::eStore,
                                                .clearValue = vk::ClearColorValue(0.0f, 0.0f, 0.0f, 0.0f)};
    commandBuffer.beginRendering(vk::RenderingInfo{.renderArea = {.offset = {0, 0}, .extent = swapchain.getExtent()},
                                                   .layerCount = 1,
                                                   .colorAttachmentCount = 1,
                                                   .pColorAttachments = &uiAttachment});
    // (A picture asked for without the menus is made without them, as in SDR.)
    if (overlay && !(screenshotRequest && !screenshotRequest->withOverlay)) {
      overlay(*commandBuffer);
    }
    commandBuffer.endRendering();
    transitionImageLayout(commandBuffer, uiImage, vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eShaderReadOnlyOptimal,
                          vk::AccessFlagBits2::eColorAttachmentWrite, vk::AccessFlagBits2::eShaderSampledRead, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                          vk::PipelineStageFlagBits2::eFragmentShader, vk::ImageAspectFlagBits::eColor);

    float const paperWhite = getHdrPaperWhiteNits();
    float const paperScale = paperWhite / 80.0f;
    hdrOutput->record(commandBuffer, frameIndex, sourceView, swapchain.getUiImage().getImageView(), *swapchain.getImageViews()[imageIndex], swapchain.getExtent(),
                      paperScale, getHdrHeadroom());
    screenshotPaperScale = paperScale;
    if (screenshotRequest) {
      recordScreenshot(commandBuffer, imageIndex);
    }
    stats.overlayMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - overlayStart).count();
  } else if (screenshotRequest && !screenshotRequest->withOverlay) {
    recordScreenshot(commandBuffer, imageIndex);
  }
  if (!hdr && overlay) {
    auto overlayStart = std::chrono::steady_clock::now();

    // The scene pass resolved into the swapchain image; the overlay pass loads it, so the resolve's
    // writes must be visible to the overlay's attachment reads and writes.
    transitionImageLayout(commandBuffer, swapchain.getImages()[imageIndex], vk::ImageLayout::eColorAttachmentOptimal,
                          vk::ImageLayout::eColorAttachmentOptimal, vk::AccessFlagBits2::eColorAttachmentWrite,
                          vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite,
                          vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                          vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::ImageAspectFlagBits::eColor);

    vk::RenderingAttachmentInfo overlayColorAttachmentInfo = {.imageView = swapchain.getImageViews()[imageIndex],
                                                              .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
                                                              .loadOp = vk::AttachmentLoadOp::eLoad,
                                                              .storeOp = vk::AttachmentStoreOp::eStore};
    vk::RenderingInfo overlayRenderingInfo = {.renderArea = {.offset = {0, 0}, .extent = swapchain.getExtent()},
                                              .layerCount = 1,
                                              .colorAttachmentCount = 1,
                                              .pColorAttachments = &overlayColorAttachmentInfo};
    commandBuffer.beginRendering(overlayRenderingInfo);
    overlay(*commandBuffer);
    commandBuffer.endRendering();

    stats.overlayMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - overlayStart).count();
  }
  if (!hdr && screenshotRequest && screenshotRequest->withOverlay) {
    recordScreenshot(commandBuffer, imageIndex);
  }

  // After rendering, transition the swapchain image to vk::ImageLayout::ePresentSrcKHR
  transitionImageLayout(commandBuffer, swapchain.getImages()[imageIndex], vk::ImageLayout::eColorAttachmentOptimal,
                        vk::ImageLayout::ePresentSrcKHR,
                        vk::AccessFlagBits2::eColorAttachmentWrite,         // srcAccessMask
                        {},                                                 // dstAccessMask
                        vk::PipelineStageFlagBits2::eColorAttachmentOutput, // srcStage
                        vk::PipelineStageFlagBits2::eBottomOfPipe,          // dstStage
                        vk::ImageAspectFlagBits::eColor);

  stamp(STAMP_END, vk::PipelineStageFlagBits::eBottomOfPipe);
  commandBuffer.end();
}
