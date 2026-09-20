#pragma once

#include <memory>

#include <vulkan/vulkan_raii.hpp>

#include "Engine/Device.hpp"
#include "Engine/Texture.hpp"

/**
 * @brief A texture bound to a descriptor set, shared by every draw that uses it.
 *
 * Create through Renderer::createMaterial(): the descriptor set is allocated from the renderer's
 * pool, so a Material must not outlive the Renderer that created it.
 */
class Material {
public:
  /**
   * @brief Allocate a descriptor set from the pool and point it at the texture.
   * @param device The device the descriptor set is created on.
   * @param pool The pool to allocate the descriptor set from.
   * @param layout The material descriptor set layout (a single combined image sampler at binding 0).
   * @param texture The texture to sample.
   */
  Material(Device const &device, vk::raii::DescriptorPool const &pool, vk::raii::DescriptorSetLayout const &layout,
           std::shared_ptr<Texture const> texture);

  /**
   * @brief Get the descriptor set to bind while drawing with this material.
   * @return The descriptor set handle.
   */
  vk::DescriptorSet getDescriptorSet() const { return *descriptorSet; }

  /**
   * @brief Get the material's texture.
   * @return The texture.
   */
  std::shared_ptr<Texture const> const &getTexture() const { return texture; }

private:
  std::shared_ptr<Texture const> texture;
  vk::raii::DescriptorSet descriptorSet = nullptr;
};
