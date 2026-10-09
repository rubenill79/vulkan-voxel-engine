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
   * @param numbers A second texture, with the same layers, of numbers about the first one's surfaces (binding 1: the world's tiles have a normal, roughness and
   * metalness each; see makeBlockMaterials()); the first texture is bound there too when there is none.
   */
  Material(Device const &device, vk::raii::DescriptorPool const &pool, vk::raii::DescriptorSetLayout const &layout,
           std::shared_ptr<Texture const> texture, std::shared_ptr<Texture const> numbers = nullptr);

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

  /**
   * @brief Change the anisotropic filtering of the material's textures (see Texture::setAnisotropy()); the descriptor set is written again, so the GPU must not be
   * using it.
   * @param device The device.
   * @param level 1 for none, up to the GPU's limit.
   */
  void setAnisotropy(Device const &device, float level);

private:
  std::shared_ptr<Texture const> texture;
  std::shared_ptr<Texture const> numbers;
  vk::raii::DescriptorSet descriptorSet = nullptr;

  void writeDescriptors(Device const &device);
};
