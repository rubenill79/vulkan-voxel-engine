#include "Factory.hpp"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <stdexcept>
#include <utility>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "Engine/Localization.hpp"

namespace {

// printf into a string (the formats are translated texts, with the English ones' specifiers in the same order).
std::string formatText(char const *format, ...) __attribute__((format(printf, 1, 2)));
std::string formatText(char const *format, ...) {
  char buffer[512];
  va_list arguments;
  va_start(arguments, format);
  std::vsnprintf(buffer, sizeof(buffer), format, arguments);
  va_end(arguments);
  return buffer;
}

// How well two ports have to face the same way to be joined: the cosine of the angle between the directions the items go in.
constexpr float LINK_ALIGNMENT = 0.9f;
// And to be moved onto one another when placing (more forgiving: the player turns in steps).
constexpr float SNAP_ALIGNMENT = 0.766f;
// How far apart in height two ports may be and still be moved onto one another when placing.
constexpr float SNAP_LEVEL = 0.35f;

// How much more than one round's worth of an item a machine takes in, so that it has the next round's ready when it finishes.
constexpr uint32_t INPUT_ROUNDS = 2;

// How far from the middle of a belt an item's direction is turned from the way it came in to the way it goes out, in blocks (each side).
constexpr float TURN_BLEND = 0.15f;

// The most of one item a chest keeps (the same as an inventory: nothing can overflow).
constexpr uint32_t MAX_HELD = 1'000'000'000;

// A saved factory cannot hold more than this many of anything on one machine (a damaged count would otherwise ask for gigabytes).
constexpr uint32_t MAX_SAVED_ENTRIES = 1'000'000;

uint64_t cellKey(glm::ivec3 const &cell) {
  return (static_cast<uint64_t>(cell.x & 0x1FFFFF) << 42) | (static_cast<uint64_t>(cell.y & 0x1FFFFF) << 21) | static_cast<uint64_t>(cell.z & 0x1FFFFF);
}

glm::ivec3 cellOf(glm::vec3 const &position) {
  return glm::ivec3(glm::floor(position));
}

glm::vec2 turned(glm::vec2 const &vector, float yaw) {
  float const c = std::cos(yaw);
  float const s = std::sin(yaw);
  return glm::vec2(c * vector.x - s * vector.y, s * vector.x + c * vector.y);
}

float angleOf(glm::vec2 const &direction) {
  return std::atan2(direction.y, direction.x);
}

} // namespace

Factory::Geometry Factory::geometryOf(Prop const &prop) const {
  PropKind const &kind = props.getKinds()[prop.kind];
  glm::vec3 const low = kind.model->getBoundsMin();
  glm::vec3 const high = kind.model->getBoundsMax();
  float const middleX = 0.5f * (low.x + high.x);
  float const middleY = 0.5f * (low.y + high.y);
  float const height = kind.machine.portHeight;
  float const outputHeight = kind.machine.outputHeight.value_or(height);
  glm::mat4 const transform = props.transformOf(prop);

  Geometry geometry;
  // (The middle of a belt that climbs or goes down is half way between its ports, so that its items go in a straight line.)
  geometry.center = glm::vec3(transform * glm::vec4(middleX, middleY, 0.5f * (height + outputHeight), 1.0f));
  auto make = [&](Side side, bool output) {
    glm::vec2 at;
    glm::vec2 outward;
    switch (side) {
    case Side::Back:
      at = glm::vec2(low.x, middleY);
      outward = glm::vec2(-1.0f, 0.0f);
      break;
    case Side::Front:
      at = glm::vec2(high.x, middleY);
      outward = glm::vec2(1.0f, 0.0f);
      break;
    case Side::Left:
      at = glm::vec2(middleX, high.y);
      outward = glm::vec2(0.0f, 1.0f);
      break;
    default:
      at = glm::vec2(middleX, low.y);
      outward = glm::vec2(0.0f, -1.0f);
      break;
    }
    Port port;
    port.position = glm::vec3(transform * glm::vec4(at, output ? outputHeight : height, 1.0f));
    port.direction = turned(output ? outward : -outward, prop.yaw);
    port.reach = std::max(glm::distance(port.position, geometry.center), 0.01f);
    // An input of a machine or a chest may take only the items its model names, and an output let out only the ones it names (a sorter's).
    std::vector<std::string> const &takes = output ? kind.machine.gives[static_cast<std::size_t>(side)] : kind.machine.takes[static_cast<std::size_t>(side)];
    if (!takes.empty()) {
      port.restricted = true;
      for (std::string const &name : takes) {
        if (std::optional<uint32_t> item = props.findKind(name)) {
          port.only.push_back(*item);
        }
      }
    }
    return port;
  };
  for (Side side : kind.machine.inputSides()) {
    geometry.in.push_back(make(side, false));
  }
  for (Side side : kind.machine.outputSides()) {
    geometry.out.push_back(make(side, true));
  }
  return geometry;
}

void Factory::sync() {
  if (props.getGeneration() != seenGeneration) {
    machines.clear();
    partial.clear();
    order.clear();
    seenGeneration = props.getGeneration();
    seenRevision = ~uint64_t{0};
  }
  if (props.getRevision() != seenRevision) {
    rebuild();
    seenRevision = props.getRevision();
  }
}

void Factory::rebuild() {
  auto const &kinds = props.getKinds();
  auto const &all = props.all();

  // Which props are machines.
  std::unordered_map<uint32_t, std::size_t> index;
  for (std::size_t i = 0; i < all.size(); ++i) {
    if (all[i].kind >= kinds.size()) {
      continue;
    }
    Role const role = kinds[all[i].kind].machine.role;
    if (role != Role::None && role != Role::Item) {
      index[all[i].id] = i;
    }
  }
  // The ones that are gone, and the ones that became something else, lose what they held.
  for (auto it = machines.begin(); it != machines.end();) {
    auto found = index.find(it->first);
    if (found == index.end() || kinds[all[found->second].kind].machine.role != it->second.role) {
      it = machines.erase(it);
    } else {
      ++it;
    }
  }

  order.clear();
  for (auto const &[id, i] : index) {
    Prop const &prop = all[i];
    MachineSpec const &spec = kinds[prop.kind].machine;
    Machine &machine = machines[id];
    machine.role = spec.role;
    machine.propIndex = i;
    machine.where = prop.position;
    Geometry geometry = geometryOf(prop);
    machine.center = geometry.center;
    machine.in = std::move(geometry.in);
    machine.out = std::move(geometry.out);
    machine.speed = spec.speed;
    machine.power = spec.role == Role::Machine ? spec.power : 0.0f;
    machine.generates = spec.isGenerator() ? spec.generates : 0.0f;
    machine.reach = spec.takesPartInPower() ? spec.wireReach() : 0.0f;
    machine.partKinds.clear();
    for (PartAnimation const &part : spec.animations) {
      std::optional<uint32_t> partKind = props.findKind(part.model);
      machine.partKinds.push_back(partKind ? *partKind : UINT32_MAX);
    }
    // (A chest that has an output puts one item out each `time`: a round of a machine, here.)
    machine.time = spec.role == Role::Chest ? 1.0f / std::max(spec.rate, 0.01f) : std::max(spec.recipe.time, 0.01f);
    machine.depot = spec.role == Role::Chest && spec.depot;
    // The recipe's items have to be found, and be items.
    machine.valid = spec.role == Role::Machine && !spec.recipe.outputs.empty();
    machine.needs.clear();
    machine.makes.clear();
    auto resolve = [&](std::vector<RecipeTerm> const &terms, std::vector<Term> &into) {
      for (RecipeTerm const &term : terms) {
        std::optional<uint32_t> kind = props.findKind(term.item);
        if (!kind || kinds[*kind].machine.role != Role::Item) {
          machine.valid = false;
        } else {
          into.push_back({*kind, std::max(term.count, 1u)});
        }
      }
    };
    resolve(spec.recipe.inputs, machine.needs);
    resolve(spec.recipe.outputs, machine.makes);
    // The fuel it burns has to be an item too.
    machine.burns = spec.role == Role::Machine && !spec.fuel.empty();
    machine.burn = std::max(spec.burn, 0.01f);
    if (machine.burns) {
      std::optional<uint32_t> fuel = props.findKind(spec.fuel);
      if (fuel && kinds[*fuel].machine.role == Role::Item) {
        machine.fuelKind = *fuel;
      } else {
        machine.burns = false;
        machine.valid = false;
      }
    }
    // A generator has no recipe: it works if its fuel is an item.
    if (machine.generates > 0.0f && spec.recipe.outputs.empty() && spec.mines.empty()) {
      machine.valid = machine.burns;
    }
    // A machine that digs works from what is under it, not from a recipe.
    machine.mining = spec.role == Role::Machine && !spec.mines.empty();
    machine.sources = machine.mining ? sourcesOf(spec) : std::vector<MineSource>();
    machine.yield = std::max(spec.yield, 1u);
    machine.digDepth = spec.digDepth;
    machine.digRadius = spec.digRadius;
    if (machine.mining) {
      machine.valid = !machine.sources.empty();
    }
    order.push_back(id);
  }
  std::ranges::sort(order);

  linkPower();

  // Join every output to the input that is at the same place and faces the same way: the inputs are put in a grid of blocks, so that only the ones near an
  // output are looked at.
  struct InputRef {
    uint32_t id;
    uint32_t port;
  };
  std::unordered_map<uint64_t, std::vector<InputRef>> inputs;
  for (uint32_t id : order) {
    Machine const &machine = machines.at(id);
    for (uint32_t p = 0; p < machine.in.size(); ++p) {
      inputs[cellKey(cellOf(machine.in[p].position))].push_back({id, p});
    }
  }
  for (uint32_t id : order) {
    Machine &machine = machines.at(id);
    for (Port &output : machine.out) {
      glm::ivec3 const base = cellOf(output.position);
      std::optional<InputRef> best;
      float bestDistance = LINK_DISTANCE + 1e-4f;
      for (int dx = -1; dx <= 1; ++dx) {
        for (int dy = -1; dy <= 1; ++dy) {
          for (int dz = -1; dz <= 1; ++dz) {
            auto found = inputs.find(cellKey(base + glm::ivec3(dx, dy, dz)));
            if (found == inputs.end()) {
              continue;
            }
            for (InputRef const &candidate : found->second) {
              Port const &input = machines.at(candidate.id).in[candidate.port];
              float const distance = glm::distance(output.position, input.position);
              if (candidate.id != id && input.link == 0 && distance < bestDistance && glm::dot(output.direction, input.direction) >= LINK_ALIGNMENT) {
                best = candidate;
                bestDistance = distance;
              }
            }
          }
        }
      }
      if (best) {
        output.link = best->id;
        output.linkPort = best->port;
        machines.at(best->id).in[best->port].link = id;
      }
    }
  }
}

// Joins the poles, generators and machines that draw power by their wires: one is joined to every other within its reach (or the other's, if that is longer), and the
// ones that are joined, one to another, are a network.
void Factory::linkPower() {
  networks.clear();
  std::vector<uint32_t> nodes;
  for (uint32_t id : order) {
    Machine &machine = machines.at(id);
    machine.wires.clear();
    machine.network = -1;
    if (machine.reach > 0.0f || machine.power > 0.0f || machine.generates > 0.0f) {
      nodes.push_back(id);
    }
  }
  std::vector<std::size_t> parent(nodes.size());
  for (std::size_t i = 0; i < nodes.size(); ++i) {
    parent[i] = i;
  }
  auto root = [&](std::size_t i) {
    while (parent[i] != i) {
      parent[i] = parent[parent[i]];
      i = parent[i];
    }
    return i;
  };
  for (std::size_t a = 0; a < nodes.size(); ++a) {
    Machine &first = machines.at(nodes[a]);
    for (std::size_t b = a + 1; b < nodes.size(); ++b) {
      Machine &second = machines.at(nodes[b]);
      float const reach = std::max(first.reach, second.reach);
      if (reach > 0.0f && glm::distance(first.center, second.center) <= reach) {
        first.wires.push_back(nodes[b]);
        second.wires.push_back(nodes[a]);
        parent[root(a)] = root(b);
      }
    }
  }
  // Every thing that is joined to another, or is a generator or draws power, is in a network (a machine that draws power with nothing near is alone in one that gives none).
  std::map<std::size_t, int> numbers;
  for (std::size_t i = 0; i < nodes.size(); ++i) {
    std::size_t const group = root(i);
    auto found = numbers.find(group);
    if (found == numbers.end()) {
      found = numbers.emplace(group, static_cast<int>(networks.size())).first;
      networks.emplace_back();
    }
    machines.at(nodes[i]).network = found->second;
    ++networks[static_cast<std::size_t>(found->second)].nodes;
  }
}

// Whether a machine would work if it had the power: it is working, or it has what it needs to start.
bool Factory::wantsToWork(Machine const &machine) const {
  if (machine.working) {
    return true;
  }
  if (machine.mining) {
    return machine.valid && machine.waiting.size() <= 1 && hasFuel(machine) && !machine.noOre;
  }
  return canWork(machine);
}

// The power of every network is shared out among the machines in it that want to work: what they draw against what the generators that have fuel could give. They all
// get the same share, and a generator burns its fuel as fast as that share needs.
void Factory::shareOutPower() {
  if (networks.empty()) {
    return;
  }
  for (PowerNetwork &network : networks) {
    network.supply = 0.0f;
    network.demand = 0.0f;
  }
  for (uint32_t id : order) {
    Machine const &machine = machines.at(id);
    if (machine.network < 0) {
      continue;
    }
    PowerNetwork &network = networks[static_cast<std::size_t>(machine.network)];
    if (machine.generates > 0.0f && machine.valid && hasFuel(machine)) {
      network.supply += machine.generates;
    }
    if (machine.power > 0.0f && wantsToWork(machine)) {
      network.demand += machine.power;
    }
  }
  for (uint32_t id : order) {
    Machine &machine = machines.at(id);
    if (machine.network < 0) {
      continue;
    }
    PowerNetwork const &network = networks[static_cast<std::size_t>(machine.network)];
    if (machine.power > 0.0f) {
      machine.satisfaction = network.demand <= 0.0f ? (network.supply > 0.0f ? 1.0f : 0.0f) : std::min(network.supply / network.demand, 1.0f);
    }
    if (machine.generates > 0.0f) {
      machine.load = network.supply > 0.0f ? std::min(network.demand / network.supply, 1.0f) : 0.0f;
    }
  }
}

bool Factory::accept(Machine &machine, std::size_t port, uint32_t kind, bool commit) {
  switch (machine.role) {
  case Role::Belt: {
    if (port >= machine.in.size()) {
      return false;
    }
    // The item comes in at the end of its input, and has to be a spacing from every other: the ones on the belt are kept in order, the furthest along first.
    float const position = -machine.in[port].reach;
    std::size_t at = 0;
    for (BeltItem const &other : machine.items) {
      if (std::abs(other.position - position) < ITEM_SPACING - 1e-4f) {
        return false;
      }
      if (other.position > position) {
        ++at;
      }
    }
    if (commit) {
      // (The only way out is the one it takes, if it lets this item out: a belt whose output names some items holds the others at its middle.)
      uint8_t const exit = machine.out.size() == 1 && eligible(machine, 0, kind) ? 0 : UNDECIDED;
      machine.items.insert(machine.items.begin() + static_cast<std::ptrdiff_t>(at), BeltItem{position, kind, static_cast<uint8_t>(port), exit});
    }
    return true;
  }
  case Role::Chest: {
    if (port < machine.in.size() && machine.in[port].restricted && !std::ranges::contains(machine.in[port].only, kind)) {
      return false;
    }
    if (machine.depot) {
      // (Used up: counted for the objectives, and never full.)
      if (commit && deliveryHandler) {
        deliveryHandler(kind);
      }
      return true;
    }
    auto held = machine.stored.find(kind);
    if (held != machine.stored.end() && held->second >= MAX_HELD) {
      return false;
    }
    if (commit) {
      ++machine.stored[kind];
    }
    return true;
  }
  case Role::Machine: {
    if (!machine.valid) {
      return false;
    }
    if (port < machine.in.size() && machine.in[port].restricted && !std::ranges::contains(machine.in[port].only, kind)) {
      return false;
    }
    if (machine.burns && kind == machine.fuelKind) {
      auto held = machine.stored.find(kind);
      if (held != machine.stored.end() && held->second >= FUEL_CAPACITY) {
        return false;
      }
      if (commit) {
        ++machine.stored[kind];
      }
      return true;
    }
    for (Term const &need : machine.needs) {
      if (need.kind == kind) {
        auto held = machine.stored.find(kind);
        if (held != machine.stored.end() && held->second >= need.count * INPUT_ROUNDS) {
          return false;
        }
        if (commit) {
          ++machine.stored[kind];
        }
        return true;
      }
    }
    return false;
  }
  default:
    return false;
  }
}

// Whether an output lets an item out: one that names no items does, and so does one that names this item.
bool Factory::lets(Port const &output, uint32_t kind) {
  return !output.restricted || std::ranges::contains(output.only, kind);
}

// Whether an item may go out at an output. Where some output names the item (a sorter's), only those do; where none does, the ones that name nothing take it.
bool Factory::eligible(Machine const &machine, std::size_t output, uint32_t kind) {
  bool const claimed = std::ranges::any_of(machine.out, [kind](Port const &port) { return port.restricted && lets(port, kind); });
  Port const &port = machine.out[output];
  return claimed ? (port.restricted && lets(port, kind)) : !port.restricted;
}

// Where an item stops on its belt for now: the end of the output it goes to, or the middle if it has not chosen one.
float Factory::endOf(Machine const &machine, BeltItem const &item) const {
  return item.exit < machine.out.size() ? machine.out[item.exit].reach : 0.0f;
}

void Factory::stepBelt(Machine &machine, float seconds) {
  // Each item goes forward, but not closer than the spacing to the one in front, and not past the middle before it has chosen where to go out.
  float const move = machine.speed * seconds;
  for (std::size_t i = 0; i < machine.items.size(); ++i) {
    BeltItem &item = machine.items[i];
    float limit = endOf(machine, item);
    if (i > 0) {
      limit = std::min(limit, machine.items[i - 1].position - ITEM_SPACING);
    }
    item.position = std::max(item.position, std::min(item.position + move, limit));
    if (item.exit == UNDECIDED && item.position >= -1e-4f && !machine.out.empty()) {
      // At the middle with several outputs: the next one (in turn) that is joined and has room takes it; if none is joined, it goes to one and waits there.
      std::size_t const count = machine.out.size();
      bool joined = false;
      bool any = false; // (some output may let it out at all)
      for (std::size_t k = 0; k < count && item.exit == UNDECIDED; ++k) {
        std::size_t const j = (machine.turn + k) % count;
        Port const &output = machine.out[j];
        if (!eligible(machine, j, item.kind)) {
          continue;
        }
        any = true;
        if (output.link == 0) {
          continue;
        }
        joined = true;
        if (accept(machines.at(output.link), output.linkPort, item.kind, false)) {
          item.exit = static_cast<uint8_t>(j);
          machine.turn = static_cast<uint32_t>((j + 1) % count);
        }
      }
      if (item.exit == UNDECIDED && !joined && any) {
        // None that may take it is joined: it goes to the first of them in turn and waits there.
        for (std::size_t k = 0; k < count; ++k) {
          std::size_t const j = (machine.turn + k) % count;
          if (eligible(machine, j, item.kind)) {
            item.exit = static_cast<uint8_t>(j);
            break;
          }
        }
      }
    }
  }
  // The ones at the end of their output go on to what is joined there if that has room.
  for (std::size_t i = 0; i < machine.items.size();) {
    BeltItem const item = machine.items[i];
    if (item.exit < machine.out.size() && item.position >= machine.out[item.exit].reach - 1e-4f) {
      Port const &output = machine.out[item.exit];
      if (output.link != 0 && accept(machines.at(output.link), output.linkPort, item.kind, true)) {
        machine.items.erase(machine.items.begin() + static_cast<std::ptrdiff_t>(i));
        continue;
      }
    }
    ++i;
  }
}

bool Factory::putOut(Machine &machine, uint32_t kind) {
  std::size_t const count = machine.out.size();
  for (std::size_t k = 0; k < count; ++k) {
    std::size_t const j = (machine.turn + k) % count;
    Port const &output = machine.out[j];
    if (eligible(machine, j, kind) && output.link != 0 && accept(machines.at(output.link), output.linkPort, kind, true)) {
      machine.turn = static_cast<uint32_t>((j + 1) % count);
      return true;
    }
  }
  return false;
}

// Whether a machine that burns fuel can burn some now: it is burning an item, or has one to start. (One that does not burn fuel always can.)
bool Factory::hasFuel(Machine const &machine) {
  if (!machine.burns) {
    return true;
  }
  if (machine.fuelLeft > 0.0f) {
    return true;
  }
  auto held = machine.stored.find(machine.fuelKind);
  return held != machine.stored.end() && held->second > 0;
}

// Burns fuel for `seconds` of work: the item being burned lasts `burn` seconds, and the next is taken when it is gone. Gives how many of the seconds were worked (fewer
// when the fuel ran out).
float Factory::burnFuel(Machine &machine, float seconds) {
  if (!machine.burns) {
    return seconds;
  }
  float left = seconds;
  while (left > 1e-6f) {
    if (machine.fuelLeft <= 0.0f) {
      auto held = machine.stored.find(machine.fuelKind);
      if (held == machine.stored.end() || held->second == 0) {
        break;
      }
      if (--held->second == 0) {
        machine.stored.erase(held);
      }
      machine.fuelLeft = machine.burn;
    }
    float const used = std::min(left, machine.fuelLeft);
    machine.fuelLeft -= used;
    left -= used;
  }
  return seconds - left;
}

bool Factory::canWork(Machine const &machine) const {
  if (!machine.valid || !hasFuel(machine) || machine.generates > 0.0f) {
    return false;
  }
  // (What it has made and could not put anywhere yet is kept up to one more round; past that it stops.)
  std::size_t made = 0;
  for (Term const &term : machine.makes) {
    made += term.count;
  }
  if (machine.waiting.size() > made) {
    return false;
  }
  for (Term const &need : machine.needs) {
    auto held = machine.stored.find(need.kind);
    if (held == machine.stored.end() || held->second < need.count) {
      return false;
    }
  }
  return true;
}

void Factory::stepMachine(Machine &machine, float seconds) {
  if (machine.generates > 0.0f) {
    // A generator burns its fuel as fast as the load on its network needs.
    machine.working = machine.valid && machine.load > 0.0f && hasFuel(machine);
    if (machine.working) {
      machine.phase += burnFuel(machine, seconds * machine.load);
    }
    return;
  }
  // A machine that draws power works as fast as the power it gets (none: it waits where it is).
  float const pace = machine.power > 0.0f ? machine.satisfaction : 1.0f;
  if (machine.working) {
    float const worked = burnFuel(machine, seconds * pace); // (with no fuel left it waits where it is)
    machine.timer += worked;
    machine.phase += worked;
    if (machine.timer >= machine.time) {
      if (machine.mining) {
        machine.waiting.push_back(machine.workItem);
      }
      for (Term const &term : machine.makes) {
        for (uint32_t i = 0; i < term.count; ++i) {
          machine.waiting.push_back(term.kind);
        }
      }
      machine.working = false;
      machine.timer -= machine.time; // (what is left over counts for the next round)
    }
  }
  if (!machine.waiting.empty() && putOut(machine, machine.waiting.front())) {
    machine.waiting.pop_front();
  }
  if (machine.mining) {
    // A machine that digs takes one item out of the ground for each round; when there is none in reach it looks again after a while.
    machine.retry = std::max(machine.retry - seconds, 0.0f);
    if (!machine.working && machine.valid && machine.waiting.size() <= 1 && machine.retry <= 0.0f && hasFuel(machine) && pace > 0.0f && beginDig(machine)) {
      machine.working = true;
    }
    if (!machine.working) {
      machine.timer = 0.0f;
    }
    return;
  }
  if (!machine.working && canWork(machine) && pace > 0.0f) {
    for (Term const &need : machine.needs) {
      auto held = machine.stored.find(need.kind);
      held->second -= need.count;
      if (held->second == 0) {
        machine.stored.erase(held);
      }
    }
    machine.working = true;
  }
  if (!machine.working) {
    machine.timer = 0.0f;
  }
}

std::vector<Factory::MineSource> Factory::sourcesOf(MachineSpec const &spec) const {
  std::vector<MineSource> sources;
  if (!ground.get) {
    return sources;
  }
  for (MineTerm const &term : spec.mines) {
    auto block = ground.blocks.find(term.block);
    std::optional<uint32_t> item = props.findKind(term.item);
    if (block != ground.blocks.end() && item && props.getKinds()[*item].machine.role == Role::Item) {
      sources.push_back({block->second, *item});
    }
  }
  return sources;
}

// The blocks a machine at a place could dig, nearest first: from the block it stands on down, and a few blocks to each side.
std::vector<glm::ivec3> Factory::oreAround(glm::vec3 const &where, std::vector<MineSource> const &sources, int depth, int radius) const {
  struct Found {
    glm::ivec3 block;
    int distance;
  };
  std::vector<Found> found;
  glm::ivec3 const base(static_cast<int>(std::floor(where.x)), static_cast<int>(std::floor(where.y)), static_cast<int>(std::floor(where.z)) - 1);
  for (int d = 0; d < depth; ++d) {
    for (int dx = -radius; dx <= radius; ++dx) {
      for (int dy = -radius; dy <= radius; ++dy) {
        glm::ivec3 const block = base + glm::ivec3(dx, dy, -d);
        BlockId const id = ground.get(block);
        if (std::ranges::any_of(sources, [id](MineSource const &source) { return source.block == id; })) {
          found.push_back({block, dx * dx + dy * dy + d * d});
        }
      }
    }
  }
  std::ranges::stable_sort(found, [](Found const &a, Found const &b) { return a.distance < b.distance; });
  std::vector<glm::ivec3> blocks;
  for (Found const &one : found) {
    blocks.push_back(one.block);
  }
  return blocks;
}

bool Factory::beginDig(Machine &machine) {
  auto itemOf = [&machine](BlockId id) -> std::optional<uint32_t> {
    for (MineSource const &source : machine.sources) {
      if (source.block == id) {
        return source.item;
      }
    }
    return std::nullopt;
  };
  // The block that was being used up may have been changed since (by the player, or used up by another machine).
  if (machine.digging && !itemOf(ground.get(*machine.digging))) {
    partial.erase({machine.digging->x, machine.digging->y, machine.digging->z});
    machine.digging.reset();
  }
  if (!machine.digging) {
    std::vector<glm::ivec3> const ore = oreAround(machine.where, machine.sources, machine.digDepth, machine.digRadius);
    if (ore.empty()) {
      machine.noOre = true;
      machine.retry = DIG_RETRY_SECONDS;
      return false;
    }
    machine.digging = ore.front();
  }
  // One item out of the block; the last of it uses the block up.
  std::array<int, 3> const key{machine.digging->x, machine.digging->y, machine.digging->z};
  auto dug = partial.find(key);
  uint32_t left = dug == partial.end() ? machine.yield : dug->second;
  machine.workItem = *itemOf(ground.get(*machine.digging));
  --left;
  if (left == 0) {
    ground.set(*machine.digging, BLOCK_AIR);
    partial.erase(key);
    machine.digging.reset();
  } else {
    partial[key] = left;
  }
  machine.noOre = false;
  return true;
}

void Factory::setGround(Ground newGround) {
  ground = std::move(newGround);
  seenRevision = ~uint64_t{0}; // (what a machine digs is found again)
}

std::optional<std::vector<glm::ivec3>> Factory::getOreInReach(Prop const &prop) {
  sync();
  if (prop.kind >= props.getKinds().size()) {
    return std::nullopt;
  }
  MachineSpec const &spec = props.getKinds()[prop.kind].machine;
  if (spec.role != Role::Machine || spec.mines.empty()) {
    return std::nullopt;
  }
  if (!ground.get) {
    return std::vector<glm::ivec3>();
  }
  return oreAround(prop.position, sourcesOf(spec), spec.digDepth, spec.digRadius);
}

void Factory::stepChest(Machine &machine, float seconds) {
  if (machine.out.empty()) {
    return;
  }
  machine.timer = std::min(machine.timer + seconds, machine.time);
  if (machine.timer < machine.time || machine.stored.empty()) {
    return;
  }
  // The next kind after the one put out last, so that a chest with several gives them in turn.
  auto next = machine.stored.upper_bound(machine.lastOut);
  if (next == machine.stored.end()) {
    next = machine.stored.begin();
  }
  uint32_t const kind = next->first;
  if (putOut(machine, kind)) {
    machine.lastOut = kind;
    if (--next->second == 0) {
      machine.stored.erase(next);
    }
    machine.timer -= machine.time;
  }
}

void Factory::step(float seconds) {
  sync();
  shareOutPower();
  for (uint32_t id : order) {
    Machine &machine = machines.at(id);
    if (machine.role == Role::Belt) {
      stepBelt(machine, seconds);
    } else if (machine.role == Role::Machine) {
      stepMachine(machine, seconds);
    } else if (machine.role == Role::Chest) {
      stepChest(machine, seconds);
    }
  }
}

void Factory::draw(Renderer &renderer) {
  sync();
  drawParts(renderer);
  drawEmitters(renderer);
  auto const &kinds = props.getKinds();
  for (uint32_t id : order) {
    Machine const &machine = machines.at(id);
    if (machine.role != Role::Belt || machine.out.empty()) {
      continue;
    }
    for (BeltItem const &item : machine.items) {
      if (item.kind >= kinds.size()) {
        continue;
      }
      Port const *in = item.entry < machine.in.size() ? &machine.in[item.entry] : nullptr;
      Port const &out = machine.out[item.exit < machine.out.size() ? item.exit : 0];
      // Along the way in to the middle, and out from it; the item turns a little before and after the middle when the two are not in line.
      glm::vec3 position = machine.center;
      if (item.position < 0.0f && in) {
        position += (in->position - machine.center) * std::min(-item.position / in->reach, 1.0f);
      } else {
        position += (out.position - machine.center) * std::min(item.position / out.reach, 1.0f);
      }
      float const blend = std::clamp((item.position + TURN_BLEND) / (2.0f * TURN_BLEND), 0.0f, 1.0f);
      glm::vec2 direction = in ? glm::mix(in->direction, out.direction, blend) : out.direction;
      if (glm::dot(direction, direction) < 1e-4f) {
        direction = out.direction;
      }
      Prop shown;
      shown.kind = item.kind;
      shown.position = position;
      shown.yaw = angleOf(direction);
      // On a belt that climbs or goes down, the item leans with it (the half it is on: in to the middle, or the middle to out).
      glm::vec3 const along = item.position < 0.0f && in ? machine.center - in->position : out.position - machine.center;
      float const run = glm::length(glm::vec2(along));
      if (std::abs(along.z) < 1e-3f || run < 1e-3f) {
        renderer.drawModel(*kinds[item.kind].model, props.transformOf(shown));
      } else {
        // (props.transformOf(), with the lean between the turn and the scale.)
        glm::mat4 transform = glm::translate(glm::mat4(1.0f), shown.position);
        transform = glm::rotate(transform, shown.yaw, glm::vec3(0.0f, 0.0f, 1.0f));
        transform = glm::rotate(transform, -std::atan2(along.z, run), glm::vec3(0.0f, 1.0f, 0.0f));
        transform = glm::scale(transform, glm::vec3(shown.scale * kinds[item.kind].scale));
        renderer.drawModel(*kinds[item.kind].model, transform);
      }
    }
  }
}

// The parts of the machines that move, where they are by how long the machine has worked.
void Factory::drawParts(Renderer &renderer) {
  auto const &kinds = props.getKinds();
  auto const &all = props.all();
  for (uint32_t id : order) {
    Machine const &machine = machines.at(id);
    if (machine.partKinds.empty() || machine.propIndex >= all.size()) {
      continue;
    }
    Prop const &prop = all[machine.propIndex];
    std::vector<PartAnimation> const &animations = kinds[prop.kind].machine.animations;
    glm::mat4 const base = props.transformOf(prop);
    for (std::size_t i = 0; i < machine.partKinds.size() && i < animations.size(); ++i) {
      if (machine.partKinds[i] >= kinds.size()) {
        continue;
      }
      PartAnimation const &part = animations[i];
      glm::mat4 transform = glm::translate(base, part.offset);
      if (part.kind == PartAnimation::Kind::Spin) {
        transform = glm::rotate(transform, glm::radians(std::fmod(part.rate * machine.phase, 360.0f)), part.axis);
      } else {
        transform = glm::translate(transform, part.axis * (part.amount * std::sin(2.0f * glm::pi<float>() * part.frequency * machine.phase)));
      }
      renderer.drawModel(*kinds[machine.partKinds[i]].model, transform);
    }
  }
}

// The smoke, the steam and the sparks of the machines that work: each emitter of a machine's spec is given to the renderer with the times it has run. The particles are not
// simulated (see particles.slang): where each one is follows from those times and the clock, so all that is kept here is when a run began and when it ended.
void Factory::drawEmitters(Renderer &renderer) {
  // A stop shorter than this does not end a plume (the smoke goes on as if the machine had not stopped), and what is let out stays in the air for no more than the longest life.
  static constexpr float BRIDGE = 0.6f;
  static constexpr float LINGER = 6.0f;
  auto const &kinds = props.getKinds();
  auto const &all = props.all();
  float const now = renderer.getClouds().time;
  for (uint32_t id : order) {
    Machine &machine = machines.at(id);
    if (machine.propIndex >= all.size()) {
      continue;
    }
    Prop const &prop = all[machine.propIndex];
    std::vector<EmitterSpec> const &emitters = kinds[prop.kind].machine.emitters;
    if (emitters.empty()) {
      continue;
    }
    // On while it works: with fuel, if it burns any, and with power, if it draws some (a machine that waits for either stands still and gives off nothing).
    bool const on = machine.working && machine.valid && (!machine.burns || hasFuel(machine)) && (machine.power <= 0.0f || machine.satisfaction > 0.01f);
    if (now < machine.emitFrom) {
      // (The world's clock went back: a world was loaded.)
      machine.emitFrom = now;
      machine.emitUntil = now;
      machine.previousFrom = 1.0f;
      machine.previousUntil = 0.0f;
    }
    if (on && !machine.emitting) {
      if (machine.emitUntil >= machine.emitFrom && now - machine.emitUntil > BRIDGE) {
        // It had run, and stopped long enough ago for the plume to have gone: keep that run, so that its tail is not cut off, and begin a new one.
        machine.previousFrom = machine.emitFrom;
        machine.previousUntil = machine.emitUntil;
        machine.emitFrom = now;
      } else if (machine.emitUntil < machine.emitFrom) {
        machine.emitFrom = now; // (the first time)
      }
      machine.emitting = true;
    } else if (!on && machine.emitting) {
      machine.emitting = false;
      machine.emitUntil = now;
    }
    if (!machine.emitting && now - machine.emitUntil > LINGER) {
      continue; // (nothing of it is left in the air)
    }
    float strength = 1.0f;
    if (machine.generates > 0.0f) {
      strength = std::clamp(machine.load, 0.3f, 1.0f);
    } else if (machine.power > 0.0f) {
      strength = std::clamp(machine.satisfaction, 0.3f, 1.0f);
    }
    glm::mat4 const base = props.transformOf(prop);
    for (std::size_t i = 0; i < emitters.size(); ++i) {
      EmitterSpec const &spec = emitters[i];
      ParticleEmitter emitter;
      emitter.position = glm::vec3(base * glm::vec4(spec.offset, 1.0f));
      emitter.kind = spec.kind;
      emitter.size = spec.size;
      emitter.rate = spec.rate;
      emitter.start = machine.emitFrom;
      emitter.end = machine.emitting ? 1.0e30f : machine.emitUntil;
      emitter.previousStart = machine.previousFrom;
      emitter.previousEnd = machine.previousUntil;
      emitter.strength = strength;
      emitter.scale = prop.scale * kinds[prop.kind].scale;
      emitter.seed = id * 8u + static_cast<uint32_t>(i);
      renderer.addEmitter(emitter);
    }
  }
}

void Factory::drawPort(Renderer &renderer, Port const &port, bool output, float brightness) {
  glm::vec3 const color = (output ? glm::vec3(1.0f, 0.6f, 0.1f) : glm::vec3(0.3f, 1.0f, 0.4f)) * brightness;
  glm::vec3 const flow = glm::vec3(port.direction, 0.0f);
  glm::vec3 const side = glm::vec3(-port.direction.y, port.direction.x, 0.0f);
  glm::vec3 const middle = port.position + glm::vec3(0.0f, 0.0f, 0.05f);
  glm::vec3 const tip = middle + flow * 0.3f;
  renderer.addDebugLine(middle - flow * 0.3f, tip, color);
  renderer.addDebugLine(tip, tip - flow * 0.12f + side * 0.1f, color);
  renderer.addDebugLine(tip, tip - flow * 0.12f - side * 0.1f, color);
}

// A wire between two things that take part in power: a yellow line, a little above where each is.
void Factory::drawWire(Renderer &renderer, glm::vec3 const &from, glm::vec3 const &to) {
  glm::vec3 const lift(0.0f, 0.0f, 0.6f);
  renderer.addDebugLine(from + lift, to + lift, glm::vec3(1.0f, 0.85f, 0.2f));
}

void Factory::drawPorts(Renderer &renderer, Prop const &prop) {
  sync();
  if (prop.kind >= props.getKinds().size()) {
    return;
  }
  Geometry const mine = geometryOf(prop);
  // What a model that takes part in power would be joined to where it is put.
  MachineSpec const &spec = props.getKinds()[prop.kind].machine;
  if (spec.takesPartInPower()) {
    for (uint32_t id : order) {
      Machine const &other = machines.at(id);
      if ((other.reach > 0.0f || other.power > 0.0f || other.generates > 0.0f) &&
          glm::distance(other.center, mine.center) <= std::max(spec.wireReach(), other.reach)) {
        drawWire(renderer, mine.center, other.center);
      }
    }
  }
  for (Port const &port : mine.in) {
    drawPort(renderer, port, false, 1.0f);
  }
  for (Port const &port : mine.out) {
    drawPort(renderer, port, true, 1.0f);
  }
  if (mine.in.empty() && mine.out.empty()) {
    return;
  }
  // The free ports near it are the ones it could be joined to.
  for (uint32_t id : order) {
    Machine const &other = machines.at(id);
    if (glm::distance(other.center, mine.center) > 3.0f) {
      continue;
    }
    for (Port const &port : other.in) {
      if (port.link == 0) {
        drawPort(renderer, port, false, 0.7f);
      }
    }
    for (Port const &port : other.out) {
      if (port.link == 0) {
        drawPort(renderer, port, true, 0.7f);
      }
    }
  }
}

void Factory::drawPorts(Renderer &renderer, uint32_t propId) {
  sync();
  auto found = machines.find(propId);
  if (found == machines.end()) {
    return;
  }
  for (Port const &port : found->second.in) {
    drawPort(renderer, port, false, port.link == 0 ? 1.0f : 0.4f);
  }
  for (Port const &port : found->second.out) {
    drawPort(renderer, port, true, port.link == 0 ? 1.0f : 0.4f);
  }
  for (uint32_t wire : found->second.wires) {
    drawWire(renderer, found->second.center, machines.at(wire).center);
  }
}

std::optional<Prop> Factory::snap(Prop const &prop) {
  sync();
  auto const &kinds = props.getKinds();
  if (prop.kind >= kinds.size()) {
    return std::nullopt;
  }
  Role const role = kinds[prop.kind].machine.role;
  if (role == Role::None || role == Role::Item) {
    return std::nullopt;
  }
  Geometry const mine = geometryOf(prop);
  Prop unturned = prop;
  unturned.yaw = 0.0f;
  Geometry const unturnedMine = geometryOf(unturned); // (the directions of its ports before it is turned)
  std::optional<Prop> best;
  float bestDistance = SNAP_DISTANCE;

  // The prop is turned to face the way the port it is joined to does, and moved so that the two ports are at the same place.
  auto consider = [&](std::size_t index, bool myOutput, Port const &theirs) {
    Port const &port = (myOutput ? mine.out : mine.in)[index];
    float const distance = glm::distance(port.position, theirs.position);
    // (Only at the same level: a model is not lifted onto a port a block above it.)
    if (distance >= bestDistance || std::abs(port.position.z - theirs.position.z) > SNAP_LEVEL || glm::dot(port.direction, theirs.direction) < SNAP_ALIGNMENT) {
      return;
    }
    Prop moved = prop;
    moved.yaw = angleOf(theirs.direction) - angleOf((myOutput ? unturnedMine.out : unturnedMine.in)[index].direction);
    Geometry const after = geometryOf(moved);
    glm::vec3 shift = theirs.position - (myOutput ? after.out : after.in)[index].position;
    shift.z = 0.0f; // (it stays on the level it was put at)
    moved.position += shift;
    best = moved;
    bestDistance = distance;
  };
  for (uint32_t id : order) {
    Machine const &other = machines.at(id);
    for (std::size_t i = 0; i < mine.out.size(); ++i) {
      for (Port const &theirs : other.in) {
        if (theirs.link == 0) {
          consider(i, true, theirs);
        }
      }
    }
    for (std::size_t i = 0; i < mine.in.size(); ++i) {
      for (Port const &theirs : other.out) {
        if (theirs.link == 0) {
          consider(i, false, theirs);
        }
      }
    }
  }
  return best;
}

std::string Factory::describe(uint32_t propId) {
  sync();
  auto found = machines.find(propId);
  if (found == machines.end()) {
    return std::string();
  }
  Machine const &machine = found->second;
  auto const &kinds = props.getKinds();
  std::string const name = tr(kinds[props.all()[machine.propIndex].kind].name.c_str());
  auto itemName = [&](uint32_t kind) { return kind < kinds.size() ? std::string(tr(kinds[kind].name.c_str())) : std::string("?"); };
  auto list = [&](std::map<uint32_t, uint32_t> const &counts) {
    std::string text;
    for (auto const &[kind, count] : counts) {
      text += std::string(text.empty() ? "" : ", ") + std::to_string(count) + " " + itemName(kind);
    }
    return text;
  };
  switch (machine.role) {
  case Role::Belt: {
    std::string text = formatText(machine.items.size() == 1 ? tr("%s: %zu item") : tr("%s: %zu items"), name.c_str(), machine.items.size());
    if (machine.out.size() > 1) {
      text += formatText(tr(" (%zu ways out)"), machine.out.size());
    }
    return text;
  }
  case Role::Pole: {
    if (machine.network < 0) {
      return formatText(tr("%s: joins nothing"), name.c_str());
    }
    PowerNetwork const &network = networks[static_cast<std::size_t>(machine.network)];
    return formatText(network.nodes == 1 ? tr("%s: %zu thing joined, %d of %d power used") : tr("%s: %zu things joined, %d of %d power used"), name.c_str(),
                      static_cast<std::size_t>(network.nodes), static_cast<int>(std::lround(network.demand)), static_cast<int>(std::lround(network.supply)));
  }
  case Role::Machine: {
    if (!machine.valid) {
      return formatText(tr("%s: makes nothing"), name.c_str());
    }
    if (machine.generates > 0.0f) {
      PowerNetwork const &network = networks[static_cast<std::size_t>(std::max(machine.network, 0))];
      std::string text = name + ": ";
      if (!hasFuel(machine)) {
        text += formatText(tr("no fuel (needs %s)"), itemName(machine.fuelKind).c_str());
      } else {
        text += formatText(tr("gives %d of %d power"), static_cast<int>(std::lround(machine.generates * machine.load)), static_cast<int>(std::lround(machine.generates)));
        text += formatText(tr(" (%d asked for in its network)"), static_cast<int>(std::lround(network.demand)));
      }
      if (!machine.stored.empty()) {
        text += formatText(tr(" (has %s)"), list(machine.stored).c_str());
      }
      return text;
    }
    std::string text = name + ": ";
    std::size_t made = machine.mining ? 1 : 0;
    for (Term const &term : machine.makes) {
      made += term.count;
    }
    if (machine.waiting.size() > made) {
      text += tr("blocked");
    } else if (machine.working && !hasFuel(machine)) {
      text += formatText(tr("out of fuel (needs %s)"), itemName(machine.fuelKind).c_str());
    } else if (machine.working) {
      text += formatText(tr("working %d%%"), static_cast<int>(100.0f * std::min(machine.timer / machine.time, 1.0f)));
    } else if (machine.burns && !hasFuel(machine)) {
      text += formatText(tr("needs fuel (%s)"), itemName(machine.fuelKind).c_str());
    } else {
      std::string needs;
      for (Term const &term : machine.needs) {
        needs += std::string(needs.empty() ? "" : ", ") + std::to_string(term.count) + " " + itemName(term.kind);
      }
      text += needs.empty() ? std::string(machine.mining && machine.noOre ? tr("no ore in reach") : tr("idle")) : formatText(tr("waiting for %s"), needs.c_str());
    }
    if (!machine.stored.empty()) {
      text += formatText(tr(" (has %s)"), list(machine.stored).c_str());
    }
    if ((machine.mining || !machine.makes.empty()) && !machine.waiting.empty()) {
      text += formatText(tr(" (%zu to put out)"), machine.waiting.size());
    }
    if (machine.power > 0.0f && machine.satisfaction <= 0.0f) {
      text += machine.wires.empty() ? tr(" (no power: not joined to a generator)") : tr(" (no power)");
    } else if (machine.power > 0.0f && machine.working && machine.satisfaction < 0.999f) {
      text += formatText(tr(" (low power: %d%%)"), static_cast<int>(std::lround(100.0f * machine.satisfaction)));
    }
    if (!machine.out.empty() && std::ranges::none_of(machine.out, [](Port const &port) { return port.link != 0; })) {
      text += tr(" (nothing joined to its output)");
    }
    return text;
  }
  case Role::Chest: {
    if (machine.depot) {
      return formatText(tr("%s: uses up what comes to it, for the objectives"), name.c_str());
    }
    std::string text = machine.stored.empty() ? formatText(tr("%s: empty"), name.c_str()) : name + ": " + list(machine.stored);
    if (!machine.out.empty() && std::ranges::none_of(machine.out, [](Port const &port) { return port.link != 0; })) {
      text += tr(" (nothing joined to its output)");
    }
    return text;
  }
  default:
    return std::string();
  }
}

std::string Factory::getName(uint32_t propId) {
  sync();
  auto found = machines.find(propId);
  return found == machines.end() ? std::string() : std::string(tr(props.getKinds()[props.all()[found->second.propIndex].kind].name.c_str()));
}

bool Factory::holdsItems(uint32_t propId) {
  sync();
  auto found = machines.find(propId);
  return found != machines.end() && (found->second.role == Role::Chest || found->second.role == Role::Machine);
}

std::map<uint32_t, uint32_t> Factory::getHeld(uint32_t propId) {
  sync();
  std::map<uint32_t, uint32_t> held;
  auto found = machines.find(propId);
  if (found != machines.end() && (found->second.role == Role::Chest || found->second.role == Role::Machine)) {
    held = found->second.stored;
    for (uint32_t kind : found->second.waiting) {
      ++held[kind];
    }
  }
  return held;
}

uint32_t Factory::getRoom(uint32_t propId, uint32_t itemKind) {
  sync();
  auto found = machines.find(propId);
  if (found == machines.end()) {
    return 0;
  }
  Machine const &machine = found->second;
  auto held = machine.stored.find(itemKind);
  uint32_t const have = held == machine.stored.end() ? 0 : held->second;
  if (machine.role == Role::Chest) {
    return machine.depot ? MAX_HELD : MAX_HELD - std::min(have, MAX_HELD);
  }
  if (machine.role == Role::Machine && machine.valid) {
    if (machine.burns && itemKind == machine.fuelKind) {
      return std::max(FUEL_CAPACITY, have) - have;
    }
    for (Term const &need : machine.needs) {
      if (need.kind == itemKind) {
        return std::max(need.count * INPUT_ROUNDS, have) - have;
      }
    }
  }
  return 0;
}

uint32_t Factory::take(uint32_t propId, uint32_t itemKind, uint32_t count) {
  sync();
  auto found = machines.find(propId);
  if (found == machines.end() || (found->second.role != Role::Chest && found->second.role != Role::Machine)) {
    return 0;
  }
  Machine &machine = found->second;
  uint32_t taken = 0;
  auto held = machine.stored.find(itemKind);
  if (held != machine.stored.end()) {
    taken = std::min(count, held->second);
    held->second -= taken;
    if (held->second == 0) {
      machine.stored.erase(held);
    }
  }
  // What a machine made and has not put out comes after what it took.
  for (auto it = machine.waiting.begin(); it != machine.waiting.end() && taken < count;) {
    if (*it == itemKind) {
      it = machine.waiting.erase(it);
      ++taken;
    } else {
      ++it;
    }
  }
  return taken;
}

uint32_t Factory::put(uint32_t propId, uint32_t itemKind, uint32_t count) {
  uint32_t const accepted = std::min(count, getRoom(propId, itemKind));
  if (accepted > 0) {
    Machine &machine = machines.at(propId);
    if (machine.depot) {
      // (What is put into a depot by hand is delivered, as what comes on a belt is.)
      for (uint32_t i = 0; i < accepted && deliveryHandler; ++i) {
        deliveryHandler(itemKind);
      }
    } else {
      machine.stored[itemKind] += accepted;
    }
  }
  return accepted;
}

std::map<uint32_t, uint32_t> Factory::takeAll(uint32_t propId) {
  sync();
  std::map<uint32_t, uint32_t> everything;
  auto found = machines.find(propId);
  if (found == machines.end()) {
    return everything;
  }
  Machine &machine = found->second;
  everything = std::move(machine.stored);
  machine.stored.clear();
  for (uint32_t kind : machine.waiting) {
    ++everything[kind];
  }
  machine.waiting.clear();
  for (BeltItem const &item : machine.items) {
    ++everything[item.kind];
  }
  machine.items.clear();
  if (machine.working) {
    for (Term const &need : machine.needs) {
      everything[need.kind] += need.count;
    }
    machine.working = false;
    machine.timer = 0.0f;
  }
  return everything;
}

void Factory::write(BinaryWriter &out) {
  sync();
  auto const &kinds = props.getKinds();
  auto kindId = [&](uint32_t kind) { return kind < kinds.size() ? kinds[kind].id : std::string(); };
  out.writeU32(static_cast<uint32_t>(order.size()));
  for (uint32_t id : order) {
    Machine const &machine = machines.at(id);
    out.writeU32(id);
    out.writeF32(machine.timer);
    out.writeBool(machine.working);
    out.writeU32(machine.turn);
    out.writeU32(static_cast<uint32_t>(machine.items.size()));
    for (BeltItem const &item : machine.items) {
      out.writeF32(item.position);
      out.writeString(kindId(item.kind));
      out.writeU8(item.entry);
      out.writeU8(item.exit);
    }
    out.writeU32(static_cast<uint32_t>(machine.stored.size()));
    for (auto const &[kind, count] : machine.stored) {
      out.writeString(kindId(kind));
      out.writeU32(count);
    }
    out.writeU32(static_cast<uint32_t>(machine.waiting.size()));
    for (uint32_t kind : machine.waiting) {
      out.writeString(kindId(kind));
    }
    // (From the third version on: the block a machine that digs is using up, and the item of its round.)
    out.writeBool(machine.digging.has_value());
    glm::ivec3 const digging = machine.digging.value_or(glm::ivec3(0));
    out.writeI32(digging.x);
    out.writeI32(digging.y);
    out.writeI32(digging.z);
    out.writeString(kindId(machine.workItem));
    // (From the fourth version on: how much of the fuel being burned is left.)
    out.writeF32(machine.fuelLeft);
  }
  // And after the machines, the blocks that have been dug into but are not used up.
  out.writeU32(static_cast<uint32_t>(partial.size()));
  for (auto const &[block, left] : partial) {
    out.writeI32(block[0]);
    out.writeI32(block[1]);
    out.writeI32(block[2]);
    out.writeU32(left);
  }
}

void Factory::read(BinaryReader &in, uint32_t version) {
  if (version == 1) {
    return; // (from the first factory, whose belts had one way in and one out and whose miners had a timer: its items are not carried over)
  }
  if (version != 2 && version != 3 && version != SAVE_VERSION) {
    throw std::runtime_error("the saved factory has an unknown format!");
  }
  sync();
  // Everything is read before anything is changed.
  struct Saved {
    float timer = 0.0f;
    bool working = false;
    uint32_t turn = 0;
    std::optional<glm::ivec3> digging;
    std::optional<uint32_t> workItem;
    float fuelLeft = 0.0f;
    std::vector<BeltItem> items;
    std::map<uint32_t, uint32_t> stored;
    std::deque<uint32_t> waiting;
  };
  auto const &kinds = props.getKinds();
  auto itemKind = [&](std::string const &id) -> std::optional<uint32_t> {
    std::optional<uint32_t> kind = props.findKind(id);
    return kind && kinds[*kind].machine.role == Role::Item ? kind : std::nullopt;
  };
  auto damaged = [](char const *what) { return std::runtime_error(std::string("the saved factory is damaged (") + what + ")"); };
  std::unordered_map<uint32_t, Saved> saved;
  uint32_t const count = in.readU32();
  if (count > MAX_SAVED_ENTRIES) {
    throw damaged("too many machines");
  }
  for (uint32_t i = 0; i < count; ++i) {
    uint32_t const id = in.readU32();
    Saved entry;
    entry.timer = in.readF32();
    if (!std::isfinite(entry.timer) || entry.timer < 0.0f || entry.timer > 1.0e6f) {
      throw damaged("a number that cannot be");
    }
    entry.working = in.readBool();
    entry.turn = in.readU32();
    uint32_t const itemCount = in.readU32();
    if (itemCount > MAX_SAVED_ENTRIES) {
      throw damaged("too many items");
    }
    for (uint32_t j = 0; j < itemCount; ++j) {
      float const position = in.readF32();
      std::string const kindId = in.readString();
      uint8_t const entryPort = in.readU8();
      uint8_t const exitPort = in.readU8();
      if (!std::isfinite(position) || std::abs(position) > 1.0e4f) {
        throw damaged("a number that cannot be");
      }
      if (std::optional<uint32_t> kind = itemKind(kindId)) {
        entry.items.push_back({position, *kind, entryPort, exitPort});
      }
    }
    uint32_t const storedCount = in.readU32();
    if (storedCount > MAX_SAVED_ENTRIES) {
      throw damaged("too many kinds of item");
    }
    for (uint32_t j = 0; j < storedCount; ++j) {
      std::string const kindId = in.readString();
      uint32_t const stored = in.readU32();
      if (std::optional<uint32_t> kind = itemKind(kindId)) {
        entry.stored[*kind] += stored;
      }
    }
    uint32_t const waitingCount = in.readU32();
    if (waitingCount > MAX_SAVED_ENTRIES) {
      throw damaged("too many items waiting");
    }
    for (uint32_t j = 0; j < waitingCount; ++j) {
      if (std::optional<uint32_t> kind = itemKind(in.readString())) {
        entry.waiting.push_back(*kind);
      }
    }
    if (version >= 3) {
      bool const digging = in.readBool();
      glm::ivec3 block;
      block.x = in.readI32();
      block.y = in.readI32();
      block.z = in.readI32();
      entry.workItem = itemKind(in.readString());
      if (digging) {
        entry.digging = block;
      }
    }
    if (version >= 4) {
      entry.fuelLeft = in.readF32();
      if (!std::isfinite(entry.fuelLeft) || entry.fuelLeft < 0.0f || entry.fuelLeft > 1.0e6f) {
        throw damaged("a number that cannot be");
      }
    }
    saved[id] = std::move(entry);
  }

  std::map<std::array<int, 3>, uint32_t> savedPartial;
  if (version >= 3) {
    uint32_t const partialCount = in.readU32();
    if (partialCount > MAX_SAVED_ENTRIES) {
      throw damaged("too many blocks dug into");
    }
    for (uint32_t i = 0; i < partialCount; ++i) {
      std::array<int, 3> block;
      block[0] = in.readI32();
      block[1] = in.readI32();
      block[2] = in.readI32();
      uint32_t const left = in.readU32();
      if (left == 0 || left > MAX_SAVED_ENTRIES) {
        throw damaged("a number that cannot be");
      }
      savedPartial[block] = left;
    }
  }
  partial = std::move(savedPartial);

  for (auto &[id, machine] : machines) {
    auto found = saved.find(id);
    if (found == saved.end()) {
      continue;
    }
    Saved &entry = found->second;
    machine.timer = machine.role == Role::Machine || machine.role == Role::Chest ? std::min(entry.timer, machine.time) : 0.0f;
    machine.working = machine.role == Role::Machine && machine.valid && entry.working;
    if (machine.mining) {
      // A machine that digs goes on with its round only if it knows what the round gives (a save from before it dug starts the round again).
      machine.working = machine.working && entry.workItem.has_value();
      machine.workItem = entry.workItem.value_or(0);
      machine.digging = entry.digging;
      machine.noOre = false;
      machine.retry = 0.0f;
    }
    machine.fuelLeft = machine.burns ? std::min(entry.fuelLeft, machine.burn) : 0.0f;
    machine.turn = machine.out.empty() ? 0 : entry.turn % static_cast<uint32_t>(machine.out.size());
    machine.items.clear();
    if (machine.role == Role::Belt) {
      // (An item whose ports are not there any more, because the model changed, is dropped; the others are put inside their belt.)
      for (BeltItem item : entry.items) {
        if (item.entry >= machine.in.size()) {
          continue;
        }
        if (item.exit != UNDECIDED && item.exit >= machine.out.size()) {
          item.exit = machine.out.size() == 1 ? 0 : UNDECIDED;
        }
        item.position = std::clamp(item.position, -machine.in[item.entry].reach, endOf(machine, item));
        machine.items.push_back(item);
      }
      std::ranges::stable_sort(machine.items, [](BeltItem const &a, BeltItem const &b) { return a.position > b.position; });
    }
    machine.stored = machine.role == Role::Belt ? std::map<uint32_t, uint32_t>() : std::move(entry.stored);
    machine.waiting = machine.role == Role::Machine ? std::move(entry.waiting) : std::deque<uint32_t>();
  }
}

std::size_t Factory::getMachineCount() {
  sync();
  return machines.size();
}

std::size_t Factory::getItemCount() {
  sync();
  std::size_t total = 0;
  for (auto const &[id, machine] : machines) {
    total += machine.items.size();
  }
  return total;
}

uint32_t Factory::getNext(uint32_t propId, std::size_t outputPort) {
  sync();
  auto found = machines.find(propId);
  return found == machines.end() || outputPort >= found->second.out.size() ? 0 : found->second.out[outputPort].link;
}

uint32_t Factory::getStored(uint32_t propId, uint32_t itemKind) {
  sync();
  auto found = machines.find(propId);
  if (found == machines.end()) {
    return 0;
  }
  auto stored = found->second.stored.find(itemKind);
  return stored == found->second.stored.end() ? 0 : stored->second;
}

float Factory::getSatisfaction(uint32_t propId) {
  sync();
  auto found = machines.find(propId);
  return found == machines.end() ? 1.0f : (found->second.power > 0.0f ? found->second.satisfaction : 1.0f);
}

float Factory::getLoad(uint32_t propId) {
  sync();
  auto found = machines.find(propId);
  return found == machines.end() ? 0.0f : found->second.load;
}

float Factory::getNetworkSupply(uint32_t propId) {
  sync();
  auto found = machines.find(propId);
  return found == machines.end() || found->second.network < 0 ? 0.0f : networks[static_cast<std::size_t>(found->second.network)].supply;
}

float Factory::getNetworkDemand(uint32_t propId) {
  sync();
  auto found = machines.find(propId);
  return found == machines.end() || found->second.network < 0 ? 0.0f : networks[static_cast<std::size_t>(found->second.network)].demand;
}

std::vector<uint32_t> Factory::getWires(uint32_t propId) {
  sync();
  auto found = machines.find(propId);
  return found == machines.end() ? std::vector<uint32_t>() : found->second.wires;
}

float Factory::getPhase(uint32_t propId) {
  sync();
  auto found = machines.find(propId);
  return found == machines.end() ? 0.0f : found->second.phase;
}

float Factory::getFuelLeft(uint32_t propId) {
  sync();
  auto found = machines.find(propId);
  return found == machines.end() ? 0.0f : found->second.fuelLeft;
}

std::size_t Factory::getItemsOn(uint32_t propId) {
  sync();
  auto found = machines.find(propId);
  return found == machines.end() ? 0 : found->second.items.size();
}

std::size_t Factory::getWaiting(uint32_t propId) {
  sync();
  auto found = machines.find(propId);
  return found == machines.end() ? 0 : found->second.waiting.size();
}

std::vector<float> Factory::getItemPositions(uint32_t propId) {
  sync();
  std::vector<float> positions;
  auto found = machines.find(propId);
  if (found != machines.end()) {
    for (BeltItem const &item : found->second.items) {
      positions.push_back(item.position);
    }
  }
  return positions;
}
