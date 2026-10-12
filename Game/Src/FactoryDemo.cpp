#include "FactoryDemo.hpp"

#include <algorithm>
#include <cmath>
#include <string_view>

#include "Blocks.hpp"

namespace {

// How far below the platform's top it is filled to reach the ground (a deeper pit is left with a hole under the platform's edge), and how high above it is cleared.
constexpr int MAX_FILL = 24;
constexpr int CLEAR_HEIGHT = 10;
// The platform is at least this many blocks thick, whatever is under it, and a patch of ore this many layers deep (and three blocks wide) is under each miner.
constexpr int MIN_THICKNESS = 4;
constexpr int PATCH_DEPTH = 3;

} // namespace

std::vector<DemoPiece> const &factoryDemoPieces() {
  static std::vector<DemoPiece> const pieces = {
      // Three miners, one in line with a merger and the two others coming in from its sides.
      {"miner", 0, 0, 0},
      {"belt", 1, 0, 0},
      {"belt", 2, 0, 0},
      {"merger", 3, 0, 0},
      {"miner", 3, 3, -90},
      {"belt", 3, 2, -90},
      {"belt", 3, 1, -90},
      {"miner", 3, -3, 90},
      {"belt", 3, -2, 90},
      {"belt", 3, -1, 90},
      // From there, a splitter: the ore goes on in front (to the last merger), and to the left and to the right, where it turns and is smelted. Each smelter burns coal,
      // which a miner on a patch of coal (north of one, south of the other) brings to the hatch in its side.
      {"belt", 4, 0, 0},
      {"belt", 5, 0, 0},
      {"splitter", 6, 0, 0},
      {"belt", 7, 0, 0},
      {"belt", 8, 0, 0},
      {"belt", 6, 1, 90},
      {"belt_right", 6, 2, 90},
      {"smelter", 7, 2, 0},
      {"belt", 8, 2, 0},
      {"belt_right", 9, 2, 0},
      {"belt", 9, 1, -90},
      {"miner", 7, 5, -90, nullptr, 0, "coal_ore"},
      {"belt", 7, 4, -90},
      {"belt", 7, 3, -90},
      {"belt", 6, -1, -90},
      {"belt_left", 6, -2, -90},
      {"smelter", 7, -2, 0},
      {"belt", 8, -2, 0},
      {"belt_left", 9, -2, 0},
      {"belt", 9, -1, 90},
      {"miner", 7, -5, 90, nullptr, 0, "coal_ore"},
      {"belt", 7, -4, 90},
      {"belt", 7, -3, 90},
      // The ore that went straight on and the ingots of both smelters come together and go through a sorter: what was made goes out at its left into a depot (it counts
      // for the first objective), and the ore goes straight on into a chest.
      {"merger", 9, 0, 0},
      {"sorter", 10, 0, 0},
      {"chest", 11, 0, 0},
      {"belt", 10, 1, 90},
      {"depot", 10, 2, 90},
      // Apart: a chest that unloads the ore in it onto a belt to a smelter, a chest that unloads coal onto another to the hatch in its side, and a chest for what it makes. Open
      // them (right click) to take ore out or put some in by hand.
      {"unloader", -1, 6, 0, "ore_chunk", 60},
      {"belt", 0, 6, 0},
      {"smelter", 1, 6, 0},
      {"belt", 2, 6, 0},
      {"chest", 3, 6, 0},
      {"unloader", 1, 8, -90, "coal_chunk", 30},
      {"belt", 1, 7, -90},
      // A second line in the east that makes circuits: ingots go through a press to make gears, which come in at the back of the assembler; copper ingots go through a wire
      // drawer, and the wire comes in at its right (each input takes only its own item); the circuits end in a chest. The press, the wire drawer and the assembler (and
      // the miners) draw power: a coal generator next to them, fed coal from a chest by a belt, gives it to the ones within its reach, and two poles carry it to the
      // other miners.
      {"unloader", 4, 8, 0, "ingot", 40},
      {"belt", 5, 8, 0},
      {"press", 6, 8, 0},
      {"belt", 7, 8, 0},
      {"belt", 8, 8, 0},
      {"assembler", 9, 8, 0},
      {"unloader", 9, 4, 90, "copper_ingot", 40},
      {"belt", 9, 5, 90},
      {"wire_drawer", 9, 6, 90},
      {"belt", 9, 7, 90},
      {"belt", 10, 8, 0},
      {"chest", 11, 8, 0},
      {"unloader", 4, 6, 0, "coal_chunk", 60},
      {"belt", 5, 6, 0},
      {"belt", 6, 6, 0},
      {"generator", 7, 6, 0},
      {"pole", 5, 3, 0},
      {"pole", 5, -3, 0},
      // A bridge in the west: ingots go up a block on a belt, across the block that is the platform's higher end, and down again.
      {"unloader", -4, -4, 0, "ingot", 30},
      {"belt", -3, -4, 0},
      {"belt_up", -2, -4, 0},
      {"belt", -1, -4, 0, nullptr, 0, nullptr, 1.0f},
      {"belt_down", 0, -4, 0},
      {"belt", 1, -4, 0},
      {"chest", 2, -4, 0},
      // Things to look at.
      {"lamp", -2.5f, 1.5f, 0},
      {"lamp", 12.5f, 2.5f, 0},
      {"lamp", 12.5f, -2.5f, 0},
      {"lamp", 5.5f, 4.5f, 0},
      {"lamp", 5.5f, -4.5f, 0},
      {"crate", -3.2f, 3.2f, 20},
      {"crate", -2.2f, 4.4f, -15},
      {"crate", -3.4f, 4.6f, 40},
      {"copper_pipe", 10, -5, 0},
      {"copper_pipe", 11, -5, 0},
      {"copper_pipe", 12, -5, 0},
  };
  return pieces;
}

void prepareFactoryDemoGround(DemoGround const &ground, glm::ivec2 const &origin, int top) {
  for (int x = FACTORY_DEMO_LOW.x; x <= FACTORY_DEMO_HIGH.x; ++x) {
    for (int y = FACTORY_DEMO_LOW.y; y <= FACTORY_DEMO_HIGH.y; ++y) {
      bool const edge = x == FACTORY_DEMO_LOW.x || x == FACTORY_DEMO_HIGH.x || y == FACTORY_DEMO_LOW.y || y == FACTORY_DEMO_HIGH.y;
      BlockId const floor = edge ? GRAVEL : STONE;
      glm::ivec3 const column(origin.x + x, origin.y + y, 0);
      // Fill from the top down to the ground that is under it (the top block is always the platform's).
      for (int z = top; z >= std::max(0, top - MAX_FILL); --z) {
        glm::ivec3 const at(column.x, column.y, z);
        BlockId const id = ground.get(at);
        if (z < top - (MIN_THICKNESS - 1) && ground.solid(id)) {
          break;
        }
        if (id != floor) {
          ground.set(at, floor);
        }
      }
      // Clear what is above: hills, trees, plants, water.
      for (int z = top + 1; z <= top + CLEAR_HEIGHT; ++z) {
        glm::ivec3 const at(column.x, column.y, z);
        if (ground.get(at) != BLOCK_AIR) {
          ground.set(at, BLOCK_AIR);
        }
      }
    }
  }
  for (DemoPiece const &piece : factoryDemoPieces()) {
    int const centerX = origin.x + static_cast<int>(std::lround(piece.x));
    int const centerY = origin.y + static_cast<int>(std::lround(piece.y));
    // Under each miner, a patch of ore for it to dig (iron, unless the piece says what; what it digs is used up).
    if (std::string_view(piece.model) == "miner") {
      BlockId const ore = piece.patch && std::string_view(piece.patch) == "coal_ore" ? COAL_ORE : IRON_ORE;
      for (int dx = -1; dx <= 1; ++dx) {
        for (int dy = -1; dy <= 1; ++dy) {
          for (int depth = 0; depth < PATCH_DEPTH; ++depth) {
            ground.set(glm::ivec3(centerX + dx, centerY + dy, top - depth), ore);
          }
        }
      }
    }
    // Under what is raised, the blocks it stands on.
    for (int level = 1; level <= static_cast<int>(std::lround(piece.lift)); ++level) {
      ground.set(glm::ivec3(centerX, centerY, top + level), STONE);
    }
  }
}

int placeFactoryDemo(Props &props, Factory &factory, Inventory &inventory, glm::ivec2 const &origin, int top) {
  // What stood on the platform's ground is taken away (the other way round than the ground, which is made first): from the end, so that removing is safe.
  glm::vec2 const low = glm::vec2(origin + FACTORY_DEMO_LOW);
  glm::vec2 const high = glm::vec2(origin + FACTORY_DEMO_HIGH) + glm::vec2(1.0f);
  for (std::size_t i = props.size(); i-- > 0;) {
    Prop const &prop = props.all()[i];
    if (prop.position.x >= low.x && prop.position.x < high.x && prop.position.y >= low.y && prop.position.y < high.y) {
      for (auto const &[kind, count] : factory.takeAll(prop.id)) {
        inventory.add(kind, count);
      }
      props.remove(i);
    }
  }

  int placed = 0;
  for (DemoPiece const &piece : factoryDemoPieces()) {
    std::optional<uint32_t> kind = props.findKind(piece.model);
    if (!kind) {
      continue;
    }
    uint32_t const id = props.add({*kind,
                                   glm::vec3(static_cast<float>(origin.x) + 0.5f + piece.x, static_cast<float>(origin.y) + 0.5f + piece.y,
                                             static_cast<float>(top) + 1.0f + std::round(piece.lift)),
                                   glm::radians(piece.yaw), 1.0f});
    ++placed;
    if (piece.stockItem) {
      if (std::optional<uint32_t> item = props.findKind(piece.stockItem)) {
        factory.put(id, *item, piece.stockCount);
      }
    }
  }
  return placed;
}
