#include "Engine/Material.hpp"

#include <utility>

Material::Material(Device const &device, vk::raii::DescriptorPool const &pool,
                   vk::raii::DescriptorSetLayout const &layout, std::shared_ptr<Texture const> texture)
    : texture(std::move(texture)) {
  vk::DescriptorSetAllocateInfo allocInfo{
      .descriptorPool = *pool, .descriptorSetCount = 1, .pSetLayouts = &*layout};
  auto descriptorSets = device.getDevice().allocateDescriptorSets(allocInfo);
  descriptorSet = std::move(descriptorSets.front());

  vk::DescriptorImageInfo imageInfo{.sampler = this->texture->getSampler(),
                                    .imageView = this->texture->getImageView(),
                                    .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal};
  vk::WriteDescriptorSet descriptorWrite{.dstSet = *descriptorSet,
                                         .dstBinding = 0,
                                         .dstArrayElement = 0,
                                         .descriptorCount = 1,
                                         .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                                         .pImageInfo = &imageInfo};
  device.getDevice().updateDescriptorSets(descriptorWrite, {});
}
