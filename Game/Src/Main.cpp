#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <glm/glm.hpp>

#include "Benchmark.hpp"
#include "Biomes.hpp"
#include "Blocks.hpp"
#include "BuildController.hpp"
#include "CameraController.hpp"
#include "Content.hpp"
#include "Engine/CameraComponent.hpp"
#include "Engine/ChunkStreamer.hpp"
#include "Engine/Chunk.hpp"
#include "Engine/Engine.hpp"
#include "Engine/Entity.hpp"
#include "Engine/Input.hpp"
#include "Engine/Localization.hpp"
#include "Engine/MeshComponent.hpp"
#include "Engine/Texture.hpp"
#include "Engine/TransformComponent.hpp"
#include "Engine/World.hpp"
#include "LightingController.hpp"
#include "MainMenu.hpp"
#include "Objectives.hpp"
#include "ObjectivesWindow.hpp"
#include "Factory.hpp"
#include "FactoryDemo.hpp"
#include "Inventory.hpp"
#include "InventoryWindow.hpp"
#include "Props.hpp"
#include "WeatherController.hpp"
#include "SaveWindow.hpp"
#include "SettingsWindow.hpp"
#include "SettingsFile.hpp"
#include "Translations.hpp"
#include "WorldGenerator.hpp"

namespace {

/**
 * @brief How to set up the world, from the command line so the engine can be pushed to its limits:
 * `Game.exe [viewRadius [layers [meshesPerFrame [seed [msaaSamples]]]]]`.
 */
struct WorldConfig {
  /** @brief How many chunks around the camera are loaded, meshed and drawn. */
  int viewRadius = 24;
  /** @brief How many chunks tall the terrain is (the world is endless sideways). */
  int layers = 8;
  /**
   * @brief How many finished chunk meshes the engine may pick up per frame. (What keeps a frame short is the streaming budget in milliseconds:
   * this is only the most there can be when the meshes are cheap to pick up. At 64 it was this and not the budget that set how fast the world
   * loaded: a frame used 0.5 to 1.2 ms of its 2 ms budget, so the world took about 10 s to fill.)
   */
  uint32_t meshesPerFrame = 256;
  /** @brief Which world to generate. */
  uint32_t seed = 1337;
  /** @brief The most anti-aliasing samples per pixel (0: as many as the GPU has). */
  uint32_t msaaSamples = 0;
};

// What is on the command line, over `config`, which already has what the saved settings say.
WorldConfig parseWorldConfig(int argc, char **argv, WorldConfig config) {
  auto argument = [&](int index, int fallback, int minimum, int maximum) {
    return index < argc ? std::clamp(std::atoi(argv[index]), minimum, maximum) : fallback;
  };
  config.viewRadius = argument(1, config.viewRadius, 4, ChunkStreamer::MAX_VIEW_RADIUS);
  config.layers = argument(2, config.layers, 1, 16);
  config.meshesPerFrame = static_cast<uint32_t>(argument(3, static_cast<int>(config.meshesPerFrame), 1, 4096));
  config.seed = static_cast<uint32_t>(argument(4, static_cast<int>(config.seed), 0, INT_MAX));
  config.msaaSamples = static_cast<uint32_t>(argument(5, static_cast<int>(config.msaaSamples), 0, 64));
  return config;
}

} // namespace

int main(int argc, char **argv) {
  try {
    // The settings kept from the last run come first: the window's size and the anti-aliasing can only be chosen before the
    // engine exists, and the command line, if it says something, wins over them.
    SettingsFile settingsFile("settings.ini");
    EngineConfig engineConfig;
    Engine::applyStartupSettings(settingsFile.get(), engineConfig);
    // (GAME_HIDDEN: no window is shown, for taking pictures with GAME_SCREENSHOT while somebody else uses the screen.)
    engineConfig.windowVisible = std::getenv("GAME_HIDDEN") == nullptr;
    // (GAME_NO_RT: leave the GPU's ray tracing alone even if it has it, to see the game as it is on one without.)
    engineConfig.rayTracing = std::getenv("GAME_NO_RT") == nullptr;
    // (GAME_GPU=<name>: draw with that card for this run, a name as Settings > Graphics > Graphics card lists them; the setting is left as it is.)
    if (char const *gpu = std::getenv("GAME_GPU")) {
      engineConfig.gpuOverride = gpu;
    }
    WorldConfig savedConfig;
    savedConfig.viewRadius = std::clamp(settingsFile.get().getInt("graphics.viewDistance", savedConfig.viewRadius), 4,
                                        ChunkStreamer::MAX_VIEW_RADIUS);
    savedConfig.msaaSamples = engineConfig.msaaSamples;
    WorldConfig worldConfig = parseWorldConfig(argc, argv, savedConfig);
    std::cout << "World: seed " << worldConfig.seed << ", " << worldConfig.layers << " chunks tall, view distance "
              << worldConfig.viewRadius << " chunks, picking up " << worldConfig.meshesPerFrame
              << " meshes per frame\n";

    engineConfig.maxChunkMeshesPerFrame = worldConfig.meshesPerFrame;
    engineConfig.msaaSamples = worldConfig.msaaSamples;
    // The game's icon: a block of grass, drawn with the game's own tiles (copied next to the executable by the build).
    for (int size : {16, 24, 32, 48, 64, 128, 256}) {
      engineConfig.windowIcons.push_back("icons/icon-" + std::to_string(size) + ".png");
    }
    // The text of the menus in Spanish (English is what the code itself says); the language is chosen from settings.ini or from the system by the engine.
    registerTranslations();
    Engine engine(engineConfig);

    // Nearest magnification keeps the pixel art crisp when zoomed in; mipmaps smooth it when far away.
    // What the content folder adds (blocks.ini and the tiles they use: see Content.hpp) comes after the game's own tiles and blocks.
    Content content = loadContent("content");
    for (std::string const &problem : content.problems) {
      std::cerr << "Content: " << problem << '\n';
    }
    auto tiles = makeBlockTiles();
    tiles.insert(tiles.end(), content.tiles.begin(), content.tiles.end());
    auto texture = std::make_shared<Texture const>(engine.getDevice(), TILE_SIZE, TILE_SIZE, TILE_COUNT + content.tileCount(), tiles,
                                                   vk::Filter::eNearest);

    World &world = engine.getWorld();
    std::vector<BlockType> blockTypes = makeBlockTypes();
    addContentTypes(blockTypes, content);
    world.setBlockTypes(std::move(blockTypes));
    // The numbers the world's surfaces are lit by (a normal map, roughness and metalness for each tile: see makeBlockMaterials()).
    uint32_t const tileLayers = TILE_COUNT + content.tileCount();
    std::vector<uint8_t> const tileMaterials = makeBlockMaterials(tiles, tileLayers, content.tileMaterials);
    auto materialTexture = std::make_shared<Texture const>(engine.getDevice(), TILE_SIZE, TILE_SIZE, tileLayers, tileMaterials, vk::Filter::eNearest,
                                                           vk::Format::eR8G8B8A8Unorm);
    auto material = engine.getRenderer().createMaterial(texture, materialTexture);
    world.setMaterial(material);
    engine.getFarTerrain().setMaterial(material);

    // The terrain is never generated as a whole: the engine's chunk streamer asks this generator, on worker
    // threads, for the columns of chunks around the camera as it moves. Loading a save can change the seed.
    std::shared_ptr<WorldGenerator const> generator;
    auto useGenerator = [&](uint32_t seed, int layers) {
      worldConfig.seed = seed;
      worldConfig.layers = layers;
      generator = std::make_shared<WorldGenerator const>(seed, layers * CHUNK_SIZE);
      // The grass and the sand take the colors of the land, which the generator knows (smooth over the ground and the borders of biomes).
      world.setLandTint([generator = generator](int x, int y) { return generator->landTints(x, y); });
      engine.getStreamer().setGenerator(
          [generator = generator, layers](glm::ivec2 column) { return generator->generateColumn(column, layers); },
          layers);
      // Beyond the chunks the terrain is coarse tiles, made from the same noise; they are painted with the plain
      // white tile, so that their color is the vertex color.
      engine.getFarTerrain().setSampler(
          [generator = generator](int x, int y) { return generator->sampleFar(x, y); }, TILE_OUTLINE);
    };
    useGenerator(worldConfig.seed, worldConfig.layers);
    engine.getStreamer().setViewRadius(worldConfig.viewRadius);

    // Overhead view: starts above and in front of the origin, looking down at it; the controller then moves it
    // from keyboard and scroll input. It can zoom out as far as the world is loaded around it.
    Entity *cameraEntity = engine.createEntity("Camera");
    cameraEntity->addComponent<TransformComponent>();
    auto *camera = cameraEntity->addComponent<CameraComponent>();
    camera->setUp({0.0f, 0.0f, 1.0f});
    auto *cameraController = cameraEntity->addComponent<CameraController>(
        engine, glm::vec3(0.0f, 0.0f, static_cast<float>(generator->getSeaLevel())),
        static_cast<float>(engine.getStreamer().getViewRadius() * CHUNK_SIZE));
    engine.setActiveCamera(camera);
    // With the far terrain beyond the chunks there is something to see from further out than the chunks reach; the
    // camera's far plane (three times how far it can zoom out) has to reach past the far terrain's edge.
    auto worldExtent = [&] {
      return std::max(static_cast<float>(engine.getStreamer().getViewRadius() * CHUNK_SIZE),
                      FarTerrain::REACH * 0.35f);
    };
    cameraController->setWorldExtent(worldExtent());

    // Breaking and placing blocks. The outline is an ordinary entity that the controller shows around the
    // block under the cursor.
    Entity *outline = engine.createEntity("Block outline");
    outline->addComponent<TransformComponent>();
    outline->addComponent<MeshComponent>(engine.getRenderer().createMesh(makeBlockOutline(TILE_OUTLINE)), material);
    outline->getComponent<MeshComponent>()->setCastsShadow(false);
    outline->setActive(false);

    // The models of the content folder go to the GPU, and can then be put anywhere. (Their pictures are not needed in memory after that.)
    Props props;
    for (ContentModel const &model : content.models) {
      try {
        props.addKind({model.id, model.name, engine.getRenderer().createModel(model.data), model.scale, model.placeable, model.machine, model.light});
      } catch (std::exception const &failure) {
        std::cerr << "Content: models/" << model.id << ": " << failure.what() << '\n';
      }
    }
    content.models.clear();
    content.models.shrink_to_fit();
    // The items of a recipe have to be models of the folder with role = item, or the machine would do nothing.
    for (PropKind const &kind : props.getKinds()) {
      if (kind.machine.role != Role::Machine) {
        continue;
      }
      for (std::vector<RecipeTerm> const *terms : {&kind.machine.recipe.inputs, &kind.machine.recipe.outputs}) {
        for (RecipeTerm const &term : *terms) {
          std::optional<uint32_t> item = props.findKind(term.item);
          if (!item || props.getKinds()[*item].machine.role != Role::Item) {
            std::cerr << "Content: models/" << kind.id << ": its recipe uses \"" << term.item << "\", which is not a model with role = item\n";
          }
        }
      }
      for (MineTerm const &term : kind.machine.mines) {
        std::optional<uint32_t> item = props.findKind(term.item);
        if (!item || props.getKinds()[*item].machine.role != Role::Item) {
          std::cerr << "Content: models/" << kind.id << ": it digs \"" << term.block << "\" for \"" << term.item << "\", which is not a model with role = item\n";
        }
      }
      if (!kind.machine.fuel.empty()) {
        std::optional<uint32_t> item = props.findKind(kind.machine.fuel);
        if (!item || props.getKinds()[*item].machine.role != Role::Item) {
          std::cerr << "Content: models/" << kind.id << ": its fuel is \"" << kind.machine.fuel << "\", which is not a model with role = item\n";
        }
      }
    }
    // The items an input takes, and an output lets out, have to be models with role = item.
    for (PropKind const &kind : props.getKinds()) {
      for (bool output : {false, true}) {
        for (std::vector<std::string> const &names : (output ? kind.machine.gives : kind.machine.takes)) {
          for (std::string const &name : names) {
            std::optional<uint32_t> item = props.findKind(name);
            if (!item || props.getKinds()[*item].machine.role != Role::Item) {
              std::cerr << "Content: models/" << kind.id << ": one of its " << (output ? "outputs gives \"" : "inputs takes \"") << name << "\", which is not a model with role = item\n";
            }
          }
        }
      }
    }
    // The items of a cost have to be models with role = item, or the model would be placed for nothing.
    for (PropKind const &kind : props.getKinds()) {
      for (RecipeTerm const &term : kind.machine.cost) {
        std::optional<uint32_t> item = props.findKind(term.item);
        if (!item || props.getKinds()[*item].machine.role != Role::Item) {
          std::cerr << "Content: models/" << kind.id << ": it costs \"" << term.item << "\", which is not a model with role = item\n";
        }
      }
    }
    // What the models that have a role do together (belts, machines, chests): stepped at the engine's fixed rate.
    Factory factory(props);
    engine.addTickSystem([&factory](uint64_t, float seconds) { factory.step(seconds); });
    // What the player carries, and the windows to take items out of chests and machines and put some in.
    Inventory inventory;
    InventoryWindow inventoryWindow(props, factory, inventory);

    // Something to build toward (goals.ini): items delivered to depots, which are chests that use up what comes to them, and what is given for them.
    Objectives objectives;
    {
      std::vector<Goal> goals;
      for (ContentGoal const &goal : content.goals) {
        goals.push_back(Goal{goal.id, goal.title, goal.text, goal.deliver, goal.reward});
      }
      objectives.setGoals(std::move(goals));
    }
    objectives.setRewardHandler([&props, &inventory](std::string const &item, unsigned count) {
      if (std::optional<uint32_t> kind = props.findKind(item)) {
        inventory.add(*kind, count);
      }
    });
    factory.setDeliveryHandler([&props, &objectives](uint32_t kind) {
      if (kind < props.getKinds().size()) {
        objectives.deliver(props.getKinds()[kind].id);
      }
    });
    engine.addTickSystem([&objectives](uint64_t, float) { objectives.update(); });
    ObjectivesWindow objectivesWindow(objectives, [&props](std::string const &id) {
      std::optional<uint32_t> kind = props.findKind(id);
      return kind ? std::string(tr(props.getKinds()[*kind].name.c_str())) : id;
    });

    Entity *builder = engine.createEntity("Builder");
    auto *buildController = builder->addComponent<BuildController>(
        engine, outline,
        std::vector<BuildController::Choice>{
            {STONE, "Stone"},
            {DIRT, "Dirt"},
            {GRASS, "Grass"},
            {SAND, "Sand"},
            {GLASS, "Glass"},
            {WATER, "Water"},
            {SNOW, "Snow"},
            {LOG, "Log"},
            {LEAVES, "Leaves"},
            {IRON_ORE, "Iron ore"},
            {COPPER_ORE, "Copper ore"},
            {COAL_ORE, "Coal"},
            {GRAVEL, "Gravel"},
            {SANDSTONE, "Sandstone"},
            {TERRACOTTA_ORANGE, "Terracotta (orange)"},
            {TERRACOTTA_WHITE, "Terracotta (white)"},
            {TERRACOTTA_YELLOW, "Terracotta (yellow)"},
            {TERRACOTTA_BROWN, "Terracotta (brown)"},
            {TERRACOTTA_RED, "Terracotta (red)"},
            {ICE, "Ice"},
            {MUD, "Mud"},
            {PODZOL, "Podzol"},
            {CACTUS, "Cactus"},
            {BIRCH_LOG, "Birch log"},
            {BIRCH_LEAVES, "Birch leaves"},
            {SPRUCE_LOG, "Spruce log"},
            {SPRUCE_LEAVES, "Spruce leaves"},
            {ACACIA_LOG, "Acacia log"},
            {ACACIA_LEAVES, "Acacia leaves"},
            {JUNGLE_LOG, "Jungle log"},
            {JUNGLE_LEAVES, "Jungle leaves"},
            {DARK_LOG, "Dark oak log"},
            {DARK_LEAVES, "Dark oak leaves"},
            {TALL_GRASS, "Tall grass"},
            {FERN, "Fern"},
            {DEAD_BUSH, "Dead bush"},
            {FLOWER_RED, "Red flower"},
            {FLOWER_YELLOW, "Yellow flower"},
            {FLOWER_BLUE, "Blue flower"},
            {FLOWER_WHITE, "White flower"}},
        cameraController->getReach());
    // The blocks of the content folder follow the game's own.
    for (ContentBlock const &block : content.blocks) {
      if (block.placeable) {
        buildController->addChoice({block.id, block.name});
      }
    }
    if (!content.blocks.empty() || !props.getKinds().empty() || !content.problems.empty()) {
      std::cout << "Content: " << content.blocks.size() << " blocks, " << content.tileCount() << " tiles, " << props.getKinds().size()
                << " models, " << content.problems.size() << " problems\n";
    }
    // The machines that dig reach the world's blocks, by the names of the Build menu ("Iron ore" is iron_ore; the content folder's blocks have theirs too).
    {
      Factory::Ground ground;
      ground.get = [&engine](glm::ivec3 const &at) { return engine.getWorld().getBlock(at); };
      ground.set = [&engine](glm::ivec3 const &at, BlockId id) { engine.getWorld().setBlock(at, id); };
      auto nameOf = [](std::string name) {
        for (char &c : name) {
          c = c == ' ' ? '_' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        return name;
      };
      for (BuildController::Choice const &choice : buildController->getChoices()) {
        ground.blocks[nameOf(choice.name)] = choice.block;
      }
      for (ContentBlock const &block : content.blocks) {
        ground.blocks[nameOf(block.name)] = block.id;
      }
      ground.blocks["iron_ore"] = IRON_ORE;
      ground.blocks["copper_ore"] = COPPER_ORE;
      ground.blocks["coal_ore"] = COAL_ORE;
      for (PropKind const &kind : props.getKinds()) {
        for (MineTerm const &term : kind.machine.mines) {
          if (!ground.blocks.contains(term.block)) {
            std::cerr << "Content: models/" << kind.id << ": it digs \"" << term.block << "\", which is not a block\n";
          }
        }
      }
      factory.setGround(std::move(ground));
    }
    buildController->setProps(&props);
    buildController->setFactory(&factory);
    buildController->setInventoryWindow(&inventoryWindow);
    // What the cursor points at is named after the biome it is in.
    buildController->setPlaceNamer(
        [&generator](glm::ivec3 block) { return std::string(tr(biomeInfo(generator->biomeAt(block.x, block.y)).name)); });

    // The sun, ambient light and sky follow a time of day that can be set by hand or left to cycle.
    Entity *sky = engine.createEntity("Lighting");
    auto *lightingController = sky->addComponent<LightingController>(engine.getRenderer());
    lightingController->setLookToward([cameraController](glm::vec3 direction) { cameraController->lookToward(direction); });

    // The weather where the camera looks, which follows the climate of the place (the generator knows it).
    Entity *weatherEntity = engine.createEntity("Weather");
    auto *weatherController = weatherEntity->addComponent<WeatherController>(engine.getRenderer(), *lightingController, *camera);
    weatherController->setClimate([&generator](float x, float y) {
      WorldGenerator::ColumnDescription const place =
          generator->describe(static_cast<int>(std::floor(x)), static_cast<int>(std::floor(y)));
      return WeatherController::Climate{.heat = place.heat,
                                        .moisture = place.moisture,
                                        .ground = place.height,
                                        .seaLevel = static_cast<float>(generator->getSeaLevel())};
    });

    // How far the world is loaded around the camera also decides how far the camera can zoom out and see.
    auto setViewDistance = [&](int chunks) {
      engine.getStreamer().setViewRadius(chunks);
      cameraController->setWorldExtent(worldExtent());
      buildController->setReach(cameraController->getReach());
    };

    // Saving and loading: the engine saves the modified chunks and the simulation clock; this is the game's part.
    // A save holds the seed rather than the terrain, so loading brings the generator back to what it was.
    engine.addSaveSection(
        "GAME", 2,
        [&worldConfig, &engine, buildController, lightingController, cameraController](BinaryWriter &out) {
          out.writeU32(worldConfig.seed);
          out.writeI32(worldConfig.layers);
          out.writeU32(WORLD_GENERATOR_VERSION);
          out.writeI32(engine.getStreamer().getViewRadius());
          cameraController->writeState(out);
          lightingController->writeState(out);
          buildController->writeState(out);
        },
        [&](BinaryReader &in, uint32_t version) {
          if (version != 1 && version != 2) {
            throw std::runtime_error("the saved game data has an unknown format!");
          }
          uint32_t seed = in.readU32();
          int layers = 0;
          int viewRadius = 0;
          uint32_t generatorVersion = 0;
          if (version == 1) {
            in.readI32(); // the size of the fixed-size world of the time
            layers = in.readI32();
          } else {
            layers = in.readI32();
            generatorVersion = in.readU32();
            viewRadius = in.readI32();
          }
          cameraController->readState(in);
          lightingController->readState(in);
          buildController->readState(in);
          props.clear(); // (the models follow in their own section, if the save has one)
          inventory.clear(); // (and so does what the player carries)
          objectives.clear(); // (and what was delivered)

          // The chunks in the save are only the ones that were changed; the terrain around them is generated again,
          // so if the generator makes a different terrain now, the two won't fit together.
          if (generatorVersion != WORLD_GENERATOR_VERSION) {
            std::cerr << "Warning: this save was made with an older world generator (version " << generatorVersion
                      << ", now " << WORLD_GENERATOR_VERSION
                      << "): the terrain around your changes will not match" << std::endl;
          }
          useGenerator(seed, std::clamp(layers, 1, 16));
          if (viewRadius > 0) {
            setViewDistance(viewRadius);
          }
        });

    // The things put anywhere (see Props), in a section of their own so that saves from before them still load.
    engine.addSaveSection(
        "PROP", Props::SAVE_VERSION, [&props](BinaryWriter &out) { props.write(out); },
        [&props](BinaryReader &in, uint32_t version) { props.read(in, version); });
    // What the machines among them hold (the items on the belts, a miner's timer, what the chests keep), after the models themselves.
    engine.addSaveSection(
        "FACT", Factory::SAVE_VERSION, [&factory](BinaryWriter &out) { factory.write(out); },
        [&factory](BinaryReader &in, uint32_t version) { factory.read(in, version); });

    engine.addSaveSection(
        "INVT", Inventory::SAVE_VERSION, [&inventory, &props](BinaryWriter &out) { inventory.write(out, props); },
        [&inventory, &props](BinaryReader &in, uint32_t version) { inventory.read(in, version, props); });
    engine.addSaveSection(
        "GOAL", Objectives::SAVE_VERSION, [&objectives](BinaryWriter &out) { objectives.write(out); },
        [&objectives](BinaryReader &in, uint32_t version) { objectives.read(in, version); });

    // A new world: another random seed (small enough to be given on the command line again), and the camera back at
    // the start. The engine throws the old chunks away at the start of the next frame and then calls the lambda.
    auto startNewWorld = [&] {
      engine.requestNewWorld([&] {
        uint32_t seed = std::random_device{}() & static_cast<uint32_t>(INT_MAX);
        useGenerator(seed, worldConfig.layers);
        props.clear();
        inventory.clear();
        objectives.clear();
        cameraController->jumpTo(glm::vec3(0.0f, 0.0f, static_cast<float>(generator->getSeaLevel())));
        std::cout << "New world: seed " << seed << std::endl;
      });
    };

    // The factory demo (see FactoryDemo.cpp): flat ground and a small plant working on it, centered where the camera looks.
    auto buildFactoryDemo = [&](bool moveCamera, glm::ivec2 const &shift = glm::ivec2(0)) {
      World &world = engine.getWorld();
      glm::vec3 const focus = cameraController->getFocus();
      glm::ivec2 const middle = glm::ivec2(static_cast<int>(std::floor(focus.x)), static_cast<int>(std::floor(focus.y))) + shift;
      glm::ivec2 const origin = middle - (FACTORY_DEMO_LOW + FACTORY_DEMO_HIGH) / 2;
      auto solid = [&world](BlockId id) {
        BlockType const *type = world.getBlockType(id);
        return id != BLOCK_AIR && type && !type->fluid && !type->plant;
      };
      // The top of the platform is the ground at its middle (looked for around the height the camera stands at), and never under the water.
      int top = static_cast<int>(std::floor(focus.z)) - 1;
      for (int z = static_cast<int>(std::floor(focus.z)) + 3; z >= static_cast<int>(std::floor(focus.z)) - 8; --z) {
        if (solid(world.getBlock(glm::ivec3(middle.x, middle.y, z)))) {
          top = z;
          break;
        }
      }
      top = std::max(top, generator->getSeaLevel());
      DemoGround ground{[&world](glm::ivec3 const &at) { return world.getBlock(at); }, [&world](glm::ivec3 const &at, BlockId id) { world.setBlock(at, id); }, solid};
      prepareFactoryDemoGround(ground, origin, top);
      int const placed = placeFactoryDemo(props, factory, inventory, origin, top);
      if (moveCamera) {
        cameraController->setView(26.0f, glm::radians(50.0f));
      }
      std::cout << "Factory demo: " << placed << " models on a platform at " << origin.x << ", " << origin.y << ", height " << top << std::endl;
    };

    auto placeFactoryDemoHere = [&buildFactoryDemo] { buildFactoryDemo(true); };

    // Every option lives in the menu bar along the top; the list of saves is the one window, opened from its File menu.
    SaveWindow saveWindow(engine);
    SettingsWindow settingsWindow(engine, *cameraController, *lightingController, setViewDistance);
    MainMenu mainMenu(engine, worldConfig.seed, *buildController, *cameraController, *lightingController, *weatherController, saveWindow, settingsWindow,
                      setViewDistance, startNewWorld, placeFactoryDemoHere);
    // The settings kept from the last run are put back now that everything they are about exists; from here on the file is
    // kept up to date as they change (checked once a second, from the GUI function, which runs every frame).
    engine.loadSettings(settingsFile.get());
    // (A run that is measured, photographed or played by a script goes flat out whichever window is in front.)
    if (std::getenv("GAME_BENCHMARK") != nullptr || std::getenv("GAME_SCREENSHOT") != nullptr || std::getenv("GAME_HIDDEN") != nullptr ||
        std::getenv("GAME_TEST_CHANGES") != nullptr) {
      engine.setBackgroundThrottleAllowed(false);
    }
    lightingController->loadSettings(settingsFile.get());
    weatherController->loadSettings(settingsFile.get());
    cameraController->loadSettings(settingsFile.get());
    settingsFile.setCollector([&engine, lightingController, weatherController, cameraController](Settings &out) {
      engine.saveSettings(out);
      lightingController->saveSettings(out);
      weatherController->saveSettings(out);
      cameraController->saveSettings(out);
      out.setInt("graphics.viewDistance", engine.getStreamer().getViewRadius());
    });
    // (GAME_TEST_CHANGES=1: the settings that take effect while the game runs are changed one after the other, a second apart, as the settings window does: the
    // anti-aliasing, the shadow map's size, the texture filtering, the traced shadows on and off, the window's borders. For finding out in a build with the validation layers
    // whether what is made again between frames is made right.)
    // (GAME_TEST_CHANGES=hdr runs only the HDR output mode's steps (19 on), =1 only the first 18, anything else both.)
    if (char const *testChanges = std::getenv("GAME_TEST_CHANGES")) {
      std::string const testMode = testChanges;
      int const firstStep = testMode == "hdr" ? 19 : 0;
      int const lastStep = testMode == "1" ? 18 : 29;
      auto clock = std::make_shared<float>(0.0f);
      auto step = std::make_shared<int>(firstStep);
      engine.addTickSystem([clock, step, lastStep, firstStep, &engine](uint64_t, float seconds) {
        *clock += seconds;
        if (*step > lastStep || *clock < 3.0f + static_cast<float>(*step - firstStep)) {
          return;
        }
        Renderer &renderer = engine.getRenderer();
        RayTracingOptions rays = renderer.getRayTracing();
        switch ((*step)++) {
        case 0: engine.setRequestedMsaaSamples(4); break;
        case 1: engine.setShadowMapSize(2048); break;
        case 2: engine.setAnisotropy(4.0f); break;
        case 3: rays.shadows = true; renderer.setRayTracing(rays); break;
        case 4: engine.setRequestedMsaaSamples(2); break;
        case 5: engine.setRequestedMsaaSamples(8); break;
        case 6: rays.shadows = false; renderer.setRayTracing(rays); break;
        case 7: engine.setShadowMapSize(4096); break;
        case 8: engine.setAnisotropy(16.0f); break;
        case 9: engine.requestWindowMode(WindowMode::Borderless, DisplayMode{}); break;
        case 10: engine.requestWindowMode(WindowMode::Windowed, DisplayMode{1600, 900, 0}); break;
        case 11: engine.setRenderScale(0.6f); break;
        case 12: engine.setRequestedMsaaSamples(4); break;
        case 13: engine.requestWindowMode(WindowMode::Windowed, DisplayMode{1280, 720, 0}); break;
        case 14: engine.setRenderScale(1.0f); break;
        case 15: rays.reflections = true; renderer.setRayTracing(rays); break;
        case 16: rays.reflections = true; rays.shadows = true; renderer.setRayTracing(rays); break;
        case 17: rays.shadows = false; renderer.setRayTracing(rays); break;
        case 18: rays.reflections = false; renderer.setRayTracing(rays); break;
        // The HDR output mode (where the monitor is in HDR mode): on, with each upscaler, through a change of window and of the pipelines, and off again.
        case 19: renderer.setHdrRequested(true); break;
        case 20: engine.setRenderScale(0.67f); engine.setUpscaleMode(UpscaleMode::Fsr1); break;
        case 21: engine.setUpscaleMode(UpscaleMode::Taau); break;
        case 22: engine.requestWindowMode(WindowMode::Borderless, DisplayMode{}); break;
        case 23: engine.requestWindowMode(WindowMode::Windowed, DisplayMode{1600, 900, 0}); break;
        case 24: rays.shadows = true; rays.reflections = true; renderer.setRayTracing(rays); break;
        case 25: engine.setUpscaleMode(UpscaleMode::Dlss); break;
        case 26: renderer.setHdrRequested(false); break;
        case 27: engine.setUpscaleMode(UpscaleMode::Bilinear); engine.setRenderScale(1.0f); break;
        case 28: renderer.setHdrRequested(true); break;
        case 29: renderer.setHdrRequested(false); break;
        default: break;
        }
        std::cout << "Test change " << *step - 1 << std::endl;
      });
    }
    // (GAME_SHOW_SETTINGS=Graphics: the settings window is open on that tab at the start, for pictures of it.)
    if (char const *tab = std::getenv("GAME_SHOW_SETTINGS")) {
      settingsWindow.showTab(tab);
    }
    // (GAME_SHOW_WINDOWS=inventory,save: those windows are open at the start, for pictures of them.)
    if (char const *shown = std::getenv("GAME_SHOW_WINDOWS")) {
      std::string const list = shown;
      inventoryWindow.visible() = list.find("inventory") != std::string::npos;
      objectivesWindow.visible() = list.find("objectives") != std::string::npos;
      saveWindow.visible() = list.find("save") != std::string::npos;
    }
    mainMenu.setOnObjectives([&objectivesWindow] { objectivesWindow.toggle(); });
    engine.setGuiFunction([&engine, &mainMenu, &saveWindow, &settingsWindow, &inventoryWindow, &objectivesWindow, &settingsFile] {
      if (engine.getInput().wasActionPressed(Action::Settings)) {
        settingsWindow.visible() = !settingsWindow.visible();
      }
      if (engine.getInput().wasActionPressed(Action::Objectives)) {
        objectivesWindow.toggle();
      }
      mainMenu.drawGui();
      saveWindow.drawGui();
      settingsWindow.drawGui();
      inventoryWindow.drawGui();
      objectivesWindow.drawGui();
      settingsFile.update();
    });

    // Pictures of the game without anyone at the controls: with GAME_SCREENSHOT=file.png the game saves a picture (no menus in it, unless GAME_SCREENSHOT_UI is set) after
    // GAME_SCREENSHOT_AT seconds of game time (20) and quits. GAME_FACTORY_DEMO builds the factory demo where the camera looks six seconds before that (GAME_FACTORY_DEMO=60:
    // sixty), and with
    // GAME_BENCHMARK_POSE (and GAME_BENCHMARK=3, which gives it the time) the camera is put where the picture is to be taken from; GAME_HIDDEN shows no window.
    if (char const *screenshotFile = std::getenv("GAME_SCREENSHOT")) {
      struct Shot {
        std::string file;
        float at = 20.0f;
        float elapsed = 0.0f;
        bool demo = false;
        float demoLead = 6.0f; // how long before the picture the demo is built (GAME_FACTORY_DEMO=60: a minute, for what it makes to have come to a depot)
        bool ui = false;
        bool demoPlaced = false;
        bool requested = false;
        // GAME_SCREENSHOT_POSE="x,y,z,distance,pitch,yaw" (as GAME_BENCHMARK_POSE) puts the camera there three seconds before the picture, after the demo is built.
        bool posed = false;
        bool poseApplied = false;
        float pose[6] = {0, 0, 0, 20, 45, 0};
      };
      auto shot = std::make_shared<Shot>();
      shot->file = screenshotFile;
      if (char const *at = std::getenv("GAME_SCREENSHOT_AT")) {
        shot->at = std::max(static_cast<float>(std::atof(at)), 1.0f);
      }
      if (char const *pose = std::getenv("GAME_SCREENSHOT_POSE")) {
        shot->posed = std::sscanf(pose, "%f,%f,%f,%f,%f,%f", &shot->pose[0], &shot->pose[1], &shot->pose[2], &shot->pose[3], &shot->pose[4], &shot->pose[5]) == 6;
      }
      shot->demo = std::getenv("GAME_FACTORY_DEMO") != nullptr;
      if (shot->demo) {
        shot->demoLead = std::max(6.0f, static_cast<float>(std::atof(std::getenv("GAME_FACTORY_DEMO"))));
      }
      shot->ui = std::getenv("GAME_SCREENSHOT_UI") != nullptr;
      engine.addTickSystem([shot, &engine, &buildFactoryDemo, cameraController](uint64_t, float seconds) {
        shot->elapsed += seconds;
        if (shot->posed && !shot->poseApplied && shot->elapsed >= shot->at - 3.0f) {
          shot->poseApplied = true;
          cameraController->setFollowTerrain(false);
          cameraController->jumpTo(glm::vec3(shot->pose[0], shot->pose[1], shot->pose[2]));
          cameraController->setView(shot->pose[3], glm::radians(shot->pose[4]));
          cameraController->setYaw(glm::radians(shot->pose[5]));
        }
        if (shot->demo && !shot->demoPlaced && shot->elapsed >= shot->at - shot->demoLead) {
          shot->demoPlaced = true;
          buildFactoryDemo(false); // (the camera stays where GAME_BENCHMARK_POSE put it)
        }
        if (!shot->requested && shot->elapsed >= shot->at) {
          shot->requested = true;
          engine.getRenderer().requestScreenshot(shot->file, shot->ui);
        } else if (shot->requested && !engine.getRenderer().isScreenshotPending()) {
          engine.requestQuit();
        }
      });
    }

    // GAME_FACTORY_DEMO without a picture to take: the demo is built after six seconds, where the camera looks (for runs that measure the game with machines in it).
    if (std::getenv("GAME_FACTORY_DEMO") != nullptr && std::getenv("GAME_SCREENSHOT") == nullptr) {
      auto elapsed = std::make_shared<float>(0.0f);
      engine.addTickSystem([elapsed, &buildFactoryDemo](uint64_t, float seconds) {
        if (*elapsed < 6.0f && (*elapsed += seconds) >= 6.0f) {
          buildFactoryDemo(false);
          // GAME_FACTORY_DEMO_COPIES=36: that many more of it around the first, in a square 40 blocks apart (a big base, for runs that measure what it costs).
          if (char const *copies = std::getenv("GAME_FACTORY_DEMO_COPIES")) {
            int const count = std::atoi(copies);
            int const side = std::max(1, static_cast<int>(std::ceil(std::sqrt(static_cast<float>(std::max(count, 1))))));
            for (int i = 0; i < count; ++i) {
              glm::ivec2 const shift((i % side - side / 2) * 40, (i / side - side / 2) * 40);
              if (shift != glm::ivec2(0)) {
                buildFactoryDemo(false, shift);
              }
            }
          }
        }
      });
    }

    // GAME_TEST_JUMPS="seconds,x,y;seconds,x,y": the camera is put at those places (where the ground is) when that much game time has passed, to try what the streaming does when
    // the focus jumps a long way (columns are given up and asked for far from each other).
    if (char const *jumps = std::getenv("GAME_TEST_JUMPS")) {
      struct Jump {
        float seconds;
        float x;
        float y;
      };
      auto list = std::make_shared<std::vector<Jump>>();
      std::string text = jumps;
      std::size_t from = 0;
      while (from < text.size()) {
        std::size_t const end = std::min(text.find(';', from), text.size());
        Jump jump{};
        if (std::sscanf(text.substr(from, end - from).c_str(), "%f,%f,%f", &jump.seconds, &jump.x, &jump.y) == 3) {
          list->push_back(jump);
        }
        from = end + 1;
      }
      auto elapsed = std::make_shared<float>(0.0f);
      auto next = std::make_shared<std::size_t>(0);
      engine.addTickSystem([list, elapsed, next, cameraController, &generator](uint64_t, float seconds) {
        *elapsed += seconds;
        if (*next < list->size() && *elapsed >= (*list)[*next].seconds) {
          Jump const &jump = (*list)[(*next)++];
          cameraController->jumpTo(glm::vec3(jump.x, jump.y, static_cast<float>(generator->getSeaLevel())));
          std::cout << "Test jump to " << jump.x << ", " << jump.y << " at " << *elapsed << " s" << std::endl;
        }
      });
    }

    // With GAME_BENCHMARK set the camera flies a fixed route by itself, recording the performance log, and the game quits at the end.
    if (char const *benchmarkScale = std::getenv("GAME_BENCHMARK")) {
      float scale = static_cast<float>(std::atof(benchmarkScale));
      auto benchmark = std::make_shared<Benchmark>(engine, *cameraController, scale > 0.0f ? scale : 1.0f);
      engine.addTickSystem([benchmark](uint64_t, float seconds) { benchmark->tick(seconds); });
    }

    engine.run();
    settingsFile.flush();
  } catch (std::exception const &e) {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
