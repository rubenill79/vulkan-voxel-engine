// Cooked textures on a real GPU (Docs/adr/010-drawing-a-scene.md, section C): a picture from the asset database becomes an image in a
// bindless slot, an edit to the file changes the picture and keeps the slot, a broken edit keeps the last good picture, and a texture
// released while its upload is pending leaves its slot to the next owner. The pictures are drawn by the bindless rig and read back.
// Every test ends by asking the validation layer's channel whether it said anything.

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "Assets/AssetDatabase.hpp"
#include "Assets/AssetResources.hpp"
#include "BindlessRig.hpp"
#include "Support/AssetFixtures.hpp"
#include "Support/ImageBuilders.hpp"
#include "Textures/GpuTextures.hpp"
#include "Textures/TextureImporter.hpp"

using namespace rhi;
using namespace gpurig;
using namespace textures;

namespace {

/** The pictures of a test: files in memory, the texture importers, and the resources decoded from what they cook. */
struct PictureWorld {
  PictureWorld() {
    database = std::make_unique<assets::AssetDatabase>(setup.config());
    REQUIRE(database->addImporter(std::make_unique<TextureImporter>()));
    REQUIRE(database->addImporter(std::make_unique<TextureArrayImporter>()));
  }

  void start() {
    setup.files.files.rescan();
    database->scan();
    pictures = std::make_unique<assets::AssetResources<TextureBinary>>(*database, setup.bus, textureDecoder());
  }

  void put(std::string const &path, std::vector<std::uint8_t> const &bytes) {
    setup.files.source->set(path, std::as_bytes(std::span(bytes.data(), bytes.size())));
  }

  /** The 2 x 2 picture of four pixels, kept exactly as written (no sRGB, no mips, the sidecar says so). */
  void putPicture(std::string const &path, std::initializer_list<Pixel> pixels) {
    put(path, support::png(2, 2, bytesOf(pixels)));
    setup.files.set(path + ".meta", R"({"srgb": false, "mips": false})");
  }

  void frame() {
    database->apply(setup.files.files.rescan());
    database->waitIdle();
    database->update();
    setup.bus.dispatch();
  }

  support::Setup setup;
  std::unique_ptr<assets::AssetDatabase> database;
  std::unique_ptr<assets::AssetResources<TextureBinary>> pictures;
};

/** The upload path wired to the rig's frame: before a draw the textures start their uploads and the copies are recorded, after it what completed is collected. */
struct Wiring {
  Wiring(gpu::World &world, Rig &rig, PictureWorld &pictures, std::uint64_t stageBudget = 1 << 20, std::uint64_t stagingBytes = 4 << 20)
      : stageBudget(stageBudget) {
    auto made = Uploader::create(*world.device, {.stagingBytes = stagingBytes, .budgetBytes = 1 << 20});
    REQUIRE_MESSAGE(made.has_value(), made.error());
    uploader = std::move(*made);
    textures = std::make_unique<GpuTextures>(*world.device, *rig.set, *uploader, *pictures.pictures);
    rig.onFrame = [this, &rig](Frame const &frame) {
      uploader->collect(rig.loop.completed());
      if (updateTextures) {
        textures->update(this->stageBudget);
      }
      uploader->record(frame);
    };
    rig.onIdle = [this, &rig] {
      if (collectAtIdle) {
        uploader->collect(rig.loop.completed());
      }
    };
  }

  std::uint64_t stageBudget;
  bool updateTextures = true;
  bool collectAtIdle = true;
  std::unique_ptr<Uploader> uploader;
  std::unique_ptr<GpuTextures> textures;
};

} // namespace

TEST_CASE("a_picture_is_grey_while_it_loads_then_its_own_and_an_edit_changes_it_in_the_same_slot_and_a_broken_edit_keeps_the_last_one") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  PictureWorld pictures;
  pictures.putPicture("textures/a.png", {red, green, blue, white});
  pictures.start();
  Wiring wiring(world, *rig, pictures);

  std::uint32_t const slot = wiring.textures->acquire("textures/a.png");
  CHECK(slot >= BindlessSet::reservedSlots);
  CHECK(wiring.textures->slotOf("textures/a.png") == slot);

  // The first draw carries the copy and still samples the descriptor as it was: the loading grey. The copy is collected after it.
  std::vector<std::uint8_t> pixels = rig->draw({slot, nearestClamp});
  CHECK(near(at(pixels, side, 4, 4), grey));
  CHECK(wiring.textures->stats().uploading == 0);
  pixels = rig->draw({slot, nearestClamp});
  CHECK(near(at(pixels, side, 1, 1), red));
  CHECK(near(at(pixels, side, 6, 1), green));
  CHECK(near(at(pixels, side, 1, 6), blue));
  CHECK(near(at(pixels, side, 6, 6), white));
  CHECK(wiring.textures->stats().uploaded == 1);
  CHECK(wiring.textures->stats().reloads == 0);

  // An edit: the file is imported again, the resource reloads in place, and the picture changes under the same slot.
  pictures.putPicture("textures/a.png", {white, blue, green, red});
  pictures.frame();
  pixels = rig->draw({slot, nearestClamp});
  CHECK(near(at(pixels, side, 1, 1), red));
  pixels = rig->draw({slot, nearestClamp});
  CHECK(near(at(pixels, side, 1, 1), white));
  CHECK(near(at(pixels, side, 6, 1), blue));
  CHECK(near(at(pixels, side, 1, 6), green));
  CHECK(near(at(pixels, side, 6, 6), red));
  CHECK(wiring.textures->slotOf("textures/a.png") == slot);
  CHECK(wiring.textures->stats().uploaded == 2);
  CHECK(wiring.textures->stats().reloads == 1);

  // A mistake: the last good picture stays and nothing new is uploaded.
  pictures.put("textures/a.png", std::vector<std::uint8_t>(40, 0x41));
  pictures.frame();
  rig->draw({slot, nearestClamp});
  pixels = rig->draw({slot, nearestClamp});
  CHECK(near(at(pixels, side, 1, 1), white));
  CHECK(near(at(pixels, side, 6, 6), red));
  CHECK(wiring.textures->stats().uploaded == 2);

  // The fix.
  pictures.putPicture("textures/a.png", {black, black, black, magenta});
  pictures.frame();
  rig->draw({slot, nearestClamp});
  pixels = rig->draw({slot, nearestClamp});
  CHECK(near(at(pixels, side, 1, 1), black));
  CHECK(near(at(pixels, side, 6, 6), magenta));
  CHECK(wiring.textures->stats().reloads == 2);

  // Letting go gives the slot back, and the stale index shows the missing checker (the black quarters tell it from the picture).
  wiring.textures->release("textures/a.png");
  CHECK(wiring.textures->slotOf("textures/a.png") == Slot::none);
  pixels = rig->draw({slot, nearestClamp});
  CHECK(near(at(pixels, side, 6, 1), black));
  CHECK(near(at(pixels, side, 1, 6), black));
  CHECK(near(at(pixels, side, 1, 1), magenta));
  CHECK(wiring.textures->stats().entries == 0);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_picture_that_does_not_exist_or_is_an_array_shows_the_missing_checker_and_the_rest_still_load") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  PictureWorld pictures;
  pictures.putPicture("textures/good.png", {blue, blue, blue, blue});
  pictures.putPicture("textures/t0.png", {red, red, red, red});
  pictures.putPicture("textures/t1.png", {green, green, green, green});
  pictures.setup.files.set("textures/tiles.texarray.json", R"({"tiles": ["textures/t0.png", "textures/t1.png"]})");
  pictures.start();
  Wiring wiring(world, *rig, pictures);

  std::uint32_t const missing = wiring.textures->acquire("textures/nothing.png");
  std::uint32_t const array = wiring.textures->acquire("textures/tiles.texarray.json");
  std::uint32_t const good = wiring.textures->acquire("textures/good.png");
  CHECK(missing != array);
  rig->draw({good, nearestClamp});
  for (std::uint32_t const index : {missing, array}) {
    std::vector<std::uint8_t> const pixels = rig->draw({index, nearestClamp});
    CHECK(near(at(pixels, side, 1, 1), magenta));
    CHECK(near(at(pixels, side, 6, 1), black));
  }
  std::vector<std::uint8_t> const pixels = rig->draw({good, nearestClamp});
  CHECK(near(at(pixels, side, 3, 3), blue));
  GpuTextureStats const stats = wiring.textures->stats();
  CHECK(stats.entries == 3);
  CHECK(stats.failed == 2);
  CHECK(stats.refusedArrays == 1);
  CHECK(stats.uploaded == 1);
  for (char const *path : {"textures/nothing.png", "textures/tiles.texarray.json", "textures/good.png"}) {
    wiring.textures->release(path);
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_second_hold_shares_the_slot_and_only_the_last_release_gives_it_back") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  PictureWorld pictures;
  pictures.putPicture("textures/a.png", {red, red, red, red});
  pictures.start();
  Wiring wiring(world, *rig, pictures);
  std::uint32_t const first = wiring.textures->acquire("textures/a.png");
  std::uint32_t const second = wiring.textures->acquire("textures/a.png");
  CHECK(first == second);
  CHECK(wiring.textures->stats().entries == 1);
  rig->draw({first, nearestClamp});
  wiring.textures->release("textures/a.png");
  CHECK(wiring.textures->slotOf("textures/a.png") == first);
  std::vector<std::uint8_t> pixels = rig->draw({first, nearestClamp});
  CHECK(near(at(pixels, side, 4, 4), red));
  wiring.textures->release("textures/a.png");
  CHECK(wiring.textures->slotOf("textures/a.png") == Slot::none);
  pixels = rig->draw({first, nearestClamp});
  CHECK(near(at(pixels, side, 1, 1), magenta));
  // Everything the table gave out has come back, but the two reserved slots.
  rig->draw({first, nearestClamp});
  CHECK(rig->set->counts().live == BindlessSet::reservedSlots);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("twenty_textures_arrive_over_several_frames_within_the_stage_budget_and_each_shows_its_own_colour") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  PictureWorld pictures;
  constexpr int count = 20;
  for (int i = 0; i < count; ++i) {
    std::uint8_t const shade = static_cast<std::uint8_t>(10 + i * 12);
    pictures.putPicture(std::format("textures/p{:02}.png", i), {Pixel{shade, 0, 0, 255}, Pixel{shade, 0, 0, 255}, Pixel{shade, 0, 0, 255}, Pixel{shade, 0, 0, 255}});
  }
  pictures.start();
  // Each cooked picture is 16 bytes (2 x 2, no mips): a budget of 48 bytes starts 3 of them in a call (the first always goes, 32 fits, 48 fits
  // exactly, and 64 does not).
  Wiring wiring(world, *rig, pictures, 48);
  std::vector<std::uint32_t> slots;
  for (int i = 0; i < count; ++i) {
    slots.push_back(wiring.textures->acquire(std::format("textures/p{:02}.png", i)));
  }
  int draws = 0;
  std::uint64_t before = 0;
  std::uint64_t mostInACall = 0;
  while (wiring.textures->stats().uploaded < count && draws < 40) {
    rig->draw({slots[0], nearestClamp});
    ++draws;
    std::uint64_t const now = wiring.uploader->stats().uploads;
    mostInACall = std::max(mostInACall, now - before);
    before = now;
  }
  CHECK(mostInACall == 3);
  CHECK(wiring.textures->stats().uploaded == count);
  // 20 pictures at 3 a call cannot take fewer than 7 calls, plus the one that collects the last.
  CHECK(draws >= 7);
  for (int i = 0; i < count; ++i) {
    std::vector<std::uint8_t> const pixels = rig->draw({slots[static_cast<std::size_t>(i)], nearestClamp});
    CHECK(near(at(pixels, side, 4, 4), Pixel{static_cast<std::uint8_t>(10 + i * 12), 0, 0, 255}));
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_texture_released_while_its_upload_is_pending_is_dropped_and_leaves_its_slot_to_the_next_owner") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  PictureWorld pictures;
  pictures.putPicture("textures/a.png", {red, red, red, red});
  pictures.putPicture("textures/b.png", {green, green, green, green});
  pictures.start();
  Wiring wiring(world, *rig, pictures);

  std::uint32_t const a = wiring.textures->acquire("textures/a.png");
  // The upload of `a` is recorded and the GPU finishes it, but nobody collects: its completion is still to come.
  wiring.collectAtIdle = false;
  rig->draw({a, nearestClamp});
  CHECK(wiring.textures->stats().uploading == 1);
  wiring.textures->release("textures/a.png");
  // The next frame hands the index back (the frame that released it has completed); `b` takes it.
  rig->draw({a, nearestClamp});
  std::uint32_t const b = wiring.textures->acquire("textures/b.png");
  CHECK(b == a);
  // Now `a`'s completion runs, at the start of the frame and before `b` has an image of its own: it must leave the slot alone.
  wiring.updateTextures = false;
  std::vector<std::uint8_t> pixels = rig->draw({b, nearestClamp});
  CHECK(near(at(pixels, side, 4, 4), grey));
  wiring.collectAtIdle = true;
  wiring.updateTextures = true;
  rig->draw({b, nearestClamp});
  pixels = rig->draw({b, nearestClamp});
  CHECK(near(at(pixels, side, 4, 4), green));
  wiring.textures->release("textures/b.png");
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("textures_still_held_when_the_object_goes_free_their_slots_and_a_late_completion_does_nothing") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  PictureWorld pictures;
  pictures.putPicture("textures/a.png", {red, red, red, red});
  pictures.start();
  {
    Wiring wiring(world, *rig, pictures);
    wiring.textures->acquire("textures/a.png");
    wiring.collectAtIdle = false;
    rig->draw({BindlessSet::loadingTexture, nearestClamp});
    CHECK(wiring.textures->stats().uploading == 1);
    // Destroyed while its upload is still waiting to be collected; the uploader goes with it, completion and all.
    rig->onFrame = nullptr;
    rig->onIdle = nullptr;
  }
  rig->draw({BindlessSet::loadingTexture, nearestClamp});
  rig->draw({BindlessSet::loadingTexture, nearestClamp});
  CHECK(rig->set->counts().live == BindlessSet::reservedSlots);
  CHECK(rig->set->counts().releasing == 0);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_late_completion_of_an_earlier_hold_does_not_touch_the_slot_of_a_later_hold_of_the_same_path") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  PictureWorld pictures;
  pictures.putPicture("textures/a.png", {red, red, red, red});
  pictures.start();
  Wiring wiring(world, *rig, pictures);

  std::uint32_t const first = wiring.textures->acquire("textures/a.png");
  wiring.collectAtIdle = false;
  rig->draw({first, nearestClamp});
  wiring.textures->release("textures/a.png");
  // The same path again, with another picture: a new hold, in another slot (the first index waits for a frame to begin). The first
  // hold's upload has finished on the GPU and has not been collected.
  pictures.putPicture("textures/a.png", {green, green, green, green});
  pictures.frame();
  std::uint32_t const second = wiring.textures->acquire("textures/a.png");
  CHECK(second != first);
  // The first hold's completion runs now, before the second hold has an image: it is not the second hold's, and leaves the grey alone.
  wiring.updateTextures = false;
  std::vector<std::uint8_t> pixels = rig->draw({second, nearestClamp});
  CHECK(near(at(pixels, side, 4, 4), grey));
  wiring.collectAtIdle = true;
  wiring.updateTextures = true;
  rig->draw({second, nearestClamp});
  pixels = rig->draw({second, nearestClamp});
  CHECK(near(at(pixels, side, 4, 4), green));
  CHECK(wiring.textures->stats().uploaded == 1);
  wiring.textures->release("textures/a.png");
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_picture_made_for_colour_is_decoded_from_srgb_when_sampled_and_one_made_for_data_is_not") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  PictureWorld pictures;
  // 188 in sRGB is 128 in linear light (0.5), which is what a sampler of an sRGB image hands the shader.
  Pixel const mid{188, 188, 188, 255};
  pictures.put("textures/colour.png", support::png(2, 2, bytesOf({mid, mid, mid, mid})));
  pictures.setup.files.set("textures/colour.png.meta", R"({"srgb": true, "mips": false})");
  pictures.putPicture("textures/data.png", {mid, mid, mid, mid});
  pictures.start();
  Wiring wiring(world, *rig, pictures);
  std::uint32_t const colour = wiring.textures->acquire("textures/colour.png");
  std::uint32_t const data = wiring.textures->acquire("textures/data.png");
  rig->draw({colour, nearestClamp});
  std::vector<std::uint8_t> pixels = rig->draw({colour, nearestClamp});
  CHECK(near(at(pixels, side, 4, 4), Pixel{128, 128, 128, 255}, 2));
  pixels = rig->draw({data, nearestClamp});
  CHECK(near(at(pixels, side, 4, 4), mid, 1));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_picture_shown_smaller_than_it_is_samples_the_mip_chain_that_was_uploaded") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  PictureWorld pictures;
  // 16 x 16 red and blue cells one pixel wide, drawn into 8 x 8: the level to sample is the second, whose pixels are the mean of two by two
  // cells, a purple that neither cell colour is. Without the chain the sampler would stop at the first level and show a cell colour.
  std::vector<std::uint8_t> cells;
  for (int y = 0; y < 16; ++y) {
    for (int x = 0; x < 16; ++x) {
      Pixel const cell = ((x + y) & 1) ? red : blue;
      cells.insert(cells.end(), {cell.r, cell.g, cell.b, cell.a});
    }
  }
  pictures.put("textures/cells.png", support::png(16, 16, cells));
  pictures.setup.files.set("textures/cells.png.meta", R"({"srgb": false, "mips": true})");
  pictures.start();
  Wiring wiring(world, *rig, pictures);
  std::uint32_t const slot = wiring.textures->acquire("textures/cells.png");
  rig->draw({slot, nearestClamp});
  std::vector<std::uint8_t> const pixels = rig->draw({slot, nearestClamp});
  for (std::uint32_t y = 1; y < 8; y += 3) {
    for (std::uint32_t x = 1; x < 8; x += 3) {
      CHECK(near(at(pixels, side, x, y), Pixel{128, 0, 128, 255}, 2));
    }
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_staging_ring_with_room_for_two_uploads_still_brings_six_textures_two_at_a_time") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  PictureWorld pictures;
  constexpr int count = 6;
  for (int i = 0; i < count; ++i) {
    std::uint8_t const shade = static_cast<std::uint8_t>(40 + i * 30);
    pictures.putPicture(std::format("textures/q{}.png", i), {Pixel{0, shade, 0, 255}, Pixel{0, shade, 0, 255}, Pixel{0, shade, 0, 255}, Pixel{0, shade, 0, 255}});
  }
  pictures.start();
  // Every copy into the ring starts at a multiple of 64: a ring of 128 bytes holds two of these 16-byte pictures and refuses the third until a frame has completed.
  Wiring wiring(world, *rig, pictures, 1 << 20, 128);
  std::vector<std::uint32_t> slots;
  for (int i = 0; i < count; ++i) {
    slots.push_back(wiring.textures->acquire(std::format("textures/q{}.png", i)));
  }
  int draws = 0;
  std::uint64_t before = 0;
  std::uint64_t mostInACall = 0;
  while (wiring.textures->stats().uploaded < count && draws < 30) {
    rig->draw({slots[0], nearestClamp});
    ++draws;
    std::uint64_t const now = wiring.uploader->stats().uploads;
    mostInACall = std::max(mostInACall, now - before);
    before = now;
  }
  CHECK(wiring.textures->stats().uploaded == count);
  CHECK(mostInACall == 2);
  CHECK(draws >= 3);
  for (int i = 0; i < count; ++i) {
    std::vector<std::uint8_t> const pixels = rig->draw({slots[static_cast<std::size_t>(i)], nearestClamp});
    CHECK(near(at(pixels, side, 4, 4), Pixel{0, static_cast<std::uint8_t>(40 + i * 30), 0, 255}));
  }
  CHECK(wiring.uploader->stats().stagingUsed == 0);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}
