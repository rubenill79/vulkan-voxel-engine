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

void BuildController::update(float) {
  Input const &input = engine.getInput();
  World &world = engine.getWorld();

  for (std::size_t i = 0; i < choices.size() && i < 9; ++i) {
    if (input.wasKeyPressed(static_cast<Key>(static_cast<int>(Key::Num1) + static_cast<int>(i)))) {
      chosen = i;
    }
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

  if (input.wasMouseButtonPressed(MouseButton::Left)) {
    if (target->block.z > FLOOR_Z) {
      world.setBlock(target->block, BLOCK_AIR);
    }
  } else if (input.wasMouseButtonPressed(MouseButton::Right) && !choices.empty()) {
    // The cell in front of the face that was hit; a zero normal means the ray started inside the block.
    glm::ivec3 place = target->block + target->normal;
    BlockId existing = world.getBlock(place);
    if (target->normal != glm::ivec3(0) && (existing == BLOCK_AIR || world.isFluid(existing))) {
      world.setBlock(place, choices[chosen].block);
    }
  }
}

void BuildController::drawGui() {
  // Top right corner of the window the first time; after that it is the user's to move.
  ImGuiViewport const *viewport = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - 10.0f, viewport->WorkPos.y + 10.0f),
                          ImGuiCond_FirstUseEver, ImVec2(1.0f, 0.0f));
  ImGui::SetNextWindowBgAlpha(0.65f);
  if (ImGui::Begin("Build")) {
    ImGui::TextUnformatted("Left click: break    Right click: place");
    ImGui::SeparatorText("Place");
    for (std::size_t i = 0; i < choices.size(); ++i) {
      std::string label = std::to_string(i + 1) + "  " + choices[i].name;
      if (ImGui::Selectable(label.c_str(), chosen == i)) {
        chosen = i;
      }
    }
    ImGui::SeparatorText("Pointing at");
    if (target) {
      ImGui::Text("block %d, %d, %d", target->block.x, target->block.y, target->block.z);
    } else {
      ImGui::TextUnformatted("nothing");
    }
  }
  ImGui::End();
}
