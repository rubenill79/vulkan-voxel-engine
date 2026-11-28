// The parts of the pipeline library that need no GPU: what makes two descriptions the same pipeline, and whether a cache file belongs
// to this driver. The library itself is tested on a GPU (Tests/RenderGpu/PipelineTests.cpp).

#include <array>
#include <cstdint>
#include <functional>
#include <set>
#include <vector>

#include <doctest/doctest.h>

#include "RHI/Pipelines.hpp"

using namespace rhi;

namespace {

GraphicsPipelineDesc base() {
  GraphicsPipelineDesc desc;
  desc.shader = "shaders/scene.slang";
  desc.colorFormat = vk::Format::eR16G16B16A16Sfloat;
  desc.depthFormat = vk::Format::eD32Sfloat;
  return desc;
}

} // namespace

TEST_CASE("every_field_of_a_description_changes_its_key") {
  std::vector<std::function<void(GraphicsPipelineDesc &)>> const changes{
      [](GraphicsPipelineDesc &d) { d.shader = "shaders/other.slang"; },
      [](GraphicsPipelineDesc &d) { d.vertexEntry = "vertexOther"; },
      [](GraphicsPipelineDesc &d) { d.fragmentEntry = "fragmentOther"; },
      [](GraphicsPipelineDesc &d) { d.colorFormat = vk::Format::eR8G8B8A8Unorm; },
      [](GraphicsPipelineDesc &d) { d.depthFormat = vk::Format::eUndefined; },
      [](GraphicsPipelineDesc &d) { d.depthCompare = vk::CompareOp::eLess; },
      [](GraphicsPipelineDesc &d) { d.depthWrite = false; },
      [](GraphicsPipelineDesc &d) { d.cull = vk::CullModeFlagBits::eBack; },
      [](GraphicsPipelineDesc &d) { d.frontFace = vk::FrontFace::eClockwise; },
      [](GraphicsPipelineDesc &d) { d.topology = vk::PrimitiveTopology::eLineList; },
      [](GraphicsPipelineDesc &d) { d.alphaBlend = true; },
      [](GraphicsPipelineDesc &d) { d.additive = true; },
  };
  GraphicsPipelineDesc const original = base();
  std::set<std::uint64_t> seen{descriptionKey(original)};
  for (auto const &change : changes) {
    GraphicsPipelineDesc changed = original;
    change(changed);
    CHECK_FALSE(changed == original);
    CHECK(descriptionKey(changed) != descriptionKey(original));
    seen.insert(descriptionKey(changed));
  }
  // No two of the single changes collide either.
  CHECK(seen.size() == changes.size() + 1);
  CHECK(descriptionKey(base()) == descriptionKey(original));
}

TEST_CASE("the_text_fields_are_kept_apart_by_their_lengths") {
  // "ab" + "c" and "a" + "bc" are the same bytes in a row: only the length in front tells them apart.
  GraphicsPipelineDesc a = base();
  GraphicsPipelineDesc b = base();
  a.vertexEntry = "ab";
  a.fragmentEntry = "c";
  b.vertexEntry = "a";
  b.fragmentEntry = "bc";
  CHECK(descriptionKey(a) != descriptionKey(b));
}

TEST_CASE("a_new_version_of_the_shader_is_a_new_key_and_the_same_version_is_the_same_key") {
  GraphicsPipelineDesc const desc = base();
  CHECK(pipelineKey(desc, 1) == pipelineKey(desc, 1));
  CHECK(pipelineKey(desc, 1) != pipelineKey(desc, 2));
  CHECK(pipelineKey(desc, 1) != descriptionKey(desc));
  GraphicsPipelineDesc other = desc;
  other.alphaBlend = true;
  CHECK(pipelineKey(desc, 1) != pipelineKey(other, 1));
}

TEST_CASE("additive_blending_is_part_of_the_key_only_when_it_is_on_and_is_not_alpha_blending") {
  // ADR 021: a description that does not use it has the key it had before the field existed (the pinned key below is from before it).
  GraphicsPipelineDesc plain = base();
  GraphicsPipelineDesc off = base();
  off.additive = false;
  CHECK(descriptionKey(plain) == descriptionKey(off));
  CHECK(descriptionKey(plain) == 0xbd8c488aa8a8227aull);
  GraphicsPipelineDesc on = base();
  on.additive = true;
  CHECK(descriptionKey(on) != descriptionKey(plain));
  // Alpha blending and additive blending are two things, and both together is a third.
  GraphicsPipelineDesc alpha = base();
  alpha.alphaBlend = true;
  GraphicsPipelineDesc both = base();
  both.alphaBlend = true;
  both.additive = true;
  CHECK(descriptionKey(on) != descriptionKey(alpha));
  CHECK(descriptionKey(both) != descriptionKey(on));
  CHECK(descriptionKey(both) != descriptionKey(alpha));
  // On, the key is pinned too.
  CHECK(descriptionKey(on) == 0xf8c2946ea334fa21ull);
}

TEST_CASE("the_key_of_a_description_is_pinned") {
  // The same bits on every machine: this is the library's own output, a golden and not a proof (xxHash64, little-endian integers).
  CHECK(descriptionKey(base()) == 0xbd8c488aa8a8227aull);
}

namespace {

constexpr std::uint32_t vendor = 0x10DE;
constexpr std::uint32_t device = 0x2486;

std::array<std::uint8_t, VK_UUID_SIZE> uuid() {
  std::array<std::uint8_t, VK_UUID_SIZE> id{};
  for (std::size_t i = 0; i < id.size(); ++i) {
    id[i] = static_cast<std::uint8_t>(0xA0 + i);
  }
  return id;
}

/** A cache blob as the specification lays out its header (version one), followed by `payload` bytes. */
std::vector<std::uint8_t> blob(std::size_t payload = 8) {
  std::vector<std::uint8_t> bytes(16 + VK_UUID_SIZE + payload, 0x77);
  auto const put = [&](std::size_t at, std::uint32_t value) {
    for (std::size_t i = 0; i < 4; ++i) {
      bytes[at + i] = static_cast<std::uint8_t>(value >> (8 * i));
    }
  };
  put(0, 16 + VK_UUID_SIZE);
  put(4, 1);
  put(8, vendor);
  put(12, device);
  std::array<std::uint8_t, VK_UUID_SIZE> const id = uuid();
  for (std::size_t i = 0; i < id.size(); ++i) {
    bytes[16 + i] = id[i];
  }
  return bytes;
}

bool accepts(std::vector<std::uint8_t> const &bytes) { return pipelineCacheMatches(bytes, vendor, device, uuid()); }

} // namespace

TEST_CASE("a_cache_blob_made_by_this_device_and_driver_is_accepted_and_every_other_is_refused") {
  CHECK(accepts(blob()));
  CHECK(accepts(blob(0)));
  CHECK(accepts(blob(100000)));

  std::vector<std::uint8_t> wrongVendor = blob();
  wrongVendor[8] ^= 1;
  CHECK_FALSE(accepts(wrongVendor));

  std::vector<std::uint8_t> wrongDevice = blob();
  wrongDevice[12] ^= 1;
  CHECK_FALSE(accepts(wrongDevice));

  std::vector<std::uint8_t> wrongVersion = blob();
  wrongVersion[4] = 2;
  CHECK_FALSE(accepts(wrongVersion));

  // The length of the header, as the blob says it, cannot be less than the header the code reads.
  std::vector<std::uint8_t> shortHeader = blob();
  shortHeader[0] = 16 + VK_UUID_SIZE - 1;
  CHECK_FALSE(accepts(shortHeader));
  std::vector<std::uint8_t> longHeader = blob();
  longHeader[0] = 16 + VK_UUID_SIZE + 1;
  CHECK(accepts(longHeader));

  for (std::size_t i = 0; i < VK_UUID_SIZE; ++i) {
    std::vector<std::uint8_t> wrongUuid = blob();
    wrongUuid[16 + i] ^= 0x80;
    CHECK_MESSAGE(!accepts(wrongUuid), "byte " << i << " of the UUID");
  }
}

TEST_CASE("a_cache_blob_shorter_than_its_header_is_refused_at_every_length") {
  std::vector<std::uint8_t> const whole = blob(0);
  for (std::size_t length = 0; length < whole.size(); ++length) {
    std::vector<std::uint8_t> const cut(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(length));
    CHECK_MESSAGE(!accepts(cut), "length " << length);
  }
  CHECK(accepts(whole));
}
