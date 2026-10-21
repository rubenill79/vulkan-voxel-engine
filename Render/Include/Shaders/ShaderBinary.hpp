#pragma once

#include <cstdint>
#include <expected>
#include <string>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

#include "Assets/AssetResources.hpp"
#include "Serialization/Type.hpp"

/**
 * @file
 * The cooked form of a shader (Docs/adr/009-graphics-foundation.md, section F): the SPIR-V of every entry point of a `.slang` file
 * in one module, and the names and stages of the entry points. It is a described type written with the binary format, so the
 * importer, the cooked cache and the decoder all use the engine's own serialization.
 *
 * The resource is the SPIR-V and nothing on the GPU: a `vk::ShaderModule` is needed only while a pipeline is created, so a
 * pipeline's owner makes one from the `ShaderBinary`, creates the pipeline and drops the module, and makes the pipeline again when
 * the resource's `version()` goes up.
 */
namespace shaders {

struct ShaderEntry {
  std::string name;
  /** A `vk::ShaderStageFlagBits` value. */
  std::uint32_t stage = 0;
};
ENGINE_TYPE(ShaderEntry, "render.ShaderEntry", 1, ENGINE_FIELD(name), ENGINE_FIELD(stage))

struct ShaderBinary {
  /** The module's words, as bytes (a blob). */
  std::vector<std::uint8_t> spirv;
  std::vector<ShaderEntry> entries;

  /** @brief The entry point of that name, or null. */
  ShaderEntry const *find(std::string_view name) const noexcept;
};
ENGINE_TYPE(ShaderBinary, "render.ShaderBinary", 1, ENGINE_FIELD(spirv), ENGINE_FIELD(entries))

/** @brief The decoder that goes with `SlangImporter`: the binary format into a `ShaderBinary`, checking that the bytes are SPIR-V. */
assets::Decoder<ShaderBinary> shaderDecoder();

/** @brief A module made from the SPIR-V, to create a pipeline with and then drop. */
std::expected<vk::raii::ShaderModule, std::string> createShaderModule(vk::raii::Device &device, ShaderBinary const &binary);

} // namespace shaders
