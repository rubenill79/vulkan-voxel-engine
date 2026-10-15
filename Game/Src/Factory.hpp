#pragma once

#include <cstddef>
#include <cstdint>
#include <array>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

#include "Engine/BinaryIO.hpp"
#include "Engine/Chunk.hpp"
#include "Engine/Renderer.hpp"
#include "Props.hpp"

/**
 * @brief The factory: what the placed models with a role do (see MachineSpec).
 *
 * Belts, machines and chests are placed models (Props). Each has ports in the middle of some sides of its box, and an output that meets an input (at the same
 * place, the items going the same way through both) is joined to it. A machine works by its recipe: it takes the items it needs from what is joined to its
 * inputs, and after its time puts the items it makes on what is joined to its outputs (a machine with no inputs, a miner, needs nothing). A belt carries its
 * items from the input they came in at to an output (the one that has room, if it has several: a splitter), and hands them to what is joined there, a belt
 * which takes one when it has room, a machine which takes the ones its recipe uses, or a chest which keeps everything; an item that cannot move on waits, so
 * that a full belt backs up to what feeds it. Items are positions along their belt, kept at least ITEM_SPACING apart, and drawn as models.
 *
 * What the factory knows is rebuilt, when the props change, from the props themselves (which stay the one list of what is placed); what it adds is the state of
 * each machine, kept by the prop's id. It is stepped at the engine's fixed rate.
 */
class Factory {
public:
  /** @brief How far apart items on a belt are kept, in blocks. */
  static constexpr float ITEM_SPACING = 0.4f;
  /** @brief How near an output and an input have to be to be joined, in blocks. */
  static constexpr float LINK_DISTANCE = 0.3f;
  /** @brief How near a port that is placed has to be to another to be moved onto it, in blocks. */
  static constexpr float SNAP_DISTANCE = 0.9f;
  /** @brief The version of the format write() makes (the save section's version). */
  static constexpr uint32_t SAVE_VERSION = 4;
  /** @brief How many items of fuel a machine keeps (it takes more only as it burns them). */
  static constexpr uint32_t FUEL_CAPACITY = 4;
  /** @brief How long a machine that digs waits, in seconds, after it found no ore in reach before it looks again. */
  static constexpr float DIG_RETRY_SECONDS = 1.0f;

  /**
   * @brief How the factory reaches the blocks of the world, for the machines that dig.
   */
  struct Ground {
    std::function<BlockId(glm::ivec3 const &)> get;
    /** @brief Changes a block (a block that is used up becomes BLOCK_AIR). */
    std::function<void(glm::ivec3 const &, BlockId)> set;
    /** @brief The blocks by the names models.ini calls them ("iron_ore"). */
    std::unordered_map<std::string, BlockId> blocks;
  };

  /**
   * @brief Make a factory over the props.
   * @param props The placed models (must outlive the factory); their kinds say which have a role.
   */
  explicit Factory(Props &props) : props(props) {}

  /**
   * @brief Say what to do when an item is delivered to a depot (a chest with `depot`): called with the item's kind, once for each item.
   */
  void setDeliveryHandler(std::function<void(uint32_t)> handler) { deliveryHandler = std::move(handler); }

  /**
   * @brief Give the factory the world's blocks (before the machines that dig are placed, or they do nothing); the machines are looked at again.
   */
  void setGround(Ground newGround);

  /**
   * @brief Advance the factory.
   * @param seconds How long a step is (the engine's fixed tick).
   */
  void step(float seconds);

  /**
   * @brief Give the renderer the items on the belts for this frame (call it every frame, like Props::draw()).
   */
  void draw(Renderer &renderer);

  /**
   * @brief Mark the ports of a model that is about to be placed, and the free ports of the machines near it, with an arrow through each in the way the items
   * go: green for an input, orange for an output (call it every frame, like Props::draw()).
   * @param prop The model, as it would be placed.
   */
  void drawPorts(Renderer &renderer, Prop const &prop);

  /**
   * @brief Mark the ports of a placed machine the same way (the ones that are joined are dimmer).
   */
  void drawPorts(Renderer &renderer, uint32_t propId);

  /**
   * @brief Move a model that is about to be placed onto a free port that is near one of its own, and turn it to face the way that port does, so that the two
   * are joined.
   * @param prop The model, as it would be placed.
   * @return Where it is put instead, or nothing if it has no ports, or no free port is near.
   */
  std::optional<Prop> snap(Prop const &prop);

  /**
   * @brief Say what a placed machine is doing, in a line ("Chest: 12 Ore chunk"). Empty for a prop that is not a machine.
   */
  std::string describe(uint32_t propId);

  /** @brief What a placed machine is called (its model's name); empty for a prop that is not a machine. */
  std::string getName(uint32_t propId);

  /**
   * @brief For a model that is about to be placed and digs (a miner): the blocks it would dig, nearest first.
   * @return Nothing if the model does not dig; an empty list if there is no ore in its reach.
   */
  std::optional<std::vector<glm::ivec3>> getOreInReach(Prop const &prop);

  /** @brief Whether a placed model is a chest or a machine: something that holds items, which can be taken out and put in by hand. */
  bool holdsItems(uint32_t propId);

  /**
   * @brief What a chest keeps, or a machine holds: the items it took and has not used, and the ones it made and has not put anywhere yet.
   * @return Item kind to count; empty for anything else.
   */
  std::map<uint32_t, uint32_t> getHeld(uint32_t propId);

  /**
   * @brief How many more of an item a chest or machine takes from the hand: any (up to Inventory::MAX_COUNT) for a chest, what its recipe still uses for a machine,
   * none for anything else.
   */
  uint32_t getRoom(uint32_t propId, uint32_t itemKind);

  /**
   * @brief Take some of an item out of a chest or machine (what a machine took comes first, then what it made).
   * @return How many came out.
   */
  uint32_t take(uint32_t propId, uint32_t itemKind, uint32_t count);

  /**
   * @brief Put some of an item into a chest or machine.
   * @return How many went in (see getRoom()).
   */
  uint32_t put(uint32_t propId, uint32_t itemKind, uint32_t count);

  /**
   * @brief Take everything out of a machine, belt or chest that is about to be removed: what it holds, what is on it and, for a machine that is working, the
   * items it took for this round (it stops).
   * @return Item kind to count.
   */
  std::map<uint32_t, uint32_t> takeAll(uint32_t propId);

  /** @brief Write the state of every machine (what the props do not say: the items on the belts, what the machines and the chests hold). */
  void write(BinaryWriter &out);

  /**
   * @brief Put back the state that was written, for the machines that are there now (read the props first). What does not fit (a machine or an item that is
   * not there any more) is left out.
   * @throws std::runtime_error If the data is cut short or wrong; nothing has changed then.
   */
  void read(BinaryReader &in, uint32_t version);

  /** @brief How many machines there are. */
  std::size_t getMachineCount();
  /** @brief How many items are on belts. */
  std::size_t getItemCount();
  /** @brief The id of the machine that a machine's output port is joined to (0: none). */
  uint32_t getNext(uint32_t propId, std::size_t outputPort = 0);
  /** @brief How many of an item kind a chest keeps, or a machine has taken and not used yet. */
  uint32_t getStored(uint32_t propId, uint32_t itemKind);
  /** @brief How many items are on a belt. */
  std::size_t getItemsOn(uint32_t propId);
  /** @brief How many items a machine has made that are waiting to leave. */
  std::size_t getWaiting(uint32_t propId);
  /** @brief The share of the power a machine wants that it gets (1: all of it, or it draws none), and for a generator how much of its output is used. */
  float getSatisfaction(uint32_t propId);
  float getLoad(uint32_t propId);
  /** @brief The power a machine's network can give now (its generators that have fuel), and what the machines that want to work in it draw; 0 for a machine without one. */
  float getNetworkSupply(uint32_t propId);
  float getNetworkDemand(uint32_t propId);
  /** @brief The ids of the machines a machine's wire goes to (the ones within its reach, or that reach it, that take part in power). */
  std::vector<uint32_t> getWires(uint32_t propId);
  /** @brief How many seconds a machine has worked (the moving parts drawn with it are where this puts them); for a generator, the seconds of full load. */
  float getPhase(uint32_t propId);
  /** @brief How many seconds of work are left in the item of fuel a machine is burning (0 if it is not burning one). */
  float getFuelLeft(uint32_t propId);
  /** @brief Where the items on a belt are along it, the furthest along first (0 is the middle; for checks). */
  std::vector<float> getItemPositions(uint32_t propId);

private:
  /** @brief Nothing chosen yet: the output an item on a belt goes to is chosen when it comes to the middle. */
  static constexpr uint8_t UNDECIDED = 255;

  struct Port {
    glm::vec3 position{0.0f};
    glm::vec2 direction{1.0f, 0.0f}; // the way items go through it
    float reach = 0.5f;              // how far it is from the middle of the machine
    bool restricted = false;         // an input that takes only some items, or an output that lets out only some (the ones in `only`)
    std::vector<uint32_t> only;
    uint32_t link = 0;               // an output: the machine it is joined to; an input: the machine that is joined to it (0: none)
    uint32_t linkPort = 0;           // an output: which input of that machine
  };
  struct Geometry {
    glm::vec3 center{0.0f};
    std::vector<Port> in;
    std::vector<Port> out;
  };
  struct BeltItem {
    float position;  // along the belt: 0 in the middle, minus on the way in from the input, plus on the way out to the output
    uint32_t kind;   // the item's kind in the props
    uint8_t entry;   // the input it came in at
    uint8_t exit;    // the output it goes out at, or UNDECIDED
  };
  struct Term {
    uint32_t kind;
    uint32_t count;
  };
  // A block a machine digs and the item it gives (the spec's names found).
  struct MineSource {
    BlockId block;
    uint32_t item;
  };
  struct Machine {
    Role role = Role::None;
    bool depot = false; // a chest that uses up what comes to it and counts it (see MachineSpec::depot)
    std::size_t propIndex = 0;
    glm::vec3 where{0.0f};
    glm::vec3 center{0.0f};
    std::vector<Port> in;
    std::vector<Port> out;
    float speed = 1.0f;
    // A machine's recipe, with the item kinds found (it makes nothing if one is missing).
    bool valid = false;
    std::vector<Term> needs;
    std::vector<Term> makes;
    float time = 2.0f;
    std::deque<BeltItem> items;          // a belt's, the one furthest along first
    std::map<uint32_t, uint32_t> stored; // a chest's: how many of each item kind; a machine's: what it took and has not used
    std::deque<uint32_t> waiting;        // a machine's: what it made and has not put anywhere yet
    float timer = 0.0f;                  // a machine's: how long it has been working on this round
    bool working = false;
    uint32_t turn = 0; // which output goes next, when there are several
    uint32_t lastOut = 0; // a chest's: the item kind it put out last (the next kind goes after it)
    // A machine that digs: what it digs and how far it reaches, the block it is using up, the item this round gives, whether it found nothing last time, and
    // how long until it looks again.
    // A machine that burns fuel: the kind, the seconds of work one item lasts, and how many seconds of the one being burned are left.
    bool burns = false;
    uint32_t fuelKind = 0;
    float burn = 10.0f;
    float fuelLeft = 0.0f;
    // Power: what it draws or gives, how far its wire reaches (0: it has none), the network it is in (-1: none), the machines its wire goes to, the share of the power
    // it wants that it gets, and for a generator the share of its output that is used.
    float power = 0.0f;
    float generates = 0.0f;
    float reach = 0.0f;
    int network = -1;
    std::vector<uint32_t> wires;
    float satisfaction = 1.0f;
    float load = 0.0f;
    // The parts that move: the kind of each model of the spec's animations (none if it was not found), and how many seconds the machine has worked (what they are drawn by).
    std::vector<uint32_t> partKinds;
    float phase = 0.0f;
    // Smoke, steam and sparks (see drawEmitters()): whether its emitters were on when it was last drawn, the renderer's clock at which the run it is in began (and at which
    // the last one ended, which is before it began while it runs), and the run before that one (it ended before it began: none).
    bool emitting = false;
    float emitFrom = 0.0f;
    float emitUntil = -1.0e9f;
    float previousFrom = 1.0f;
    float previousUntil = 0.0f;
    bool mining = false;
    std::vector<MineSource> sources;
    uint32_t yield = 6;
    int digDepth = 8;
    int digRadius = 1;
    std::optional<glm::ivec3> digging;
    uint32_t workItem = 0;
    bool noOre = false;
    float retry = 0.0f;
  };

  Props &props;
  Ground ground;
  // The blocks that have been dug into but are not used up yet, and how many items are left in each (the machines that dig share them).
  std::map<std::array<int, 3>, uint32_t> partial;
  std::unordered_map<uint32_t, Machine> machines;
  std::function<void(uint32_t)> deliveryHandler;
  // A power network: the machines joined by wires. `supply` is what its generators that have fuel could give, `demand` what the machines in it that want to work draw
  // (both worked out again every step), and `nodes` how many things are in it.
  struct PowerNetwork {
    float supply = 0.0f;
    float demand = 0.0f;
    std::size_t nodes = 0;
  };
  std::vector<PowerNetwork> networks;
  std::vector<uint32_t> order; // the ids, in order: the machines are stepped in it, so that a run does not depend on the hash table
  uint64_t seenRevision = ~uint64_t{0};
  uint64_t seenGeneration = ~uint64_t{0};

  Geometry geometryOf(Prop const &prop) const;
  static void drawPort(Renderer &renderer, Port const &port, bool output, float brightness);
  static void drawWire(Renderer &renderer, glm::vec3 const &from, glm::vec3 const &to);
  void drawParts(Renderer &renderer);
  void drawEmitters(Renderer &renderer);
  void sync();
  void rebuild();
  bool accept(Machine &machine, std::size_t port, uint32_t kind, bool commit);
  void stepBelt(Machine &machine, float seconds);
  void stepMachine(Machine &machine, float seconds);
  void stepChest(Machine &machine, float seconds);
  bool putOut(Machine &machine, uint32_t kind);
  static bool lets(Port const &output, uint32_t kind);
  static bool eligible(Machine const &machine, std::size_t output, uint32_t kind);
  std::vector<MineSource> sourcesOf(MachineSpec const &spec) const;
  std::vector<glm::ivec3> oreAround(glm::vec3 const &where, std::vector<MineSource> const &sources, int depth, int radius) const;
  bool beginDig(Machine &machine);
  bool canWork(Machine const &machine) const;
  bool wantsToWork(Machine const &machine) const;
  void linkPower();
  void shareOutPower();
  static bool hasFuel(Machine const &machine);
  static float burnFuel(Machine &machine, float seconds);
  float endOf(Machine const &machine, BeltItem const &item) const;
};
