#include "BuildController.hpp"

#include <array>
#include <utility>

#include <glm/glm.hpp>
#include <imgui.h>

#include "Engine/Input.hpp"
#include "Engine/TransformComponent.hpp"

namespace {

// The bottom layer of blocks is the floor of the world: the engine treats the ground under it as solid
// and never draws faces looking down at it, so removing those blocks would leave holes to the void.
constexpr int FLOOR_Z = 0;

// The outline sticks out this far past the block, and its bars are this thick (in blocks).
constexpr float OUTLINE_MARGIN = 0.01f;
constexpr float OUTLINE_THICKNESS = 0.06f;
// The outline's corners are fractions of a block: units of 1/512 of one (the vertices hold up to about 32000 of them).
constexpr float OUTLINE_POSITION_UNIT = 512.0f;
constexpr glm::vec3 OUTLINE_COLOR = {1.0f, 0.9f, 0.2f};

// The corners of the six faces of a unit cube, counter-clockwise seen from outside (the same faces the chunk
// mesher builds, in the same order: +X, -X, +Y, -Y, +Z, -Z), and one texture corner per face corner.
const std::array<std::array<glm::vec3, 4>, 6> BOX_FACES = {{
    {{{1, 0, 0}, {1, 1, 0}, {1, 1, 1}, {1, 0, 1}}},
    {{{0, 1, 0}, {0, 0, 0}, {0, 0, 1}, {0, 1, 1}}},
    {{{1, 1, 0}, {0, 1, 0}, {0, 1, 1}, {1, 1, 1}}},
    {{{0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 1}}},
    {{{0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}}},
    {{{0, 1, 0}, {1, 1, 0}, {1, 0, 0}, {0, 0, 0}}},
}};
const std::array<glm::vec2, 4> BOX_UVS = {{{0.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 0.0f}, {0.0f, 0.0f}}};

void addBox(MeshData &mesh, glm::vec3 const &min, glm::vec3 const &max, uint32_t tile) {
  for (auto const &face : BOX_FACES) {
    auto base = static_cast<uint32_t>(mesh.vertices.size());
    for (std::size_t corner = 0; corner < 4; ++corner) {
      mesh.vertices.push_back(
          Vertex::make(min + face[corner] * (max - min), mesh.positionUnit, OUTLINE_COLOR, BOX_UVS[corner], tile));
    }
    for (uint32_t offset : {0u, 1u, 2u, 0u, 2u, 3u}) {
      mesh.indices.push_back(base + offset);
    }
  }
}

} // namespace

MeshData makeBlockOutline(uint32_t tile) {
  float low = -OUTLINE_MARGIN;
  float high = 1.0f + OUTLINE_MARGIN;

  MeshData mesh;
  mesh.positionUnit = OUTLINE_POSITION_UNIT;
  // One bar along each edge: for each axis the bar runs along, the four corners of the cube's cross section.
  for (int axis = 0; axis < 3; ++axis) {
    int u = (axis + 1) % 3;
    int v = (axis + 2) % 3;
    for (int atHighU = 0; atHighU < 2; ++atHighU) {
      for (int atHighV = 0; atHighV < 2; ++atHighV) {
        glm::vec3 min;
        glm::vec3 max;
        min[axis] = low;
        max[axis] = high;
        min[u] = atHighU ? high - OUTLINE_THICKNESS : low;
        max[u] = atHighU ? high : low + OUTLINE_THICKNESS;
        min[v] = atHighV ? high - OUTLINE_THICKNESS : low;
        max[v] = atHighV ? high : low + OUTLINE_THICKNESS;
        addBox(mesh, min, max, tile);
      }
    }
  }
  return mesh;
}

BuildController::BuildController(Engine &engine, Entity *outline, std::vector<Choice> choices, float reach)
    : engine(engine), outline(outline), choices(std::move(choices)), reach(reach) {}

std::vector<glm::ivec3> BuildController::brushCells(glm::ivec3 const &first, glm::ivec3 const &normal, bool outward) const {
  return ::brushCells(first, normal, outward, brushWidth, brushDepth, brushShape);
}

void BuildController::update(float) {
  Input const &input = engine.getInput();
  World &world = engine.getWorld();

  for (std::size_t i = 0; i < choices.size() && i < 9; ++i) {
    if (input.wasKeyPressed(static_cast<Key>(static_cast<int>(Key::Num1) + static_cast<int>(i)))) {
      chosen = i;
    }
  }

  if (input.wasKeyPressed(Key::LeftBracket)) {
    setBrushWidth(brushWidth - 1);
  }
  if (input.wasKeyPressed(Key::RightBracket)) {
    setBrushWidth(brushWidth + 1);
  }
  if (input.wasKeyPressed(Key::Minus)) {
    setBrushDepth(brushDepth - 1);
  }
  if (input.wasKeyPressed(Key::Equal)) {
    setBrushDepth(brushDepth + 1);
  }
  if (input.wasKeyPressed(Key::Tab)) {
    brushShape = brushShape == BrushShape::Square ? BrushShape::Round : BrushShape::Square;
  }

  // Aim at the block under the cursor, unless the cursor is over a GUI window.
  target.reset();
  if (!engine.isMouseOverGui()) {
    if (std::optional<Ray> ray = engine.getCursorRay()) {
      target = world.raycast(*ray, reach);
    }
  }

  outline->setActive(target.has_value());
  if (!target) {
    return;
  }
  outline->getComponent<TransformComponent>()->setPosition(glm::vec3(target->block));

  // Where a place would start from: the cell in front of the face that was hit; a zero normal means the ray started inside the block, and aimed
  // at a plant the block takes its place.
  BlockType const *aimed = world.getBlockType(target->id);
  bool const aimedAtPlant = aimed && aimed->plant;
  glm::ivec3 const placeFirst = aimedAtPlant ? target->block : target->block + target->normal;
  bool const canPlace = !choices.empty() && (target->normal != glm::ivec3(0) || aimedAtPlant);

  // What a click would change, outlined when it is more than the one block: the blocks a break would take (into the ground) in red, and the
  // ones a place would fill (out from the face) in yellow.
  if (brushWidth > 1 || brushDepth > 1) {
    auto const outlineBox = [&](std::vector<glm::ivec3> const &cells, glm::vec3 const &color) {
      glm::ivec3 low = cells.front();
      glm::ivec3 high = cells.front();
      for (glm::ivec3 const &cell : cells) {
        low = glm::min(low, cell);
        high = glm::max(high, cell);
      }
      glm::vec3 const from = glm::vec3(low) - OUTLINE_MARGIN;
      glm::vec3 const to = glm::vec3(high) + 1.0f + OUTLINE_MARGIN;
      auto const corner = [&](int c) { return glm::vec3((c & 1) ? to.x : from.x, (c & 2) ? to.y : from.y, (c & 4) ? to.z : from.z); };
      for (int c = 0; c < 8; ++c) {
        for (int bit = 1; bit < 8; bit <<= 1) {
          if ((c & bit) == 0) {
            engine.getRenderer().addDebugLine(corner(c), corner(c | bit), color);
          }
        }
      }
    };
    outlineBox(brushCells(target->block, target->normal, false), glm::vec3(1.0f, 0.3f, 0.2f));
    if (canPlace) {
      outlineBox(brushCells(placeFirst, target->normal, true), OUTLINE_COLOR);
    }
  }

  if (input.wasMouseButtonPressed(MouseButton::Left)) {
    for (glm::ivec3 const &cell : brushCells(target->block, target->normal, false)) {
      BlockId const id = world.getBlock(cell);
      // (The bottom layer is the floor; water is not dug away: it would leave a hole in the lake.)
      if (cell.z <= FLOOR_Z || id == BLOCK_AIR || world.isFluid(id)) {
        continue;
      }
      world.setBlock(cell, BLOCK_AIR);
      // A plant on it has nothing to stand on any more.
      glm::ivec3 const above = cell + glm::ivec3(0, 0, 1);
      BlockType const *plant = world.getBlockType(world.getBlock(above));
      if (plant && plant->plant) {
        world.setBlock(above, BLOCK_AIR);
      }
    }
  } else if (input.wasMouseButtonPressed(MouseButton::Right) && canPlace) {
    for (glm::ivec3 const &cell : brushCells(placeFirst, target->normal, true)) {
      BlockId const existing = world.getBlock(cell);
      BlockType const *existingType = world.getBlockType(existing);
      if (existing == BLOCK_AIR || world.isFluid(existing) || (existingType && existingType->plant)) {
        world.setBlock(cell, choices[chosen].block);
      }
    }
  }
}

void BuildController::drawMenu() {
  ImGui::TextDisabled("Left click: break    Right click: place");
  ImGui::Separator();
  // How much one click changes: a square or a disc of blocks across the face that is aimed at, and how deep.
  ImGui::SliderInt("Width  ( [ and ] )", &brushWidth, 1, MAX_BRUSH, "%d blocks");
  ImGui::SliderInt("Depth  ( - and = )", &brushDepth, 1, MAX_BRUSH, "%d blocks");
  bool round = brushShape == BrushShape::Round;
  if (ImGui::Checkbox("Round  ( Tab )", &round)) {
    brushShape = round ? BrushShape::Round : BrushShape::Square;
  }
  ImGui::Separator();
  for (std::size_t i = 0; i < choices.size(); ++i) {
    std::string label = std::to_string(i + 1) + "  " + choices[i].name;
    if (ImGui::MenuItem(label.c_str(), nullptr, chosen == i)) {
      chosen = i;
    }
  }
}

std::string BuildController::getStatus() const {
  std::string status = choices.empty() ? "" : "Placing " + choices[chosen].name;
  if (brushWidth > 1 || brushDepth > 1) {
    status += " (" + std::to_string(brushWidth) + (brushShape == BrushShape::Round ? " round" : "") + " x " + std::to_string(brushDepth) + ")";
  }
  if (target) {
    status += std::string(status.empty() ? "" : "   |   ") + "Pointing at " + std::to_string(target->block.x) + ", " +
              std::to_string(target->block.y) + ", " + std::to_string(target->block.z);
    if (placeNamer) {
      if (std::string place = placeNamer(target->block); !place.empty()) {
        status += " (" + place + ")";
      }
    }
  }
  return status;
}
