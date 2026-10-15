#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>
#include <glm/glm.hpp>
#include <vulkan/vulkan_raii.hpp>

#include "Engine/Device.hpp"
#include "Engine/Mesh.hpp"
#include "Engine/Swapchain.hpp"

/**
 * @brief Per-draw data, read by the vertex shader as per-instance vertex attributes (binding 1).
 *
 * Every draw is one instance, and an indirect draw command selects its element of the instance buffer
 * with its firstInstance.
 */
struct InstanceData {
  glm::mat4 model;

  /**
   * @brief Describe how the instance buffer is laid out for the pipeline's vertex input state.
   * @return The binding description (advances once per instance, not per vertex).
   */
  static vk::VertexInputBindingDescription getBindingDescription() {
    return {.binding = 1, .stride = sizeof(InstanceData), .inputRate = vk::VertexInputRate::eInstance};
  }

  /**
   * @brief Describe the instance attributes: the four columns of the model matrix, at locations 5 to 8
   * (after the five vertex attributes).
   * @return The attribute descriptions.
   */
  static std::array<vk::VertexInputAttributeDescription, 4> getAttributeDescriptions() {
    std::array<vk::VertexInputAttributeDescription, 4> attributes;
    for (uint32_t column = 0; column < attributes.size(); ++column) {
      attributes[column] = {.location = 5 + column,
                            .binding = 1,
                            .format = vk::Format::eR32G32B32A32Sfloat,
                            .offset = static_cast<uint32_t>(offsetof(InstanceData, model) + column * sizeof(glm::vec4))};
    }
    return attributes;
  }
};

/**
 * @brief One end of a debug line: where it is and what color it is drawn in (linear RGB, unlit).
 */
struct DebugLineVertex {
  glm::vec3 position;
  glm::vec3 color;

  /**
   * @brief Describe how the debug line vertex buffer is laid out for the pipeline's vertex input state.
   * @return The binding description.
   */
  static vk::VertexInputBindingDescription getBindingDescription() {
    return {.binding = 0, .stride = sizeof(DebugLineVertex), .inputRate = vk::VertexInputRate::eVertex};
  }

  /**
   * @brief Describe the vertex attributes: the position at location 0 and the color at location 1.
   * @return The attribute descriptions.
   */
  static std::array<vk::VertexInputAttributeDescription, 2> getAttributeDescriptions() {
    return {{{.location = 0,
              .binding = 0,
              .format = vk::Format::eR32G32B32Sfloat,
              .offset = offsetof(DebugLineVertex, position)},
             {.location = 1,
              .binding = 0,
              .format = vk::Format::eR32G32B32Sfloat,
              .offset = offsetof(DebugLineVertex, color)}}};
  }
};

/**
 * @brief The forward-rendering graphics pipeline and the descriptor set layouts it expects.
 *
 * Shader interface: set 0 binding 0 is a per-frame uniform buffer (camera, lights; vertex and fragment
 * stages) and binding 1 the sun's shadow map (a comparison sampler, fragment stage); set 1 binding 0 is a
 * per-material texture array (fragment stage); vertex binding 0 is the mesh's Vertex data and vertex
 * binding 1 is the per-draw InstanceData. There are no push constants.
 *
 * Besides the forward pipeline there is a depth-only pipeline (vertex shader only) for rendering the
 * shadow map, a translucent variant of the forward pipeline, and a line pipeline for debug lines; they use
 * the same layout, and all but the line pipeline the same vertex input. If the GPU can draw triangles as lines there
 * are also two wireframe pipelines for the debug view.
 */
class Pipeline {
public:
  /**
   * @brief Create the descriptor set layouts, pipeline layout and graphics pipeline.
   * @param device The device to create them on.
   * @param swapchain Supplies the color/depth attachment formats the pipeline renders to.
   * @param rayTracingShaders Whether to load scene_rt.spv, the scene's shader with ray queries, instead of scene.spv (the device must have ray tracing).
   * @param shaderDirectory Where the compiled SPIR-V shaders are: scene.spv (vertMain / fragMain / fragMainTranslucent / fragMainFade), shadow.spv
   * (shadowVertMain), lines.spv (lineVertMain / lineFragMain), cloud.spv (cloudVertMain / cloudFragMain), sky.spv (skyVertMain / skyFragMain) and, if the
   * device supports wireframes, wireframe.spv (wireVertMain / wireFragMain).
   */
  Pipeline(Device const &device, Swapchain const &swapchain, std::filesystem::path const &shaderDirectory, bool rayTracingShaders = false);

  /**
   * @brief Make the pipelines again (after the sample count or the swap chain's formats changed, or to use the other variant of the scene's shader). The
   * descriptor set layouts stay as they are, so what was made from them is still good; the device must be idle.
   * @param device The device.
   * @param swapchain Supplies the attachment formats.
   * @param shaderDirectory Where the compiled SPIR-V shaders are.
   * @param rayTracingShaders Whether to load the variants of the scene's shader that trace rays (scene_rt.spv; the device must have ray tracing).
   */
  void recreate(Device const &device, Swapchain const &swapchain, std::filesystem::path const &shaderDirectory, bool rayTracingShaders);

  /**
   * @brief Get the graphics pipeline.
   * @param lamps Whether the pipeline is the one that takes the light of the lamps into account (LAMPS_ENABLED in scene.slang): the other is cheaper, since the code
   * of the lamps costs the shader registers even where there are none; use it in the frames that have lamps.
   * @return The pipeline.
   */
  vk::raii::Pipeline const &getPipeline(bool lamps = false) const { return lamps ? graphicsPipelineLamps : graphicsPipeline; }

  /**
   * @brief Get the pipeline for see-through surfaces (water, glass): like the forward pipeline, but the
   * fragment's alpha blends it with what is behind it, and it doesn't write depth (so it never hides anything
   * drawn after it). Draw it after everything opaque.
   * @param lamps Whether the pipeline is the one that shows the lamps' shine on water and ice (LAMPS_ENABLED in scene.slang), for the frames that have lamps.
   * @return The pipeline.
   */
  vk::raii::Pipeline const &getTranslucentPipeline(bool lamps = false) const { return lamps ? translucentPipelineLamps : translucentPipeline; }

  /**
   * @brief Get the pipeline for the chunks that dissolve into the far terrain at the edge of the loaded world: like the forward
   * pipeline, but the fragment shader (fragMainFade) makes its alpha the share of a pixel's samples that the fragment covers, and
   * the pipeline uses that as its coverage (alpha to coverage), so that what it doesn't cover shows what was drawn before.
   * @param lamps Whether it takes the light of the lamps into account (see getPipeline()).
   * @return The pipeline.
   */
  vk::raii::Pipeline const &getFadePipeline(bool lamps = false) const { return lamps ? fadePipelineLamps : fadePipeline; }

  /**
   * @brief Get the pipeline that draws debug lines (a list of DebugLineVertex pairs, one pixel wide, unlit).
   * Whether they are hidden by what is in front of them is a dynamic state: set it with setDepthTestEnable().
   * @return The pipeline.
   */
  vk::raii::Pipeline const &getLinePipeline() const { return linePipeline; }

  /**
   * @brief Get the pipeline that draws the clouds: big translucent sheets whose vertices are (x, y, sheet) with x and y
   * from -1 to 1 (see cloud.slang). Depth is tested but not written, and both faces are drawn. Draw it after
   * everything else in the scene.
   * @return The pipeline.
   */
  vk::raii::Pipeline const &getCloudPipeline() const { return cloudPipeline; }

  /**
   * @brief Get the pipeline that draws the sky: a single triangle that covers the whole picture, drawn with
   * draw(3, 1, 0, 0) and no vertex buffer (see sky.slang). Nothing is blended or depth tested; draw it first, before
   * anything else in the scene.
   * @return The pipeline.
   */
  vk::raii::Pipeline const &getSkyPipeline() const { return skyPipeline; }

  /**
   * @brief Get the pipeline that draws the rain and the snow: a little quad for each drop or flake, made by the shader from the vertex and
   * instance numbers, with no vertex buffer (see precip.slang). Blended, depth tested but not written, both faces drawn.
   * @return The pipeline.
   */
  vk::raii::Pipeline const &getPrecipitationPipeline() const { return precipitationPipeline; }

  /**
   * @brief Get the pipeline that draws the glow of the lamps: a quad for each lamp, made by the shader from the vertex and instance numbers (see glow.slang). Added to what is
   * there, depth tested but not written, both faces drawn.
   * @return The pipeline.
   */
  vk::raii::Pipeline const &getGlowPipeline() const { return glowPipeline; }

  /**
   * @brief Get the pipeline that draws the smoke, the steam and the sparks of the machines: a quad for each particle, made by the shader from the vertex and instance
   * numbers (see particles.slang). Blended as premultiplied color (so that a spark, whose alpha is 0, adds), depth tested but not written, both faces drawn.
   * @return The pipeline.
   */
  vk::raii::Pipeline const &getParticlePipeline() const { return particlePipeline; }

  /**
   * @brief Check whether the wireframe pipelines exist (the GPU can draw triangles as lines).
   * @return True if getWireframeOverlayPipeline() and getWireframeOnlyPipeline() can be used.
   */
  bool hasWireframe() const { return wireframeAvailable; }

  /**
   * @brief Get the pipeline that draws meshes as lines, in a color per mesh, to go over the scene drawn as usual: only
   * the lines of triangles that face the camera and are not hidden behind something are seen, since the lines are depth
   * tested against the scene (and nudged toward the camera so they do not lose to the surfaces they outline).
   * @return The pipeline.
   */
  vk::raii::Pipeline const &getWireframeOverlayPipeline() const { return wireframeOverlayPipeline; }

  /**
   * @brief Get the pipeline that draws meshes as lines, in a color per mesh, on its own: every triangle is drawn, both
   * the faces that look at the camera and the ones that look away, and nothing hides anything, so it shows exactly what
   * the GPU is given to draw.
   * @return The pipeline.
   */
  vk::raii::Pipeline const &getWireframeOnlyPipeline() const { return wireframeOnlyPipeline; }

  /**
   * @brief Get the pipeline that draws meshes into the depth buffer only, with the camera (position-only vertex shader, no
   * fragment shader, nothing written to the color image). The wireframe-only view draws the chunks with it first, because
   * its own lines write no depth and occlusion culling works from the depth of what was drawn.
   * @return The pipeline.
   */
  vk::raii::Pipeline const &getWireframeDepthPipeline() const { return wireframeDepthPipeline; }

  /**
   * @brief Get the depth-only pipeline that renders the scene into a shadow map (see ShadowMap). Which faces it
   * skips (none, the front ones or the back ones) is a dynamic state, set with the command buffer's setCullMode() while
   * recording.
   * @return The pipeline.
   */
  vk::raii::Pipeline const &getShadowPipeline() const { return shadowPipeline; }

  /**
   * @brief Get the pipeline layout (both descriptor set layouts).
   * @return The pipeline layout.
   */
  vk::raii::PipelineLayout const &getPipelineLayout() const { return pipelineLayout; }

  /**
   * @brief Get the layout of set 0, the per-frame global uniforms.
   * @return The descriptor set layout.
   */
  vk::raii::DescriptorSetLayout const &getGlobalSetLayout() const { return globalSetLayout; }

  /**
   * @brief Get the layout of set 1, the per-material texture.
   * @return The descriptor set layout.
   */
  vk::raii::DescriptorSetLayout const &getMaterialSetLayout() const { return materialSetLayout; }

private:
  vk::raii::DescriptorSetLayout globalSetLayout = nullptr;
  vk::raii::DescriptorSetLayout materialSetLayout = nullptr;
  vk::raii::PipelineLayout pipelineLayout = nullptr;
  vk::raii::Pipeline graphicsPipeline = nullptr;
  vk::raii::Pipeline graphicsPipelineLamps = nullptr; // the same, with the lamps' code in
  vk::raii::Pipeline fadePipeline = nullptr;
  vk::raii::Pipeline fadePipelineLamps = nullptr;
  vk::raii::Pipeline translucentPipeline = nullptr;
  vk::raii::Pipeline translucentPipelineLamps = nullptr; // the same, with the lamps' code in
  vk::raii::Pipeline linePipeline = nullptr;
  vk::raii::Pipeline cloudPipeline = nullptr;
  vk::raii::Pipeline skyPipeline = nullptr;
  vk::raii::Pipeline precipitationPipeline = nullptr;
  vk::raii::Pipeline glowPipeline = nullptr;
  vk::raii::Pipeline particlePipeline = nullptr;
  vk::raii::Pipeline shadowPipeline = nullptr;
  vk::raii::Pipeline wireframeOverlayPipeline = nullptr;
  vk::raii::Pipeline wireframeOnlyPipeline = nullptr;
  vk::raii::Pipeline wireframeDepthPipeline = nullptr;
  bool wireframeAvailable = false;

  void createDescriptorSetLayouts(Device const &device);
  void createGraphicsPipeline(Device const &device, Swapchain const &swapchain,
                              std::filesystem::path const &shaderDirectory, bool rayTracingShaders);
};
