// The chain the application's frame runs for pictures, texture arrays and models, with no GPU: an edit in memory, rescan, apply, import,
// dispatch, and the resource cache reloaded in place (Docs/adr/010-drawing-a-scene.md, sections C and D).

#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "Assets/AssetDatabase.hpp"
#include "Assets/AssetResources.hpp"
#include "Assets/Importers.hpp"
#include "Models/GltfImporter.hpp"
#include "Support/AssetFixtures.hpp"
#include "Support/GltfBuilders.hpp"
#include "Support/ImageBuilders.hpp"
#include "Textures/TextureImporter.hpp"

using namespace textures;

namespace {

bool contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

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

/** The bytes of a buffer padded to the 4 the document declares: a GLB pads its chunk, a file beside the model has to be padded by its maker. */
std::vector<std::uint8_t> padded(support::BinBuffer const &buffer) {
  std::vector<std::uint8_t> bytes = buffer.bytes;
  bytes.resize(buffer.paddedSize(), 0);
  return bytes;
}

struct World {
  World() {
    database = std::make_unique<assets::AssetDatabase>(setup.config());
    REQUIRE(database->addImporter(std::make_unique<assets::JsonImporter>()));
    REQUIRE(database->addImporter(std::make_unique<TextureImporter>()));
    REQUIRE(database->addImporter(std::make_unique<TextureArrayImporter>()));
    REQUIRE(database->addImporter(std::make_unique<models::GltfImporter>()));
  }

  void put(std::string const &path, std::vector<std::uint8_t> const &bytes) {
    setup.files.source->set(path, std::as_bytes(std::span(bytes.data(), bytes.size())));
  }

  void start() {
    setup.files.files.rescan();
    database->scan();
    pictures = std::make_unique<assets::AssetResources<TextureBinary>>(*database, setup.bus, textureDecoder());
    meshes = std::make_unique<assets::AssetResources<models::ModelBinary>>(*database, setup.bus, models::modelDecoder());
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
  std::unique_ptr<assets::AssetResources<models::ModelBinary>> meshes;
};

/** A one-triangle model whose buffer and picture are files beside it. */
void putModel(World &world, std::vector<std::uint8_t> const &png, std::vector<std::uint8_t> const &bin) {
  support::GltfParts parts = support::triangleParts();
  parts.meshes = R"([{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"material":0}]}])";
  parts.materials = R"([{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}])";
  parts.textures = R"([{"source":0}])";
  parts.images = R"([{"uri":"m.png"}])";
  parts.bufferUri = "m.bin";
  std::string const json = support::gltfJson(parts);
  world.put("models/m.gltf", std::vector<std::uint8_t>(json.begin(), json.end()));
  world.put("models/m.png", png);
  world.put("models/m.bin", bin);
}

} // namespace

TEST_CASE("a_picture_is_an_asset_that_reloads_when_it_or_its_sidecar_changes_and_keeps_the_last_good_one_when_broken") {
  World world;
  world.put("tex/a.png", flatPng(4, 200, 10));
  world.start();
  auto picture = world.pictures->acquire("tex/a.png");
  REQUIRE_MESSAGE(picture.isReady(), picture.error());
  CHECK(picture->mips == 3);
  CHECK(picture->width == 4);
  std::uint32_t const first = picture.version();
  std::uint8_t const firstRed = picture->bytes[0];

  world.put("tex/a.png", flatPng(4, 20, 10));
  world.frame();
  CHECK(picture.version() > first);
  CHECK(picture->bytes[0] != firstRed);

  // The sidecar is a dependency from the start, even when it was not there.
  std::uint32_t const second = picture.version();
  world.setup.files.set("tex/a.png.meta", R"({"mips": false})");
  world.frame();
  CHECK(picture.version() > second);
  CHECK(picture->mips == 1);

  std::uint32_t const third = picture.version();
  world.put("tex/a.png", std::vector<std::uint8_t>{1, 2, 3});
  world.frame();
  auto const info = world.database->info("tex/a.png");
  REQUIRE(info.has_value());
  CHECK(info->status == assets::Status::Failed);
  CHECK(contains(info->error, "tex/a.png"));
  CHECK(picture.isReady());
  CHECK(picture.version() == third);
  CHECK(picture->mips == 1);

  world.put("tex/a.png", flatPng(8, 20, 10));
  world.frame();
  CHECK(world.database->info("tex/a.png")->status == assets::Status::Ready);
  CHECK(picture->width == 8);
}

TEST_CASE("a_texture_array_is_chosen_over_a_plain_json_file_and_imports_again_when_a_tile_changes") {
  World world;
  world.put("blocks/a.png", flatPng(4, 200, 10));
  world.put("blocks/b.png", flatPng(4, 10, 200));
  world.setup.files.set("blocks/blocks.texarray.json", R"({"tiles": ["blocks/a.png", "blocks/b.png"], "srgb": false})");
  world.setup.files.set("blocks/plain.json", R"({"x": 1})");
  world.start();
  auto array = world.pictures->acquire("blocks/blocks.texarray.json");
  REQUIRE_MESSAGE(array.isReady(), array.error());
  CHECK(array->kind == TextureKind::Array2D);
  CHECK(array->layers == 2);
  CHECK(array->format == TextureFormat::R8G8B8A8Unorm);
  CHECK(array->filter == TextureFilter::Nearest);

  auto const dependents = world.database->dependentsOf("blocks/b.png");
  CHECK(dependents == std::vector<std::string>{"blocks/blocks.texarray.json"});

  std::uint32_t const first = array.version();
  std::uint8_t const layerOneRed = array->bytes[4 * 4 * 4];
  world.put("blocks/a.png", flatPng(4, 99, 10));
  world.frame();
  CHECK(array.version() > first);
  CHECK(array->bytes[0] == 99);
  CHECK(array->bytes[4 * 4 * 4] == layerOneRed);

  // A tile of another size breaks the array: the last good one stays and the reason names the tile.
  std::uint32_t const second = array.version();
  world.put("blocks/b.png", flatPng(8, 10, 200));
  world.frame();
  auto const info = world.database->info("blocks/blocks.texarray.json");
  REQUIRE(info.has_value());
  CHECK(info->status == assets::Status::Failed);
  CHECK(contains(info->error, "blocks/b.png"));
  CHECK(array.version() == second);
  CHECK(array->layers == 2);
}

TEST_CASE("a_model_is_an_asset_that_reloads_when_its_buffer_or_its_picture_changes_and_keeps_the_last_good_one_when_broken") {
  World world;
  putModel(world, flatPng(4, 200, 10), padded(support::triangleBin()));
  world.start();
  auto model = world.meshes->acquire("models/m.gltf");
  REQUIRE_MESSAGE(model.isReady(), model.error());
  REQUIRE(model->images.size() == 1);
  REQUIRE(model->meshes[0].primitives.size() == 1);
  CHECK(model->meshes[0].primitives[0].vertexCount == 3);

  // The files a model names are its dependencies; they are also assets of their own (the picture), and the model is what depends on them.
  CHECK(world.database->dependentsOf("models/m.png") == std::vector<std::string>{"models/m.gltf"});
  CHECK(world.database->dependentsOf("models/m.bin") == std::vector<std::string>{"models/m.gltf"});

  std::uint32_t const first = model.version();
  std::uint8_t const red = model->images[0].texture.bytes[0];
  world.put("models/m.png", flatPng(4, 20, 10));
  world.frame();
  CHECK(model.version() > first);
  CHECK(model->images[0].texture.bytes[0] != red);

  // A moved vertex in the buffer.
  std::uint32_t const second = model.version();
  support::BinBuffer moved;
  moved.floats({0, 0, 0, 5, 0, 0, 0, 1, 0});
  moved.floats({0, 0, 1, 0, 0, 1, 0, 0, 1});
  moved.floats({0, 0, 1, 0, 0, 1});
  moved.u16s({0, 1, 2});
  world.put("models/m.bin", padded(moved));
  world.frame();
  CHECK(model.version() > second);
  CHECK(model->meshes[0].primitives[0].boundsMax.x == 5.0f);

  // A buffer that is too short: the model fails, and the last good one stays.
  std::uint32_t const third = model.version();
  world.put("models/m.bin", std::vector<std::uint8_t>(20, 0));
  world.frame();
  auto const info = world.database->info("models/m.gltf");
  REQUIRE(info.has_value());
  CHECK(info->status == assets::Status::Failed);
  CHECK(contains(info->error, "models/m.gltf"));
  CHECK(model.isReady());
  CHECK(model.version() == third);
  CHECK(model->meshes[0].primitives[0].boundsMax.x == 5.0f);

  world.put("models/m.bin", padded(support::triangleBin()));
  world.frame();
  CHECK(world.database->info("models/m.gltf")->status == assets::Status::Ready);
  CHECK(model->meshes[0].primitives[0].boundsMax.x == 1.0f);
}

TEST_CASE("a_glb_is_imported_through_the_database_and_a_file_that_is_not_a_model_is_a_failed_asset_and_not_a_crash") {
  World world;
  world.put("models/t.glb", support::glb(support::gltfJson(support::triangleParts()), support::triangleBin().bytes));
  world.put("models/bad.glb", std::vector<std::uint8_t>(100, 0x7F));
  world.start();
  auto good = world.meshes->acquire("models/t.glb");
  REQUIRE_MESSAGE(good.isReady(), good.error());
  CHECK(good->nodes.size() == 1);
  auto bad = world.meshes->acquire("models/bad.glb");
  CHECK_FALSE(bad.isReady());
  CHECK(contains(bad.error(), "models/bad.glb"));
}
