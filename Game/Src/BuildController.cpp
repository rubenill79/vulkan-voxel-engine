#include "BuildController.hpp"

#include <array>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <utility>

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>
#include <imgui.h>

#include "Engine/Input.hpp"
#include "Engine/Localization.hpp"
#include "Engine/TransformComponent.hpp"

namespace {

// printf into a string (the formats are translated texts: their specifiers are the English ones', in the same order).
std::string formatText(char const *format, ...) __attribute__((format(printf, 1, 2)));
std::string formatText(char const *format, ...) {
  char buffer[512];
  va_list arguments;
  va_start(arguments, format);
  std::vsnprintf(buffer, sizeof(buffer), format, arguments);
  va_end(arguments);
  return buffer;
}

// The bottom layer of blocks is the floor of the world: the engine treats the ground under it as solid
// and never draws faces looking down at it, so removing those blocks would leave holes to the void.
constexpr int FLOOR_Z = 0;

// The outline sticks out this far past the block, and its bars are this thick (in blocks).
constexpr float OUTLINE_MARGIN = 0.01f;
constexpr float OUTLINE_THICKNESS = 0.06f;
// The outline's corners are fractions of a block: units of 1/512 of one (the vertices hold up to about 32000 of them).
constexpr float OUTLINE_POSITION_UNIT = 512.0f;
constexpr glm::vec3 OUTLINE_COLOR = {1.0f, 0.9f, 0.2f};
// The blocks a miner that is about to be placed would dig are outlined (this many at most, nearest first).
constexpr std::size_t MAX_ORE_OUTLINES = 40;
constexpr glm::vec3 ORE_OUTLINE_COLOR = {1.0f, 0.55f, 0.1f};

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

std::string lowerCase(std::string text) {
  for (char &c : text) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return text;
}

// What a model's position can be rounded to when it is placed, in blocks (0: not at all). The menu lists them in this order.
constexpr std::array<float, 6> SNAP_STEPS = {0.0f, 1.0f / 16.0f, 1.0f / 8.0f, 0.25f, 0.5f, 1.0f};
constexpr std::array<char const *, 6> SNAP_NAMES = {"Free", "1/16 block", "1/8 block", "1/4 block", "1/2 block", "1 block"};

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

std::string BuildController::costText(uint32_t kind) const {
  std::string text;
  if (!props) {
    return text;
  }
  for (auto const &[item, count] : props->costOf(kind)) {
    text += std::string(text.empty() ? "" : ", ") + std::to_string(count) + " " + tr(props->getKinds()[item].name.c_str());
  }
  return text;
}

BuildController::BuildController(Engine &engine, Entity *outline, std::vector<Choice> choices, float reach)
    : engine(engine), outline(outline), choices(std::move(choices)), reach(reach) {}

std::vector<glm::ivec3> BuildController::brushCells(glm::ivec3 const &first, glm::ivec3 const &normal, bool outward) const {
  return ::brushCells(first, normal, outward, brushWidth, brushDepth, brushShape);
}

void BuildController::cycleChoice(int step) {
  // The list: every block, then every model that can be placed (the order of the menu).
  std::vector<std::pair<bool, std::size_t>> items;
  for (std::size_t i = 0; i < choices.size(); ++i) {
    items.emplace_back(false, i);
  }
  if (props) {
    for (std::size_t i = 0; i < props->getKinds().size(); ++i) {
      if (props->getKinds()[i].placeable) {
        items.emplace_back(true, i);
      }
    }
  }
  if (items.empty()) {
    return;
  }
  std::size_t current = 0;
  for (std::size_t k = 0; k < items.size(); ++k) {
    bool const here = chosenProp ? items[k].first && items[k].second == *chosenProp : !items[k].first && items[k].second == chosen;
    if (here) {
      current = k;
    }
  }
  std::size_t const count = items.size();
  std::size_t const next = (current + count + static_cast<std::size_t>(step < 0 ? count - 1 : 1)) % count;
  if (items[next].first) {
    chosenProp = static_cast<uint32_t>(items[next].second);
  } else {
    chosen = items[next].second;
    chosenProp.reset();
  }
}

void BuildController::update(float) {
  Input const &input = engine.getInput();
  World &world = engine.getWorld();

  // The models that are placed (they are drawn again every frame).
  if (props) {
    props->draw(engine.getRenderer());
  }
  if (factory) {
    factory->draw(engine.getRenderer());
  }
  aimedProp.reset();
  placementHint.clear();

  if (inventoryWindow && input.wasActionPressed(Action::Inventory)) {
    inventoryWindow->toggle();
  }

  for (std::size_t i = 0; i < choices.size() && i < 9; ++i) {
    if (input.wasKeyPressed(static_cast<Key>(static_cast<int>(Key::Num1) + static_cast<int>(i)))) {
      chosen = i;
      chosenProp.reset();
    }
  }

  // A controller's D-pad left and right go through the blocks and then the models to place (with Back held they are the brush's width: the keys above).
  if (!input.isPadDown(PadButton::Back) && (input.wasPadPressed(PadButton::DpadLeft) || input.wasPadPressed(PadButton::DpadRight))) {
    cycleChoice(input.wasPadPressed(PadButton::DpadRight) ? 1 : -1);
  }

  if (input.wasActionPressed(Action::BrushNarrower)) {
    setBrushWidth(brushWidth - 1);
  }
  if (input.wasActionPressed(Action::BrushWider)) {
    setBrushWidth(brushWidth + 1);
  }
  if (input.wasActionPressed(Action::BrushShallower)) {
    setBrushDepth(brushDepth - 1);
  }
  if (input.wasActionPressed(Action::BrushDeeper)) {
    setBrushDepth(brushDepth + 1);
  }
  if (input.wasActionPressed(Action::BrushShape)) {
    brushShape = brushShape == BrushShape::Square ? BrushShape::Round : BrushShape::Square;
  }

  bool const placingProp = props && chosenProp && *chosenProp < props->getKinds().size();
  if (placingProp) {
    float const step = glm::radians(input.isActionDown(Action::Fast) ? 90.0f : 15.0f);
    if (input.wasActionPressed(Action::ModelTurnLeft)) {
      propYaw -= step;
    }
    if (input.wasActionPressed(Action::ModelTurnRight)) {
      propYaw += step;
    }
    propYaw = std::remainder(propYaw, glm::two_pi<float>());
  }

  // Aim at the block under the cursor, unless the cursor is over a GUI window.
  target.reset();
  std::optional<Ray> ray;
  if (!engine.isMouseOverGui()) {
    ray = engine.getCursorRay();
    if (ray) {
      target = world.raycast(*ray, reach);
    }
  }

  // A model in front of that block is what is aimed at instead: it is outlined, and a left click takes it away.
  if (props && ray) {
    if (std::optional<Props::Hit> aimed = props->pick(*ray, target ? target->distance : reach)) {
      aimedProp = props->all()[aimed->index].id;
      {
        // What the cursor is over can be used: a hand, and a note of what the buttons do (a controller's, when one is in use).
        bool const pad = input.getGamepad().connected;
        std::string const name = tr(props->getKinds()[props->all()[aimed->index].kind].name.c_str());
        std::string hint = formatText(tr("%s: take away %s"), pad ? "A" : tr("Left click"), name.c_str());
        if (!placingProp && factory && inventoryWindow && factory->holdsItems(*aimedProp)) {
          hint += "\n" + formatText(tr("%s: open %s"), pad ? "X" : tr("Right click"), name.c_str());
        }
        engine.setCursorHint(hint);
        engine.setCursorShape(CursorShape::Hand);
      }
      if (factory) {
        factory->drawPorts(engine.getRenderer(), *aimedProp);
      }
      addBoxLines(engine.getRenderer(), props->cornersOf(props->all()[aimed->index]), glm::vec3(1.0f, 0.3f, 0.2f));
      if (input.wasMouseButtonPressed(MouseButton::Left)) {
        // What it held (a chest's items, what is on a belt, what a machine took) goes to the player, and so does what it cost to place.
        if (factory && inventoryWindow) {
          for (auto const &[kind, count] : factory->takeAll(*aimedProp)) {
            inventoryWindow->getInventory().add(kind, count);
          }
        }
        if (Inventory *paying = payingInventory()) {
          paying->give(props->costOf(props->all()[aimed->index].kind));
        }
        props->remove(aimed->index);
      }
      if (input.wasMouseButtonPressed(MouseButton::Right) && !placingProp && factory && inventoryWindow && factory->holdsItems(*aimedProp)) {
        inventoryWindow->openMachine(*aimedProp);
      }
      outline->setActive(false);
      return;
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

  // A model about to be placed is shown where it would go, in a box, and a right click puts it there.
  if (placingProp && target->normal != glm::ivec3(0)) {
    Prop prop = props->placeAgainst(*chosenProp, ray->origin + ray->direction * target->distance, target->normal, propYaw, propScale,
                                    SNAP_STEPS[static_cast<std::size_t>(propSnap)]);
    // A machine near the port of another is put onto it, and turned to face the same way.
    if (factory) {
      if (std::optional<Prop> joined = factory->snap(prop)) {
        prop = *joined;
      }
    }
    engine.getRenderer().drawModel(*props->getKinds()[prop.kind].model, props->transformOf(prop));
    addBoxLines(engine.getRenderer(), props->cornersOf(prop), OUTLINE_COLOR);
    if (factory) {
      factory->drawPorts(engine.getRenderer(), prop);
      // A machine that digs shows the blocks it would dig (the nearest ones), and says how many there are.
      if (std::optional<std::vector<glm::ivec3>> ore = factory->getOreInReach(prop)) {
        placementHint = ore->empty() ? tr("no ore in reach")
                                     : formatText(ore->size() == 1 ? tr("%zu ore block in reach") : tr("%zu ore blocks in reach"), ore->size());
        for (std::size_t i = 0; i < ore->size() && i < MAX_ORE_OUTLINES; ++i) {
          glm::vec3 const low(ore->at(i));
          std::array<glm::vec3, 8> corners;
          for (std::size_t c = 0; c < 8; ++c) {
            corners[c] = low + glm::vec3((c & 1) ? 1.0f : 0.0f, (c & 2) ? 1.0f : 0.0f, (c & 4) ? 1.0f : 0.0f);
          }
          addBoxLines(engine.getRenderer(), corners, ORE_OUTLINE_COLOR);
        }
      }
    }
    // Placing takes what the model costs from the inventory (unless building is free); without it, nothing is placed and the status says what is missing.
    Inventory *paying = payingInventory();
    ItemCounts const cost = props->costOf(prop.kind);
    bool const affordable = !paying || paying->has(cost);
    if (!cost.empty() && !freeBuilding) {
      placementHint += std::string(placementHint.empty() ? "" : ", ") + (affordable ? tr("costs ") : tr("needs ")) + costText(prop.kind);
    }
    {
      // A note by the cursor: what a click would do here, with what it costs and what it would dig; not allowed while it can't be paid for.
      bool const pad = input.getGamepad().connected;
      std::string hint = formatText(tr("%s: place %s"), pad ? "X" : tr("Right click"), tr(props->getKinds()[prop.kind].name.c_str()));
      if (!placementHint.empty()) {
        hint += "\n" + placementHint;
      }
      engine.setCursorHint(hint);
      if (!affordable) {
        engine.setCursorShape(CursorShape::NotAllowed);
      }
    }
    if (input.wasMouseButtonPressed(MouseButton::Right) && affordable) {
      if (paying) {
        paying->take(cost);
      }
      props->add(prop);
    }
  }

  // What a click would change, outlined when it is more than the one block: the blocks a break would take (into the ground) in red, and the
  // ones a place would fill (out from the face) in yellow.
  if (!placingProp && (brushWidth > 1 || brushDepth > 1)) {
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

  if (!placingProp) {
    // A note by the cursor: what the two buttons do to what is aimed at.
    bool const pad = input.getGamepad().connected;
    std::string blockName = tr("block");
    for (Choice const &choice : choices) {
      if (choice.block == target->id) {
        blockName = tr(choice.name.c_str());
        break;
      }
    }
    std::string hint = formatText(tr("%s: break %s"), pad ? "A" : tr("Left click"), blockName.c_str());
    if (canPlace) {
      hint += "\n" + formatText(tr("%s: place %s"), pad ? "X" : tr("Right click"), tr(choices[chosen].name.c_str()));
    }
    engine.setCursorHint(hint);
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
  } else if (input.wasMouseButtonPressed(MouseButton::Right) && canPlace && !placingProp) {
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
  ImGui::TextDisabled("%s", tr("Left click: break    Right click: place"));
  if (inventoryWindow) {
    ImGui::MenuItem(tr("Inventory"), "I", &inventoryWindow->visible());
  }
  ImGui::Checkbox(tr("Free building (no cost)"), &freeBuilding);
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("%s", formatText(tr("Off: placing a model takes what it costs from your inventory (%s), and taking it away gives that back."),
                                       engine.getInput().getBindings().describe(Action::Inventory).c_str()).c_str());
  }
  ImGui::Separator();
  // How much one click changes: a square or a disc of blocks across the face that is aimed at, and how deep.
  KeyBindings const &keys = engine.getInput().getBindings();
  ImGui::SliderInt(formatText(tr("Width  ( %s and %s )"), keys.describe(Action::BrushNarrower).c_str(), keys.describe(Action::BrushWider).c_str()).c_str(), &brushWidth, 1,
                   MAX_BRUSH, tr("%d blocks"));
  ImGui::SliderInt(formatText(tr("Depth  ( %s and %s )"), keys.describe(Action::BrushShallower).c_str(), keys.describe(Action::BrushDeeper).c_str()).c_str(), &brushDepth, 1,
                   MAX_BRUSH, tr("%d blocks"));
  bool round = brushShape == BrushShape::Round;
  if (ImGui::Checkbox(formatText(tr("Round  ( %s )"), keys.describe(Action::BrushShape).c_str()).c_str(), &round)) {
    brushShape = round ? BrushShape::Round : BrushShape::Square;
  }
  ImGui::Separator();
  // A box to search the blocks and models by name (the list grows with every one the content folder adds). It has the keyboard when the menu opens.
  if (ImGui::IsWindowAppearing()) {
    ImGui::SetKeyboardFocusHere();
  }
  ImGui::InputTextWithHint("##search", tr("Search..."), search.data(), search.size());
  std::string const wanted = lowerCase(search.data());
  auto const listed = [&](std::string const &name) { return wanted.empty() || lowerCase(name).find(wanted) != std::string::npos; };
  for (std::size_t i = 0; i < choices.size(); ++i) {
    if (!listed(tr(choices[i].name.c_str()))) {
      continue;
    }
    std::string label = std::to_string(i + 1) + "  " + tr(choices[i].name.c_str());
    if (ImGui::MenuItem(label.c_str(), nullptr, !chosenProp && chosen == i)) {
      chosen = i;
      chosenProp.reset();
    }
  }
  if (props && !props->getKinds().empty()) {
    // Models go anywhere, not on the grid of blocks: turn them with the keys for it (the Fast key: a quarter turn), take one away with a left click.
    ImGui::Separator();
    ImGui::TextDisabled("%s", formatText(tr("Models   ( %s and %s turn them )"), keys.describe(Action::ModelTurnLeft).c_str(), keys.describe(Action::ModelTurnRight).c_str()).c_str());
    for (std::size_t i = 0; i < props->getKinds().size(); ++i) {
      if (!props->getKinds()[i].placeable || !listed(tr(props->getKinds()[i].name.c_str()))) {
        continue;
      }
      if (ImGui::MenuItem(tr(props->getKinds()[i].name.c_str()), nullptr, chosenProp && *chosenProp == i)) {
        chosenProp = static_cast<uint32_t>(i);
      }
      if (std::string const cost = costText(static_cast<uint32_t>(i)); !cost.empty() && ImGui::IsItemHovered()) {
        ImGui::SetTooltip(tr("Costs %s%s"), cost.c_str(), freeBuilding ? tr(" (building is free)") : "");
      }
    }
    ImGui::SliderFloat(tr("Size"), &propScale, 0.25f, 4.0f, "x %.2f");
    ImGui::SliderInt(tr("Position"), &propSnap, 0, static_cast<int>(SNAP_STEPS.size()) - 1, tr(SNAP_NAMES[static_cast<std::size_t>(propSnap)]));
    ImGui::TextDisabled(tr("%zu placed"), props->size());
  }
}

std::string BuildController::getStatus() const {
  std::string status = choices.empty() ? "" : formatText(tr("Placing %s"), tr(choices[chosen].name.c_str()));
  if (props && chosenProp && *chosenProp < props->getKinds().size()) {
    status = formatText(tr("Placing %s (turned %d degrees)"), tr(props->getKinds()[*chosenProp].name.c_str()), static_cast<int>(std::lround(glm::degrees(propYaw)))) +
             (placementHint.empty() ? "" : ", " + placementHint);
  } else if (brushWidth > 1 || brushDepth > 1) {
    status += " (" + std::to_string(brushWidth) + (brushShape == BrushShape::Round ? tr(" round") : "") + " x " + std::to_string(brushDepth) + ")";
  }
  if (aimedProp && factory) {
    if (std::string const machine = factory->describe(*aimedProp); !machine.empty()) {
      status += std::string(status.empty() ? "" : "   |   ") + machine + (factory->holdsItems(*aimedProp) ? tr("  (right click: open)") : "");
    }
  }
  if (target) {
    status += std::string(status.empty() ? "" : "   |   ") + tr("Pointing at ") + std::to_string(target->block.x) + ", " +
              std::to_string(target->block.y) + ", " + std::to_string(target->block.z);
    if (placeNamer) {
      if (std::string place = placeNamer(target->block); !place.empty()) {
        status += " (" + place + ")";
      }
    }
  }
  return status;
}
