#include "Shaders/ShaderBinary.hpp"

#include <cstring>
#include <format>

#include "Serialization/Binary.hpp"

namespace shaders {

namespace {

constexpr std::uint32_t spirvMagic = 0x07230203;

/** The words of SPIR-V are in the order of the machine that made them and the magic number says which: this engine runs on little-endian ones. */
std::expected<void, std::string> checkSpirv(std::vector<std::uint8_t> const &spirv) {
  if (spirv.size() < 20 || spirv.size() % 4 != 0) {
    return std::unexpected(std::format("a SPIR-V module is a whole number of words and has a 5-word header, this has {} bytes", spirv.size()));
  }
  std::uint32_t magic = 0;
  std::memcpy(&magic, spirv.data(), sizeof magic);
  if (magic != spirvMagic) {
    return std::unexpected(std::format("not SPIR-V: the first word is {:#010x}", magic));
  }
  return {};
}

} // namespace

ShaderEntry const *ShaderBinary::find(std::string_view name) const noexcept {
  for (ShaderEntry const &entry : entries) {
    if (entry.name == name) {
      return &entry;
    }
  }
  return nullptr;
}

assets::Decoder<ShaderBinary> shaderDecoder() {
  return [](std::span<std::byte const> cooked, std::string_view path) -> std::expected<ShaderBinary, std::string> {
    ShaderBinary binary;
    std::span<std::uint8_t const> const bytes{reinterpret_cast<std::uint8_t const *>(cooked.data()), cooked.size()};
    std::expected<serialization::ReadReport, serialization::Issue> const loaded =
        serialization::loadBinary(bytes, binary, serialization::BinaryLimits::trusted());
    if (!loaded) {
      return std::unexpected(serialization::formatBinary(loaded.error(), path));
    }
    if (std::expected<void, std::string> const valid = checkSpirv(binary.spirv); !valid) {
      return std::unexpected(std::format("{}: {}", path, valid.error()));
    }
    return binary;
  };
}

std::expected<vk::raii::ShaderModule, std::string> createShaderModule(vk::raii::Device &device, ShaderBinary const &binary) {
  if (std::expected<void, std::string> const valid = checkSpirv(binary.spirv); !valid) {
    return std::unexpected(valid.error());
  }
  try {
    return vk::raii::ShaderModule(device, vk::ShaderModuleCreateInfo{
                                              .codeSize = binary.spirv.size(),
                                              .pCode = reinterpret_cast<std::uint32_t const *>(binary.spirv.data()),
                                          });
  } catch (vk::SystemError const &error) {
    return std::unexpected(std::format("cannot make the shader module: {}", error.what()));
  }
}

} // namespace shaders
