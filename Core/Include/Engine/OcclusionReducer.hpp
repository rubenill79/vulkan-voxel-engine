#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>
#include <glm/glm.hpp>
#include <vulkan/vulkan_raii.hpp>

#include "Engine/Buffer.hpp"
#include "Engine/Device.hpp"

/**
 * @brief Makes the picture OcclusionBuffer holds: after a frame's depth is drawn, a compute pass shrinks the depth
 * image to a few thousand values and writes them to a buffer the CPU can read, a frame slot at a time.
 *
 * There is one for the camera (its depth image is the single-sample one the scene pass resolves its multisampled depth
 * into) and one for the sun (its depth image is the shadow map). Each frame slot has its own buffer, so the CPU reads a
 * slot's result once that slot's fence has been waited on (at the start of its next use), while the GPU is busy with the
 * other slot.
 */
class OcclusionReducer {
public:
  /**
   * @brief Create the compute pipeline and the per-frame buffers, if the GPU can do what is needed.
   * @param device The device to create them on.
   * @param shaderDirectory Where the compiled SPIR-V shaders are: occlusion.spv (depthReduceMain).
   * @param framesInFlight How many frame slots the renderer has.
   * @param outputWidth How many values the picture has across.
   * @param outputHeight How many values it has down.
   * @param rawDepth True to write the depths as they are (an orthographic view's, like the shadow map), false to turn
   * them into distances along the view direction (a perspective view's).
   * @param needsResolve True if the depth image comes from resolving a multisampled attachment, which the GPU has to be
   * able to do.
   */
  OcclusionReducer(Device const &device, std::filesystem::path const &shaderDirectory, uint32_t framesInFlight,
                   uint32_t outputWidth, uint32_t outputHeight, bool rawDepth, bool needsResolve);

  /**
   * @brief Check whether the pass can be used.
   * @return True if it can.
   */
  bool isSupported() const { return supported; }

  /**
   * @brief Get how the scene pass has to resolve its depth attachment for this pass to work (the farthest of a pixel's
   * samples if the GPU can, else the first).
   * @return The resolve mode; only meaningful if isSupported().
   */
  vk::ResolveModeFlagBits getResolveMode() const { return resolveMode; }

  /**
   * @brief Record the pass, after the depth image was drawn. The image must already be in the
   * DepthStencilReadOnlyOptimal layout, with its writes made visible to compute shaders.
   * @param commandBuffer The frame's command buffer.
   * @param frame The frame slot.
   * @param depthView A view of the depth image.
   * @param extent Its size, in pixels.
   * @param viewProjection The projection times the view matrix the frame was drawn with.
   * @param projection The projection matrix alone (to turn depths back into distances; not used for raw depths).
   */
  void record(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, vk::ImageView depthView,
              vk::Extent2D extent, glm::mat4 const &viewProjection, glm::mat4 const &projection);

  /**
   * @brief Get what the pass wrote for a frame slot the last time it was recorded. Only call it once that frame has
   * finished (its fence was waited on).
   * @param frame The frame slot.
   * @param distances Filled with the OcclusionBuffer's distances, if there is a result.
   * @param viewProjection Set to the matrix that frame was drawn with.
   * @return False if the slot has nothing new since the last call.
   */
  bool read(uint32_t frame, std::vector<float> &distances, glm::mat4 &viewProjection);

private:
  struct Slot {
    Buffer buffer; // host visible: the pass writes it, the CPU reads it
    vk::raii::DescriptorSet set = nullptr;
    glm::mat4 viewProjection{1.0f};
    bool pending = false; // recorded, and not read yet
  };

  Device const &device;
  uint32_t outputWidth;
  uint32_t outputHeight;
  bool rawDepth;
  bool supported = false;
  vk::ResolveModeFlagBits resolveMode = vk::ResolveModeFlagBits::eNone;
  vk::raii::DescriptorSetLayout setLayout = nullptr;
  vk::raii::PipelineLayout pipelineLayout = nullptr;
  vk::raii::Pipeline pipeline = nullptr;
  vk::raii::DescriptorPool descriptorPool = nullptr; // declared before the sets, which are freed back to it
  std::vector<Slot> slots;
};
