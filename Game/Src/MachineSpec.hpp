#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "Engine/Particles.hpp"

/**
 * @brief What a placed model does in the factory.
 */
enum class Role : unsigned char {
  /** @brief Nothing: it is a thing to look at. */
  None,
  /** @brief Carries items from its input ports to its output ports (a straight belt, a turn, a splitter or a merger, by where the ports are). */
  Belt,
  /** @brief Works by a recipe: takes the items it needs at its input ports, and after a while puts the items it makes on what is joined to its output ports. */
  Machine,
  /** @brief Keeps the items that come to its input ports. */
  Chest,
  /** @brief Not a thing that is placed: the model an item on a belt is drawn with. */
  Item,
  /** @brief Joins the generators and the machines that draw power that are within its reach into one network. */
  Pole,
};

/**
 * @brief The side of a model's box that a port is on, seen from the model itself (so it turns with the model).
 */
enum class Side : unsigned char {
  /** @brief The lowest X. */
  Back,
  /** @brief The highest X. */
  Front,
  /** @brief The highest Y. */
  Left,
  /** @brief The lowest Y. */
  Right,
};

/**
 * @brief Some of one item: a part of a recipe.
 */
struct RecipeTerm {
  /** @brief The id of the item model (the file's name in lower case). */
  std::string item;
  unsigned count = 1;
};

/**
 * @brief What a machine makes and from what: `inputs` are taken, and after `time` seconds `outputs` come out. A machine with no inputs makes its outputs
 * out of nothing (a miner).
 */
struct Recipe {
  std::vector<RecipeTerm> inputs;
  std::vector<RecipeTerm> outputs;
  /** @brief Seconds from taking the inputs to having the outputs. */
  float time = 2.0f;
};

/**
 * @brief What a machine that digs takes out of the ground: a block, and the item it gives.
 */
struct MineTerm {
  /** @brief The name of the block (its name in the Build menu, in lower case, with _ for spaces: "iron_ore"). */
  std::string block;
  /** @brief The id of the item model that comes out of it (the file's name in lower case). */
  std::string item;
};

/**
 * @brief A part of a machine that moves while the machine works: another model (a file of its own, whose origin is where it turns or slides from), drawn with the machine.
 */
struct PartAnimation {
  enum class Kind : unsigned char {
    /** @brief It turns about `axis` (through its origin), `rate` degrees for each second the machine has worked. */
    Spin,
    /** @brief It goes back and forth along `axis`, `amount` blocks each way, `frequency` times a second of work. */
    Slide,
  };
  Kind kind = Kind::Spin;
  /** @brief The id of the part's model (the file's name in lower case). */
  std::string model;
  glm::vec3 axis{0.0f, 0.0f, 1.0f};
  float rate = 90.0f;
  float amount = 0.1f;
  float frequency = 1.0f;
  /** @brief Where its origin is, in the machine's own space (before the machine's size and turn). */
  glm::vec3 offset{0.0f};
};

/**
 * @brief Smoke, steam or sparks that a machine lets out while it works (models.ini `emit`).
 */
struct EmitterSpec {
  ParticleKind kind = ParticleKind::Smoke;
  /** @brief Where the particles come out, in the machine's own space (Z up, in blocks, before the machine's size and turn). */
  glm::vec3 offset{0.0f, 0.0f, 1.0f};
  /** @brief How many a second (0: what the kind has). */
  float rate = 0.0f;
  /** @brief The radius a particle starts with, in blocks (0: what the kind has). */
  float size = 0.0f;
};

/**
 * @brief How a model takes part in the factory, as models.ini gives it (see Content): its role and what the role needs.
 *
 * A model's ports are in the middle of the sides of its box, `portHeight` above its origin: an input takes items in, an output lets them out, the way the side
 * faces. Two things are joined when an output and an input are at the same place and the items go the same way through both.
 */
struct MachineSpec {
  Role role = Role::None;
  /** @brief For a belt: how fast an item goes, in blocks a second. */
  float speed = 1.0f;
  /** @brief For a machine: what it makes. */
  Recipe recipe;
  /** @brief For a machine that digs (a miner), instead of a recipe: the blocks it digs out of the ground under it, and what each gives. A block is used up. */
  std::vector<MineTerm> mines;
  /** @brief For a machine that digs: how many items one block gives. */
  unsigned yield = 6;
  /** @brief For a machine that digs: how many blocks down it reaches, from the one it stands on. */
  int digDepth = 8;
  /** @brief For a machine that digs: how many blocks to each side it reaches (0: only under itself). */
  int digRadius = 1;
  /** @brief The sides with an input port; empty: the role's own (a belt's, a chest's and a machine's that needs items: the back). */
  std::vector<Side> inputs;
  /** @brief The sides with an output port; empty: the role's own (a belt's and a machine's that makes items: the front). */
  std::vector<Side> outputs;
  /** @brief How high the ports are, in the model's own units (what a belt's surface is at). */
  float portHeight = 0.3f;
  /** @brief For a chest that has an output: how many items a second it puts out on what is joined to it (it keeps taking in what comes to its inputs). */
  float rate = 1.0f;
  /**
   * @brief For a chest: it is a depot. What comes to its inputs (or is put in by hand) is used up and counted for the objectives (see Objectives); it keeps nothing and
   * never fills.
   */
  bool depot = false;
  /**
   * @brief For a machine or a chest: the items an input port takes, by its side (indexed by Side); an empty list takes whatever the machine can use. A machine that needs
   * two items from separate belts has a port for each (`takes_back = gear`, `takes_right = wire`), so that one item cannot block the belt of the other.
   */
  std::array<std::vector<std::string>, 4> takes;
  /** @brief What it costs to place (any model that is placed, not only the ones with a role): taken from the player's inventory unless building is free. */
  std::vector<RecipeTerm> cost;
  /**
   * @brief For a belt, a machine or a chest: the items an output port lets out, by its side (indexed by Side). An item goes out at an output that names it if there is one
   * (a sorter: `gives_left = copper_ingot`), and otherwise at one that names nothing, which takes every item no other output claims.
   */
  std::array<std::vector<std::string>, 4> gives;
  /**
   * @brief For a machine: the item it burns while it works (the id of an item model), or none. It takes the fuel at its inputs and from the hand, keeps a few, and uses one
   * up for each `burn` seconds of work; with none left it stops where it is until it has some.
   */
  std::string fuel;
  /** @brief How many seconds of work one item of fuel lasts. */
  float burn = 10.0f;
  /**
   * @brief How high the output ports are, in the model's own units, when that is not `portHeight` (which the inputs are at): a belt that climbs a block has its output a
   * block higher (`port_height = 0.3`, `out_height = 1.3`), and one that goes down has it lower (`1.3` and `0.3`). The items on it go in a straight line from one to the
   * other, and the belt it leads to is that much higher or lower.
   */
  std::optional<float> outputHeight;
  /**
   * @brief For a machine: how much power it draws while it works (kilowatts). One that draws power works only while it is joined to a network (see `reach`) whose generators
   * give enough; with less than it wants, it works that much slower.
   */
  float power = 0.0f;
  /** @brief For a machine that burns fuel (`fuel`) and has no recipe: a generator, which gives this much power (kilowatts) while it has fuel, burning it as fast as the load needs. */
  float generates = 0.0f;
  /**
   * @brief For a pole, a generator or a machine that draws power: how far its wire reaches, in blocks. It is joined to every other of them within that distance (of its own
   * reach or theirs, whichever is longer), and what is joined, one to another, is a network. 0: the role's own (a pole 8 blocks, a generator 3, a machine that draws power 0:
   * it is joined by a pole or a generator that reaches it).
   */
  float reach = 0.0f;
  /** @brief For a machine: the parts that move while it works (models.ini `animate`). */
  std::vector<PartAnimation> animations;
  /** @brief For a machine: the smoke, steam and sparks it lets out while it works (models.ini `emit`). */
  std::vector<EmitterSpec> emitters;

  /** @brief The sides that have an input port, with the role's default when `inputs` is empty. */
  std::vector<Side> inputSides() const {
    if (!inputs.empty()) {
      return role == Role::Belt || role == Role::Machine || role == Role::Chest ? inputs : std::vector<Side>();
    }
    bool const takes = role == Role::Belt || role == Role::Chest || (role == Role::Machine && (!recipe.inputs.empty() || !fuel.empty()));
    return takes ? std::vector<Side>{Side::Back} : std::vector<Side>();
  }
  /** @brief Whether the machine gives power (it burns fuel and makes nothing else). */
  bool isGenerator() const { return role == Role::Machine && generates > 0.0f; }
  /** @brief How far its wire reaches: `reach`, or the role's own. */
  float wireReach() const {
    if (reach > 0.0f) {
      return reach;
    }
    return role == Role::Pole ? 8.0f : (isGenerator() ? 3.0f : 0.0f);
  }
  /** @brief Whether it is joined to the power networks: a pole, a generator, or a machine that draws power. */
  bool takesPartInPower() const { return role == Role::Pole || isGenerator() || (role == Role::Machine && power > 0.0f); }
  /** @brief The sides that have an output port, with the role's default when `outputs` is empty. */
  std::vector<Side> outputSides() const {
    if (!outputs.empty()) {
      return role == Role::Belt || role == Role::Machine || role == Role::Chest ? outputs : std::vector<Side>();
    }
    bool const gives = role == Role::Belt || (role == Role::Machine && (!recipe.outputs.empty() || !mines.empty()));
    return gives ? std::vector<Side>{Side::Front} : std::vector<Side>();
  }
};
