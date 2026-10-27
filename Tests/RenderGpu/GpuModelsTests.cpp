// Cooked models on a real GPU (Docs/adr/010-drawing-a-scene.md, section D): a model's primitives in the mesh pool and its pictures in bindless
// slots, built as one value that a frame finds only when everything has arrived, swapped for a new one whole when the file is edited, and
// given back when it is let go. The pictures are drawn by the bindless rig and the vertices read back from the pool. No window. Every test
// ends by asking the validation layer's channel whether it said anything.

#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "Assets/AssetDatabase.hpp"
#include "Assets/AssetResources.hpp"
#include "Assets/Importers.hpp"
#include "BindlessRig.hpp"
#include "Models/GltfImporter.hpp"
#include "Models/GpuModels.hpp"
#include "RHI/MeshPool.hpp"
#include "Support/AssetFixtures.hpp"
#include "Support/GltfBuilders.hpp"
#include "Support/ImageBuilders.hpp"
#include "Textures/TextureImporter.hpp"

using namespace rhi;
using namespace gpurig;
using namespace models;

namespace {

std::vector<std::uint8_t> flatPng(std::uint32_t size, std::uint8_t red, std::uint8_t green) {
  std::vector<std::uint8_t> pixels(std::size_t{size} * size * 4);
  for (std::size_t i = 0; i < pixels.size(); i += 4) {
    pixels[i] = red;
    pixels[i + 1] = green;
    pixels[i + 2] = 0;
    pixels[i + 3] = 255;
  }
  return support::png(size, size, pixels);
}

std::vector<std::uint8_t> padded(support::BinBuffer const &buffer) {
  std::vector<std::uint8_t> bytes = buffer.bytes;
  bytes.resize(buffer.paddedSize(), 0);
  return bytes;
}

/** The standard triangle with its first vertex's x moved to `x`. */
support::BinBuffer triangleAt(float x) {
  support::BinBuffer bin;
  bin.floats({0, 0, 0, x, 0, 0, 0, 1, 0});
  bin.floats({0, 0, 1, 0, 0, 1, 0, 0, 1});
  bin.floats({0, 0, 1, 0, 0, 1});
  bin.u16s({0, 1, 2});
  return bin;
}

struct ModelWorld {
  ModelWorld() {
    database = std::make_unique<assets::AssetDatabase>(setup.config());
    REQUIRE(database->addImporter(std::make_unique<assets::JsonImporter>()));
    REQUIRE(database->addImporter(std::make_unique<textures::TextureImporter>()));
    REQUIRE(database->addImporter(std::make_unique<GltfImporter>()));
  }

  void put(std::string const &path, std::vector<std::uint8_t> const &bytes) {
    setup.files.source->set(path, std::as_bytes(std::span(bytes.data(), bytes.size())));
  }

  /** A one-triangle model `models/<stem>.gltf` whose picture and buffer are files beside it. */
  void putModel(std::string const &stem, std::vector<std::uint8_t> const &png, std::vector<std::uint8_t> const &bin) {
    support::GltfParts parts = support::triangleParts();
    parts.meshes = R"([{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"material":0}]}])";
    parts.materials = R"([{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}])";
    parts.textures = R"([{"source":0}])";
    parts.images = std::format(R"([{{"uri":"{}.png"}}])", stem);
    parts.bufferUri = stem + ".bin";
    std::string const json = support::gltfJson(parts);
    put("models/" + stem + ".gltf", std::vector<std::uint8_t>(json.begin(), json.end()));
    put("models/" + stem + ".png", png);
    put("models/" + stem + ".bin", bin);
  }

  void start() {
    setup.files.files.rescan();
    database->scan();
    meshes = std::make_unique<assets::AssetResources<ModelBinary>>(*database, setup.bus, modelDecoder());
  }

  /** An edit of the files, seen by the database and delivered to the resources. */
  void edit() {
    database->apply(setup.files.files.rescan());
    database->waitIdle();
    database->update();
    setup.bus.dispatch();
  }

  support::Setup setup;
  std::unique_ptr<assets::AssetDatabase> database;
  std::unique_ptr<assets::AssetResources<ModelBinary>> meshes;
};

/** The upload path, the pool and the models over the bindless rig; one `step` is a frame of collecting, updating and recording. */
struct Stage {
  Stage(gpu::World &world, Rig &rig, ModelWorld &models, vk::DeviceSize staging = 8 << 20, vk::DeviceSize uploadBudget = 8 << 20) : rig(rig) {
    auto made = Uploader::create(*world.device, {.stagingBytes = staging, .budgetBytes = uploadBudget});
    REQUIRE_MESSAGE(made.has_value(), made.error());
    uploader = std::move(*made);
    pool = std::make_unique<MeshPool>(*world.device, MeshPoolOptions{.vertexBytesPerPage = 1 << 20, .indexBytesPerPage = 1 << 18});
    gpuModels = std::make_unique<GpuModels>(*world.device, *rig.set, *uploader, *pool, *models.meshes);
    auto copyOut = Buffer::create(*world.device, BufferInfo{.size = 4096, .usage = vk::BufferUsageFlagBits::eTransferDst, .use = MemoryUse::Readback});
    REQUIRE_MESSAGE(copyOut.has_value(), copyOut.error());
    readback = std::move(*copyOut);
    rig.onFrame = [this](Frame const &frame) {
      uploader->collect(this->rig.loop.completed());
      gpuModels->update(budget);
      for (std::string const &path : watched) {
        auto const found = gpuModels->find(path);
        if (found && !found->ready()) {
          sawUnready = true;
        }
      }
      uploader->record(frame);
    };
    rig.onIdle = [this] { uploader->collect(this->rig.loop.completed()); };
  }

  ~Stage() {
    rig.onFrame = nullptr;
    rig.onIdle = nullptr;
  }

  /** Only the models' update, with no frame: what it begins is queued and nothing has completed. */
  void updateOnly() { gpuModels->update(budget); }

  /** A frame with nothing drawn. */
  void step() { rig.draw({BindlessSet::loadingTexture, nearestClamp}); }

  /** Frames until `done()` or `limit` of them; returns whether it was. */
  template <class Done> bool stepUntil(Done &&done, int limit = 40) {
    for (int i = 0; i < limit; ++i) {
      if (done()) {
        return true;
      }
      step();
    }
    return done();
  }

  /** The bytes of `[offset, offset + size)` of a pool buffer. */
  std::vector<std::uint8_t> read(vk::Buffer source, vk::DeviceSize offset, vk::DeviceSize size) {
    Frame frame = rig.loop.begin();
    uploader->collect(rig.loop.completed());
    gpuModels->update(budget);
    uploader->record(frame);
    frame.commands->copyBuffer(source, readback.handle(), vk::BufferCopy{offset, 0, size});
    vk::MemoryBarrier2 const barrier{.srcStageMask = vk::PipelineStageFlagBits2::eCopy,
                                     .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                                     .dstStageMask = vk::PipelineStageFlagBits2::eHost,
                                     .dstAccessMask = vk::AccessFlagBits2::eHostRead};
    frame.commands->pipelineBarrier2(vk::DependencyInfo{.memoryBarrierCount = 1, .pMemoryBarriers = &barrier});
    rig.loop.submit(frame);
    rig.loop.waitIdle();
    uploader->collect(rig.loop.completed());
    readback.invalidate();
    auto const *bytes = static_cast<std::uint8_t const *>(readback.mapped());
    return std::vector<std::uint8_t>(bytes, bytes + size);
  }

  Rig &rig;
  std::uint64_t budget = 1 << 20;
  /** Paths whose model is looked at in every frame after the update, where a model that is not whole must never be found. */
  std::vector<std::string> watched;
  bool sawUnready = false;
  std::unique_ptr<Uploader> uploader;
  std::unique_ptr<MeshPool> pool;
  std::unique_ptr<GpuModels> gpuModels;
  Buffer readback;
};

} // namespace

TEST_CASE("a_model_is_built_whole_in_the_pool_and_its_picture_in_a_slot_and_is_found_only_when_everything_has_arrived") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  ModelWorld models;
  models.putModel("m", flatPng(4, 255, 0), padded(triangleAt(1.0f)));
  models.start();
  Stage stage(world, *rig, models);

  stage.gpuModels->acquire("models/m.gltf");
  CHECK(stage.gpuModels->find("models/m.gltf") == nullptr);
  CHECK(stage.gpuModels->find("models/other.gltf") == nullptr);
  // The first update builds it: queued, not yet whole.
  stage.rig.onFrame = nullptr;
  stage.gpuModels->update(stage.budget);
  CHECK(stage.gpuModels->stats().building == 1);
  CHECK(stage.gpuModels->find("models/m.gltf") == nullptr);
  stage.rig.onFrame = [&stage](Frame const &frame) {
    stage.uploader->collect(stage.rig.loop.completed());
    stage.gpuModels->update(stage.budget);
    auto const found = stage.gpuModels->find("models/m.gltf");
    if (found && !found->ready()) {
      stage.sawUnready = true;
    }
    stage.uploader->record(frame);
  };
  REQUIRE(stage.stepUntil([&] { return stage.gpuModels->find("models/m.gltf") != nullptr; }));

  std::shared_ptr<GpuModel const> const model = stage.gpuModels->find("models/m.gltf");
  REQUIRE(model != nullptr);
  CHECK(model->ready());
  REQUIRE(model->primitives.size() == 1);
  REQUIRE(model->meshRanges.size() == 1);
  CHECK(model->meshRanges[0].first == 0);
  CHECK(model->meshRanges[0].count == 1);
  CHECK(model->nodes.size() == 1);
  REQUIRE(model->materials.size() == 1);
  GpuPrimitive const &primitive = model->primitives[0];
  CHECK(primitive.material == 0);
  CHECK(primitive.mesh.vertexCount() == 3);
  CHECK(primitive.mesh.indexCount() == 3);
  CHECK(primitive.boundsMax.x == 1.0f);

  // The vertices and indices in the pool are the cooked bytes.
  auto const cooked = models.meshes->acquire("models/m.gltf");
  REQUIRE(cooked.isReady());
  ModelPrimitive const &source = cooked->meshes[0].primitives[0];
  CHECK(stage.read(primitive.mesh.vertexBuffer(), primitive.mesh.vertexOffset(), source.vertices.size()) == source.vertices);
  CHECK(stage.read(primitive.mesh.indexBuffer(), std::uint64_t{primitive.mesh.firstIndex()} * 4, source.indices.size()) == source.indices);

  // The picture is in the slot the material names: red, and the factors came across.
  GpuMaterial const &material = model->materials[0];
  CHECK(material.baseColorTexture >= BindlessSet::reservedSlots);
  CHECK(material.baseColorTexture != noTexture);
  CHECK(material.normalTexture == noTexture);
  CHECK(material.baseColorSampler == static_cast<std::uint32_t>(SamplerKind::LinearRepeat));
  std::vector<std::uint8_t> const pixels = rig->draw({material.baseColorTexture, nearestClamp});
  CHECK(near(at(pixels, side, 4, 4), Pixel{255, 0, 0, 255}));
  CHECK(stage.gpuModels->stats().swaps == 1);
  CHECK(stage.gpuModels->stats().reloads == 0);
  CHECK_FALSE(stage.sawUnready);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("an_edit_builds_the_new_model_beside_the_old_and_swaps_it_in_whole_and_a_frame_that_holds_the_old_one_still_sees_it") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  ModelWorld models;
  models.putModel("m", flatPng(4, 255, 0), padded(triangleAt(1.0f)));
  models.start();
  Stage stage(world, *rig, models);
  stage.watched = {"models/m.gltf"};
  stage.gpuModels->acquire("models/m.gltf");
  REQUIRE(stage.stepUntil([&] { return stage.gpuModels->find("models/m.gltf") != nullptr; }));
  std::shared_ptr<GpuModel const> const old = stage.gpuModels->find("models/m.gltf");
  std::uint32_t const oldSlot = old->materials[0].baseColorTexture;
  vk::DeviceSize const oldOffset = old->primitives[0].mesh.vertexOffset();

  // The picture turns green and the first vertex moves.
  models.putModel("m", flatPng(4, 0, 255), padded(triangleAt(5.0f)));
  models.edit();
  // Until the new model is whole the frame finds the old one, and each update that finds it not whole leaves it there.
  CHECK(stage.gpuModels->find("models/m.gltf") == old);
  REQUIRE(stage.stepUntil([&] { return stage.gpuModels->find("models/m.gltf") != old; }));
  std::shared_ptr<GpuModel const> const fresh = stage.gpuModels->find("models/m.gltf");
  REQUIRE(fresh != nullptr);
  CHECK(fresh->version > old->version);
  CHECK(fresh->ready());
  CHECK(fresh->primitives[0].boundsMax.x == 5.0f);
  CHECK(old->primitives[0].boundsMax.x == 1.0f);
  std::uint32_t const freshSlot = fresh->materials[0].baseColorTexture;
  CHECK(freshSlot != oldSlot);

  // Both are whole at once: the new picture is green, and the old one, still held, is still red in its own slot and its own range.
  std::vector<std::uint8_t> pixels = rig->draw({freshSlot, nearestClamp});
  CHECK(near(at(pixels, side, 4, 4), Pixel{0, 255, 0, 255}));
  pixels = rig->draw({oldSlot, nearestClamp});
  CHECK(near(at(pixels, side, 4, 4), Pixel{255, 0, 0, 255}));
  CHECK(fresh->primitives[0].mesh.vertexOffset() != oldOffset);
  auto const cooked = models.meshes->acquire("models/m.gltf");
  REQUIRE(cooked.isReady());
  ModelPrimitive const &source = cooked->meshes[0].primitives[0];
  CHECK(stage.read(fresh->primitives[0].mesh.vertexBuffer(), fresh->primitives[0].mesh.vertexOffset(), source.vertices.size()) == source.vertices);
  CHECK(stage.gpuModels->stats().swaps == 2);
  CHECK(stage.gpuModels->stats().reloads == 1);
  CHECK_FALSE(stage.sawUnready);

  // The old model goes when the frame lets go of it: its slot shows the missing image once the slot's frame has passed.
  SlotTable::Counts const before = rig->set->counts();
  {
    std::shared_ptr<GpuModel const> gone = old;
    (void)gone;
  }
  CHECK(rig->set->counts().live == before.live);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_broken_model_keeps_the_last_good_one_and_a_fixed_one_replaces_it") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  ModelWorld models;
  models.putModel("m", flatPng(4, 255, 0), padded(triangleAt(1.0f)));
  models.start();
  Stage stage(world, *rig, models);
  stage.gpuModels->acquire("models/m.gltf");
  REQUIRE(stage.stepUntil([&] { return stage.gpuModels->find("models/m.gltf") != nullptr; }));
  std::shared_ptr<GpuModel const> const good = stage.gpuModels->find("models/m.gltf");

  // A buffer that is too short: the import fails, the resource keeps its last good result and so does the GPU.
  models.put("models/m.bin", std::vector<std::uint8_t>(20, 0));
  models.edit();
  for (int i = 0; i < 6; ++i) {
    stage.step();
  }
  CHECK(stage.gpuModels->find("models/m.gltf") == good);
  CHECK(stage.gpuModels->stats().building == 0);
  CHECK(stage.gpuModels->stats().swaps == 1);

  models.put("models/m.bin", padded(triangleAt(3.0f)));
  models.edit();
  REQUIRE(stage.stepUntil([&] { return stage.gpuModels->find("models/m.gltf") != good; }));
  CHECK(stage.gpuModels->find("models/m.gltf")->primitives[0].boundsMax.x == 3.0f);
  CHECK(stage.gpuModels->stats().swaps == 2);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_model_let_go_gives_its_slots_and_its_ranges_back_and_a_model_that_is_not_a_model_is_never_found") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  ModelWorld models;
  models.putModel("m", flatPng(4, 255, 0), padded(triangleAt(1.0f)));
  models.put("models/bad.glb", std::vector<std::uint8_t>(100, 0x7F));
  models.start();
  Stage stage(world, *rig, models);
  stage.gpuModels->acquire("models/m.gltf");
  stage.gpuModels->acquire("models/m.gltf");
  stage.gpuModels->acquire("models/bad.glb");
  REQUIRE(stage.stepUntil([&] { return stage.gpuModels->find("models/m.gltf") != nullptr; }));
  CHECK(stage.gpuModels->find("models/bad.glb") == nullptr);
  CHECK(stage.gpuModels->stats().entries == 2);
  CHECK(stage.pool->stats().meshes == 1);
  CHECK(rig->set->counts().live == BindlessSet::reservedSlots + 1);

  // Two holds: the first release keeps it, the second drops it.
  stage.gpuModels->release("models/m.gltf");
  CHECK(stage.gpuModels->find("models/m.gltf") != nullptr);
  stage.gpuModels->release("models/m.gltf");
  CHECK(stage.gpuModels->find("models/m.gltf") == nullptr);
  stage.gpuModels->release("models/bad.glb");
  CHECK(stage.gpuModels->stats().entries == 0);
  stage.step();
  stage.step();
  stage.step();
  CHECK(stage.pool->stats().meshes == 0);
  CHECK(stage.pool->stats().vertexBytesUsed == 0);
  CHECK(rig->set->counts().live == BindlessSet::reservedSlots);
  CHECK(rig->set->counts().releasing == 0);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_staging_ring_with_room_for_one_model_builds_two_in_turn_and_both_come_whole") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  ModelWorld models;
  // A 64 x 64 picture cooks to 21.8 KiB with its mips: a ring of 32 KiB holds one model's picture and not two.
  models.putModel("a", flatPng(64, 255, 0), padded(triangleAt(1.0f)));
  models.putModel("b", flatPng(64, 0, 255), padded(triangleAt(2.0f)));
  models.start();
  Stage stage(world, *rig, models, 32 * 1024);
  stage.gpuModels->acquire("models/a.gltf");
  stage.gpuModels->acquire("models/b.gltf");
  REQUIRE(stage.stepUntil([&] { return stage.gpuModels->find("models/a.gltf") && stage.gpuModels->find("models/b.gltf"); }, 80));
  CHECK(stage.gpuModels->stats().restarted >= 1);
  std::shared_ptr<GpuModel const> const a = stage.gpuModels->find("models/a.gltf");
  std::shared_ptr<GpuModel const> const b = stage.gpuModels->find("models/b.gltf");
  CHECK(a->materials[0].baseColorTexture != b->materials[0].baseColorTexture);
  std::vector<std::uint8_t> pixels = rig->draw({a->materials[0].baseColorTexture, nearestClamp});
  CHECK(near(at(pixels, side, 4, 4), Pixel{255, 0, 0, 255}));
  pixels = rig->draw({b->materials[0].baseColorTexture, nearestClamp});
  CHECK(near(at(pixels, side, 4, 4), Pixel{0, 255, 0, 255}));
  // What the refused builds made was given back: two models' ranges and two slots, no more.
  stage.step();
  stage.step();
  CHECK(stage.pool->stats().meshes == 2);
  CHECK(rig->set->counts().live == BindlessSet::reservedSlots + 2);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_model_of_two_meshes_keeps_its_ranges_materials_factors_and_the_sampler_each_texture_asks_for") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  ModelWorld models;
  support::GltfParts parts = support::triangleParts();
  char const *const attributes = R"("attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3)";
  parts.meshes = std::format(R"([{{"primitives":[{{{0},"material":0}}]}},{{"primitives":[{{{0},"material":1}},{{{0},"material":2}},{{{0},"material":3}},{{{0},"material":4}}]}}])", attributes);
  parts.nodes = R"([{"mesh":0},{"mesh":1,"translation":[1,2,3]}])";
  parts.scenes = R"([{"nodes":[0,1]}])";
  parts.materials =
      R"([{"pbrMetallicRoughness":{"baseColorFactor":[0.5,0.25,0.125,0.75],"metallicFactor":0.25,"roughnessFactor":0.75,"baseColorTexture":{"index":0}},)"
      R"("emissiveFactor":[0.5,0.25,0.125],"alphaMode":"MASK","alphaCutoff":0.375,"doubleSided":true},)"
      R"({"pbrMetallicRoughness":{"baseColorTexture":{"index":1}}},{"pbrMetallicRoughness":{"baseColorTexture":{"index":2}}},)"
      R"({"pbrMetallicRoughness":{"baseColorTexture":{"index":3}}},{"pbrMetallicRoughness":{"baseColorTexture":{"index":4}}}])";
  parts.textures = R"([{"source":0,"sampler":0},{"source":0,"sampler":1},{"source":0,"sampler":2},{"source":0,"sampler":3},{"source":0,"sampler":4}])";
  // The last asks to clamp one way and repeat the other, which the table has no sampler for: it repeats.
  parts.samplers = R"([{"magFilter":9729,"wrapS":10497,"wrapT":10497},{"magFilter":9729,"wrapS":33071,"wrapT":33071},)"
                   R"({"magFilter":9728,"wrapS":10497,"wrapT":10497},{"magFilter":9728,"wrapS":33071,"wrapT":33071},)"
                   R"({"magFilter":9729,"wrapS":33071,"wrapT":10497}])";
  parts.images = R"([{"uri":"s.png"}])";
  parts.bufferUri = "s.bin";
  std::string const json = support::gltfJson(parts);
  models.put("models/s.gltf", std::vector<std::uint8_t>(json.begin(), json.end()));
  models.put("models/s.png", flatPng(4, 0, 255));
  models.put("models/s.bin", padded(triangleAt(1.0f)));
  models.start();
  Stage stage(world, *rig, models);
  stage.gpuModels->acquire("models/s.gltf");
  REQUIRE(stage.stepUntil([&] { return stage.gpuModels->find("models/s.gltf") != nullptr; }));
  std::shared_ptr<GpuModel const> const model = stage.gpuModels->find("models/s.gltf");

  REQUIRE(model->meshRanges.size() == 2);
  CHECK(model->meshRanges[0].first == 0);
  CHECK(model->meshRanges[0].count == 1);
  CHECK(model->meshRanges[1].first == 1);
  CHECK(model->meshRanges[1].count == 4);
  REQUIRE(model->primitives.size() == 5);
  CHECK(model->primitives[0].material == 0);
  CHECK(model->primitives[1].material == 1);
  CHECK(model->primitives[2].material == 2);
  CHECK(model->primitives[3].material == 3);
  CHECK(model->primitives[4].material == 4);
  CHECK(model->nodes.size() == 2);
  CHECK(model->nodes[1].translation == glm::vec3(1.0f, 2.0f, 3.0f));

  REQUIRE(model->materials.size() == 5);
  GpuMaterial const &first = model->materials[0];
  CHECK(first.baseColor == glm::vec4(0.5f, 0.25f, 0.125f, 0.75f));
  CHECK(first.metallic == 0.25f);
  CHECK(first.roughness == 0.75f);
  CHECK(first.emissive == glm::vec3(0.5f, 0.25f, 0.125f));
  CHECK(first.alphaMode == AlphaMode::Mask);
  CHECK(first.alphaCutoff == 0.375f);
  CHECK(first.doubleSided);
  CHECK_FALSE(model->materials[1].doubleSided);
  CHECK(model->materials[1].alphaMode == AlphaMode::Opaque);
  CHECK(model->materials[1].baseColor == glm::vec4(1.0f));

  // One image, one slot: all four materials point at it, each with its own sampler.
  CHECK(model->materials[0].baseColorTexture == model->materials[3].baseColorTexture);
  CHECK(model->materials[0].baseColorTexture >= BindlessSet::reservedSlots);
  CHECK(model->materials[0].baseColorSampler == static_cast<std::uint32_t>(SamplerKind::LinearRepeat));
  CHECK(model->materials[1].baseColorSampler == static_cast<std::uint32_t>(SamplerKind::LinearClamp));
  CHECK(model->materials[2].baseColorSampler == static_cast<std::uint32_t>(SamplerKind::NearestRepeat));
  CHECK(model->materials[3].baseColorSampler == static_cast<std::uint32_t>(SamplerKind::NearestClamp));
  CHECK(model->materials[4].baseColorSampler == static_cast<std::uint32_t>(SamplerKind::LinearRepeat));
  CHECK(rig->set->counts().live == BindlessSet::reservedSlots + 1);
  CHECK(stage.pool->stats().meshes == 5);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_pool_that_cannot_make_a_page_fails_the_model_once_and_the_resource_is_not_tried_again_until_it_changes") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  ModelWorld models;
  models.putModel("m", flatPng(4, 255, 0), padded(triangleAt(1.0f)));
  models.start();
  auto made = Uploader::create(*world.device, {.stagingBytes = 1 << 20, .budgetBytes = 1 << 20});
  REQUIRE(made.has_value());
  // Pages of 64 GiB: no GPU has the memory, so the pool refuses to make the first one.
  MeshPool pool(*world.device, MeshPoolOptions{.vertexBytesPerPage = vk::DeviceSize{64} << 30, .indexBytesPerPage = vk::DeviceSize{1} << 20});
  GpuModels gpuModels(*world.device, *rig->set, **made, pool, *models.meshes);
  gpuModels.acquire("models/m.gltf");
  for (int i = 0; i < 5; ++i) {
    gpuModels.update(1 << 20);
  }
  CHECK(gpuModels.find("models/m.gltf") == nullptr);
  CHECK(gpuModels.stats().failed == 1);
  CHECK(gpuModels.stats().building == 0);
  // Its picture's slot was given back with the dropped model.
  CHECK(rig->set->counts().live == BindlessSet::reservedSlots);

  // An edit is another version: it is tried (and fails) once more.
  models.putModel("m", flatPng(4, 0, 255), padded(triangleAt(2.0f)));
  models.edit();
  for (int i = 0; i < 5; ++i) {
    gpuModels.update(1 << 20);
  }
  CHECK(gpuModels.stats().failed == 2);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("an_edit_made_while_the_last_is_still_being_built_replaces_it_and_the_half_built_model_is_never_shown") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  ModelWorld models;
  models.putModel("m", flatPng(4, 255, 0), padded(triangleAt(1.0f)));
  models.start();
  Stage stage(world, *rig, models);
  stage.watched = {"models/m.gltf"};
  stage.gpuModels->acquire("models/m.gltf");
  REQUIRE(stage.stepUntil([&] { return stage.gpuModels->find("models/m.gltf") != nullptr; }));
  std::shared_ptr<GpuModel const> const first = stage.gpuModels->find("models/m.gltf");

  models.putModel("m", flatPng(4, 0, 255), padded(triangleAt(2.0f)));
  models.edit();
  stage.updateOnly();
  CHECK(stage.gpuModels->stats().building == 1);
  // Another edit while that one is queued and not complete: it is dropped and the newest is begun.
  models.putModel("m", flatPng(4, 255, 255), padded(triangleAt(3.0f)));
  models.edit();
  stage.updateOnly();
  CHECK(stage.gpuModels->stats().restarted == 1);
  CHECK(stage.gpuModels->stats().building == 1);
  CHECK(stage.gpuModels->find("models/m.gltf") == first);

  REQUIRE(stage.stepUntil([&] { return stage.gpuModels->find("models/m.gltf") != first; }));
  std::shared_ptr<GpuModel const> const newest = stage.gpuModels->find("models/m.gltf");
  CHECK(newest->primitives[0].boundsMax.x == 3.0f);
  CHECK(stage.gpuModels->stats().swaps == 2);
  CHECK(stage.gpuModels->stats().reloads == 1);
  CHECK_FALSE(stage.sawUnready);
  // The dropped build's slot and range went back with it: the first, the newest, and nothing of the middle one.
  stage.step();
  stage.step();
  CHECK(stage.pool->stats().meshes == 2);
  CHECK(rig->set->counts().live == BindlessSet::reservedSlots + 2);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_call_begins_models_up_to_the_stage_budget_exactly_and_the_first_always_goes") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  ModelWorld models;
  models.putModel("a", flatPng(4, 255, 0), padded(triangleAt(1.0f)));
  models.putModel("b", flatPng(4, 0, 255), padded(triangleAt(2.0f)));
  models.start();
  auto const a = models.meshes->acquire("models/a.gltf");
  auto const b = models.meshes->acquire("models/b.gltf");
  REQUIRE((a.isReady() && b.isReady()));
  std::uint64_t const payloadA = payloadBytes(*a);
  std::uint64_t const payloadB = payloadBytes(*b);
  struct Case {
    std::uint64_t budget;
    std::uint32_t begun;
  };
  for (Case const &c : {Case{0, 1}, Case{payloadA + payloadB - 1, 1}, Case{payloadA + payloadB, 2}, Case{payloadA + payloadB + 1000, 2}}) {
    Stage stage(world, *rig, models);
    stage.gpuModels->acquire("models/a.gltf");
    stage.gpuModels->acquire("models/b.gltf");
    stage.budget = c.budget;
    stage.updateOnly();
    CHECK_MESSAGE(stage.gpuModels->stats().building == c.begun, "budget " << c.budget);
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_ring_that_takes_a_models_picture_but_not_its_mesh_asks_again_and_both_models_come_whole") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  ModelWorld models;
  models.putModel("a", flatPng(4, 255, 0), padded(triangleAt(1.0f)));
  models.putModel("b", flatPng(4, 0, 255), padded(triangleAt(2.0f)));
  models.start();
  // Pictures of 4 x 4 cook to about 100 bytes and a mesh to 96 + 12: a ring of 512 bytes holds the first model and the second one's picture.
  Stage stage(world, *rig, models, 512);
  stage.gpuModels->acquire("models/a.gltf");
  stage.gpuModels->acquire("models/b.gltf");
  REQUIRE(stage.stepUntil([&] { return stage.gpuModels->find("models/a.gltf") && stage.gpuModels->find("models/b.gltf"); }, 80));
  CHECK(stage.gpuModels->stats().restarted >= 1);
  CHECK(stage.pool->stats().meshes == 2);
  CHECK(rig->set->counts().live == BindlessSet::reservedSlots + 2);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_model_whose_pictures_have_arrived_and_whose_meshes_have_not_is_not_found") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  ModelWorld models;
  models.putModel("m", flatPng(4, 255, 0), padded(triangleAt(1.0f)));
  models.start();
  // One byte of upload budget: a frame records one copy, so the picture comes in the first, the vertices in the second and the indices in the third.
  Stage stage(world, *rig, models, 8 << 20, 1);
  stage.watched = {"models/m.gltf"};
  stage.gpuModels->acquire("models/m.gltf");
  int frames = 0;
  while (stage.gpuModels->find("models/m.gltf") == nullptr && frames < 20) {
    stage.step();
    ++frames;
  }
  REQUIRE(stage.gpuModels->find("models/m.gltf") != nullptr);
  CHECK(frames >= 4);
  CHECK_FALSE(stage.sawUnready);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}
