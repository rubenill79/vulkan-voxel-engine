#include "Engine/Material.hpp"

#include <array>
#include <utility>

Material::Material(Device const &device, vk::raii::DescriptorPool const &pool, vk::raii::DescriptorSetLayout const &layout, std::shared_ptr<Texture const> texture,
                   std::shared_ptr<Texture const> numbers)
    : texture(std::move(texture)), numbers(numbers ? std::move(numbers) : this->texture) {
  vk::DescriptorSetAllocateInfo allocInfo{.descriptorPool = *pool, .descriptorSetCount = 1, .pSetLayouts = &*layout};
  auto descriptorSets = device.getDevice().allocateDescriptorSets(allocInfo);
  descriptorSet = std::move(descriptorSets.front());
  writeDescriptors(device);
}

void Material::setAnisotropy(Device const &device, float level) {
  texture->setAnisotropy(device, level);
  numbers->setAnisotropy(device, level);
  writeDescriptors(device);
}

void Material::writeDescriptors(Device const &device) {
  std::array<vk::DescriptorImageInfo, 2> imageInfos{
      vk::DescriptorImageInfo{.sampler = this->texture->getSampler(), .imageView = this->texture->getImageView(), .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal},
      vk::DescriptorImageInfo{.sampler = this->numbers->getSampler(), .imageView = this->numbers->getImageView(), .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal}};
  std::array<vk::WriteDescriptorSet, 2> writes;
  for (uint32_t binding = 0; binding < 2; ++binding) {
    writes[binding] = vk::WriteDescriptorSet{.dstSet = *descriptorSet,
                                             .dstBinding = binding,
                                             .dstArrayElement = 0,
                                             .descriptorCount = 1,
                                             .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                                             .pImageInfo = &imageInfos[binding]};
  }
  device.getDevice().updateDescriptorSets(writes, {});
}
