// The bindless set on a real GPU (Docs/adr/010-drawing-a-scene.md, section A): a fragment shader that samples `textures[i]` with
// `samplers[j]`, both numbers from the push constants, drawn to an offscreen image and read back; slots that are rewritten while a
// frame may read them, released and given out again; thousands of textures made and dropped over a thousand frames. No window.
// Every test ends by asking the validation layer's channel whether it said anything.

#include <algorithm>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "BindlessRig.hpp"

using namespace rhi;
using namespace gpurig;

TEST_CASE("a_texture_written_to_a_slot_is_sampled_through_the_table_with_the_sampler_asked_for") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  Image const texture = makeTexture(*world.device, 2, 2, bytesOf({red, green, blue, white}));
  std::optional<Slot> const slot = rig->set->acquire();
  REQUIRE(slot.has_value());
  CHECK(slot->index >= BindlessSet::reservedSlots);
  REQUIRE(rig->set->write(*slot, texture.view()));

  // Nearest: each quarter of the target is one texel.
  std::vector<std::uint8_t> pixels = rig->draw({slot->index, nearestClamp});
  CHECK(near(at(pixels, side, 1, 1), red));
  CHECK(near(at(pixels, side, 6, 1), green));
  CHECK(near(at(pixels, side, 1, 6), blue));
  CHECK(near(at(pixels, side, 6, 6), white));

  // Linear at (3, 3): 0.375 of the way from the first texel to the second in both directions, so a blend that no texel has.
  pixels = rig->draw({slot->index, linearClamp});
  CHECK(near(at(pixels, side, 3, 3), {135, 96, 96, 255}, 3));
  CHECK(near(at(pixels, side, 0, 0), red, 1));
  CHECK(near(at(pixels, side, 7, 7), white, 1));

  // The anisotropy of the linear samplers changes in place: the table is rewritten and nothing that names a sampler is touched.
  rig->set->setAnisotropy(16.0f);
  float const expected = world.device->caps().samplerAnisotropy ? std::min(16.0f, world.device->caps().maxSamplerAnisotropy) : 1.0f;
  CHECK(rig->set->anisotropy() == expected);
  pixels = rig->draw({slot->index, linearClamp});
  CHECK(near(at(pixels, side, 3, 3), {135, 96, 96, 255}, 3));
  pixels = rig->draw({slot->index, nearestClamp});
  CHECK(near(at(pixels, side, 1, 1), red));
  // A value outside what the GPU has is brought into it, below as well as above (this GPU's own maximum may be 16, so ask for more).
  rig->set->setAnisotropy(1000.0f);
  CHECK(rig->set->anisotropy() == (world.device->caps().samplerAnisotropy ? world.device->caps().maxSamplerAnisotropy : 1.0f));
  rig->set->setAnisotropy(0.25f);
  CHECK(rig->set->anisotropy() == 1.0f);
  pixels = rig->draw({slot->index, linearClamp});
  CHECK(near(at(pixels, side, 3, 3), {135, 96, 96, 255}, 3));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_new_slot_shows_the_loading_grey_and_a_released_one_the_missing_checker") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  // The reserved slots are the two images themselves.
  std::vector<std::uint8_t> pixels = rig->draw({BindlessSet::missingTexture, nearestClamp});
  CHECK(near(at(pixels, side, 1, 1), magenta));
  CHECK(near(at(pixels, side, 6, 1), black));
  CHECK(near(at(pixels, side, 1, 6), black));
  CHECK(near(at(pixels, side, 6, 6), magenta));
  pixels = rig->draw({BindlessSet::loadingTexture, nearestClamp});
  CHECK(near(at(pixels, side, 1, 1), grey));
  CHECK(near(at(pixels, side, 6, 6), grey));

  // A slot that has just been taken shows the grey, one with a texture the texture, and one released the checker again.
  Image const texture = makeTexture(*world.device, 1, 1, bytesOf({blue}));
  std::optional<Slot> const slot = rig->set->acquire();
  REQUIRE(slot.has_value());
  pixels = rig->draw({slot->index, nearestClamp});
  CHECK(near(at(pixels, side, 4, 4), grey));
  REQUIRE(rig->set->write(*slot, texture.view()));
  pixels = rig->draw({slot->index, nearestClamp});
  CHECK(near(at(pixels, side, 4, 4), blue));
  REQUIRE(rig->set->release(*slot));
  pixels = rig->draw({slot->index, nearestClamp});
  CHECK(near(at(pixels, side, 1, 1), magenta));
  CHECK(near(at(pixels, side, 6, 1), black));

  // A slot that is not live is refused by every call, and the reserved ones cannot be released or written.
  CHECK_FALSE(rig->set->write(*slot, texture.view()));
  CHECK_FALSE(rig->set->release(*slot));
  CHECK_FALSE(rig->set->release(Slot{BindlessSet::missingTexture, 0}));
  CHECK_FALSE(rig->set->write(Slot{BindlessSet::loadingTexture, 0}, texture.view()));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_released_slot_is_given_out_again_only_after_the_frame_that_may_read_it_has_completed") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  Frame frame = rig->loop.begin();
  std::optional<Slot> const first = rig->set->acquire();
  REQUIRE(first.has_value());
  REQUIRE(rig->set->release(*first));
  CHECK(rig->set->counts().releasing == 1);
  // Nothing has collected the retired index yet: the next slot is another one.
  std::optional<Slot> const second = rig->set->acquire();
  REQUIRE(second.has_value());
  CHECK(second->index != first->index);
  REQUIRE(rig->set->release(*second));
  rig->loop.submit(frame);
  rig->loop.waitIdle();

  CHECK(rig->set->counts().releasing == 0);
  // Both indices are back, the last one released first.
  std::optional<Slot> const third = rig->set->acquire();
  REQUIRE(third.has_value());
  CHECK(third->index == second->index);
  CHECK(third->generation != second->generation);
  CHECK_FALSE(rig->set->isLive(*first));
  CHECK_FALSE(rig->set->isLive(*second));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_slot_rewritten_while_a_frame_that_reads_it_is_pending_is_clean_and_the_next_frame_sees_the_new_image") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  auto second = OffscreenTarget::create(*world.device, {side, side});
  REQUIRE_MESSAGE(second.has_value(), second.error());
  Image const oldImage = makeTexture(*world.device, 1, 1, bytesOf({red}));
  Image const newImage = makeTexture(*world.device, 1, 1, bytesOf({green}));
  std::optional<Slot> const slot = rig->set->acquire();
  REQUIRE(slot.has_value());
  REQUIRE(rig->set->write(*slot, oldImage.view()));

  // The first frame reads the slot and is not waited for; the slot is rewritten (the same index, another image) and a second frame
  // reads it again. The first frame may have finished or not: it shows either image, never anything else, and the layer is silent.
  Frame first = rig->loop.begin();
  rig->record(first, *rig->target, {slot->index, nearestClamp});
  rig->loop.submit(first);
  REQUIRE(rig->set->write(*slot, newImage.view()));
  Frame next = rig->loop.begin();
  rig->record(next, *second, {slot->index, nearestClamp});
  rig->loop.submit(next);
  rig->loop.waitIdle();

  Pixel const seen = at(rig->target->pixels(), side, 4, 4);
  CHECK((near(seen, red) || near(seen, green)));
  CHECK(near(at(second->pixels(), side, 4, 4), green));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("ten_thousand_textures_made_and_dropped_over_a_thousand_frames_keep_the_slot_count_flat") {
  GPU_WORLD(world);
  std::string skip;
  // A table of 128 slots, so that the 10,000 textures cannot all have one unless slots come back.
  auto rig = makeRig(world, skip, 128);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  struct Held {
    Slot slot;
    Image image;
  };
  constexpr int frames = 1000;
  constexpr int perFrame = 10;
  constexpr int lifetime = 3;
  std::deque<std::vector<Held>> alive;
  std::uint32_t mostLive = 0;
  int made = 0;
  for (int i = 0; i < frames; ++i) {
    Frame frame = rig->loop.begin();
    std::vector<Held> batch;
    for (int t = 0; t < perFrame; ++t) {
      auto image = Image::create(*world.device, ImageInfo{.extent = {4, 4}, .format = vk::Format::eR8G8B8A8Unorm, .usage = vk::ImageUsageFlagBits::eSampled});
      REQUIRE_MESSAGE(image.has_value(), image.error());
      std::optional<Slot> const slot = rig->set->acquire();
      REQUIRE_MESSAGE(slot.has_value(), "no slot at texture " << made);
      REQUIRE(rig->set->write(*slot, image->view()));
      batch.push_back(Held{*slot, std::move(*image)});
      ++made;
    }
    alive.push_back(std::move(batch));
    mostLive = std::max(mostLive, rig->set->counts().live);
    if (alive.size() > lifetime) {
      // The slot goes first, then the image: the image retires itself when it is destroyed, after the last command that reads it.
      for (Held &held : alive.front()) {
        REQUIRE(rig->set->release(held.slot));
      }
      alive.pop_front();
    }
    rig->loop.submit(frame);
  }
  rig->loop.waitIdle();
  CHECK(made == frames * perFrame);
  // Reserved two, plus at most (lifetime + 1) batches of ten.
  CHECK(mostLive <= BindlessSet::reservedSlots + (lifetime + 1) * perFrame);
  for (std::vector<Held> &batch : alive) {
    for (Held &held : batch) {
      REQUIRE(rig->set->release(held.slot));
    }
  }
  alive.clear();
  rig->loop.waitIdle();
  SlotTable::Counts const counts = rig->set->counts();
  CHECK(counts.live == BindlessSet::reservedSlots);
  CHECK(counts.releasing == 0);
  CHECK(counts.available == rig->set->textureCapacity() - BindlessSet::reservedSlots);
  CHECK(world.device->retirer().counters().pending == 0);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}
