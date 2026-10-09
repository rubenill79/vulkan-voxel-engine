#include "Props.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>
#include <utility>

#include <glm/gtc/matrix_transform.hpp>

namespace {

// A saved world cannot hold more than this many (a damaged count would otherwise ask for gigabytes).
constexpr uint32_t MAX_SAVED_PROPS = 4'000'000;

// The box is tested a little bigger than the model, so that a thin one can still be aimed at.
constexpr float PICK_MARGIN = 0.03f;

} // namespace

uint32_t Props::addKind(PropKind kind) {
  kinds.push_back(std::move(kind));
  return static_cast<uint32_t>(kinds.size() - 1);
}

std::optional<uint32_t> Props::findKind(std::string const &id) const {
  for (std::size_t i = 0; i < kinds.size(); ++i) {
    if (kinds[i].id == id) {
      return static_cast<uint32_t>(i);
    }
  }
  return std::nullopt;
}

ItemCounts Props::costOf(uint32_t kind) const {
  ItemCounts cost;
  if (kind >= kinds.size()) {
    return cost;
  }
  for (RecipeTerm const &term : kinds[kind].machine.cost) {
    std::optional<uint32_t> item = findKind(term.item);
    if (item && kinds[*item].machine.role == Role::Item) {
      cost.emplace_back(*item, std::max(term.count, 1u));
    }
  }
  return cost;
}

uint32_t Props::add(Prop prop) {
  prop.id = nextId++;
  props.push_back(prop);
  ++revision;
  return prop.id;
}

void Props::remove(std::size_t index) {
  if (index < props.size()) {
    props[index] = props.back();
    props.pop_back();
    ++revision;
  }
}

void Props::clear() {
  props.clear();
  ++revision;
  ++generation; // (the ids go on from where they were: the new ones are not the old ones)
}

Prop Props::placeAgainst(uint32_t kind, glm::vec3 const &point, glm::ivec3 const &normal, float yaw, float scale, float snap) const {
  Prop prop{.kind = kind, .position = point, .yaw = yaw, .scale = scale};
  if (snap > 0.0f) {
    for (int axis = 0; axis < 3; ++axis) {
      if (normal[axis] == 0) {
        prop.position[axis] = std::round(prop.position[axis] / snap) * snap;
      }
    }
  }
  if (normal != glm::ivec3(0)) {
    int const axis = normal.x != 0 ? 0 : (normal.y != 0 ? 1 : 2);
    float const sign = normal[axis] > 0 ? 1.0f : -1.0f;
    float behind = 0.0f; // how far the box reaches into the block
    for (glm::vec3 const &corner : cornersOf(prop)) {
      behind = std::min(behind, sign * (corner[axis] - prop.position[axis]));
    }
    prop.position[axis] -= sign * behind;
  }
  return prop;
}

glm::mat4 Props::transformOf(Prop const &prop) const {
  float const scale = prop.scale * (prop.kind < kinds.size() ? kinds[prop.kind].scale : 1.0f);
  glm::mat4 transform = glm::translate(glm::mat4(1.0f), prop.position);
  transform = glm::rotate(transform, prop.yaw, glm::vec3(0.0f, 0.0f, 1.0f));
  return glm::scale(transform, glm::vec3(scale));
}

std::array<glm::vec3, 8> Props::cornersOf(Prop const &prop) const {
  std::array<glm::vec3, 8> corners{};
  if (prop.kind >= kinds.size()) {
    corners.fill(prop.position);
    return corners;
  }
  glm::vec3 const low = kinds[prop.kind].model->getBoundsMin();
  glm::vec3 const high = kinds[prop.kind].model->getBoundsMax();
  glm::mat4 const transform = transformOf(prop);
  for (int c = 0; c < 8; ++c) {
    glm::vec3 const local((c & 1) ? high.x : low.x, (c & 2) ? high.y : low.y, (c & 4) ? high.z : low.z);
    corners[static_cast<std::size_t>(c)] = glm::vec3(transform * glm::vec4(local, 1.0f));
  }
  return corners;
}

std::optional<Props::Hit> Props::pick(Ray const &ray, float maxDistance) const {
  std::optional<Hit> best;
  for (std::size_t i = 0; i < props.size(); ++i) {
    Prop const &prop = props[i];
    if (prop.kind >= kinds.size()) {
      continue;
    }
    // The ray in the model's own space (the same distance along it, whatever the scale), against the model's box.
    glm::mat4 const inverse = glm::inverse(transformOf(prop));
    glm::vec3 const origin = glm::vec3(inverse * glm::vec4(ray.origin, 1.0f));
    glm::vec3 const direction = glm::vec3(inverse * glm::vec4(ray.direction, 0.0f));
    glm::vec3 const low = kinds[prop.kind].model->getBoundsMin() - PICK_MARGIN;
    glm::vec3 const high = kinds[prop.kind].model->getBoundsMax() + PICK_MARGIN;
    float enter = 0.0f;
    float leave = maxDistance;
    bool hit = true;
    for (int axis = 0; axis < 3 && hit; ++axis) {
      if (std::abs(direction[axis]) < 1e-9f) {
        hit = origin[axis] >= low[axis] && origin[axis] <= high[axis];
        continue;
      }
      float a = (low[axis] - origin[axis]) / direction[axis];
      float b = (high[axis] - origin[axis]) / direction[axis];
      if (a > b) {
        std::swap(a, b);
      }
      enter = std::max(enter, a);
      leave = std::min(leave, b);
      hit = enter <= leave;
    }
    if (hit && (!best || enter < best->distance)) {
      best = Hit{i, enter};
    }
  }
  return best;
}

void Props::draw(Renderer &renderer) const {
  for (Prop const &prop : props) {
    if (prop.kind < kinds.size()) {
      glm::mat4 const transform = transformOf(prop);
      renderer.drawModel(*kinds[prop.kind].model, transform);
      if (std::optional<ModelLight> const &light = kinds[prop.kind].light) {
        // The light is where its bulb is, and as big as the model is made.
        float const scale = prop.scale * kinds[prop.kind].scale;
        renderer.addPointLight(PointLight{.position = glm::vec3(transform * glm::vec4(light->offset, 1.0f)),
                                          .radius = light->radius * scale,
                                          .color = light->color * light->intensity});
      }
    }
  }
}

void Props::write(BinaryWriter &out) const {
  out.writeU32(static_cast<uint32_t>(props.size()));
  for (Prop const &prop : props) {
    out.writeU32(prop.id);
    out.writeString(prop.kind < kinds.size() ? kinds[prop.kind].id : std::string());
    out.writeF32(prop.position.x);
    out.writeF32(prop.position.y);
    out.writeF32(prop.position.z);
    out.writeF32(prop.yaw);
    out.writeF32(prop.scale);
  }
}

void Props::read(BinaryReader &in, uint32_t version) {
  if (version != 1 && version != 2) {
    throw std::runtime_error("the saved models have an unknown format!");
  }
  uint32_t const count = in.readU32();
  if (count > MAX_SAVED_PROPS) {
    throw std::runtime_error("the saved models are damaged (too many of them)");
  }
  std::vector<Prop> loaded;
  loaded.reserve(std::min<std::size_t>(count, in.remaining() / 20 + 1));
  std::size_t missing = 0;
  std::set<uint32_t> ids;
  uint32_t highest = 0;
  for (uint32_t i = 0; i < count; ++i) {
    uint32_t const propId = version == 1 ? i + 1 : in.readU32();
    if (propId == 0 || !ids.insert(propId).second) {
      throw std::runtime_error("the saved models are damaged (a number that is not its own)");
    }
    highest = std::max(highest, propId);
    std::string const id = in.readString();
    Prop prop;
    prop.id = propId;
    prop.position.x = in.readF32();
    prop.position.y = in.readF32();
    prop.position.z = in.readF32();
    prop.yaw = in.readF32();
    prop.scale = in.readF32();
    if (!std::isfinite(prop.position.x) || !std::isfinite(prop.position.y) || !std::isfinite(prop.position.z) || !std::isfinite(prop.yaw) ||
        !(prop.scale > 0.0f && prop.scale < 1000.0f)) {
      throw std::runtime_error("the saved models are damaged (a number that cannot be)");
    }
    if (std::optional<uint32_t> kind = findKind(id)) {
      prop.kind = *kind;
      loaded.push_back(prop);
    } else {
      ++missing;
    }
  }
  if (missing > 0) {
    std::cerr << "Warning: " << missing << " saved models are of a kind that is not in the content folder any more, and were left out\n";
  }
  props = std::move(loaded);
  nextId = std::max(nextId, highest + 1);
  ++revision;
  ++generation;
}

void addBoxLines(Renderer &renderer, std::array<glm::vec3, 8> const &corners, glm::vec3 const &color) {
  for (int c = 0; c < 8; ++c) {
    for (int bit = 1; bit < 8; bit <<= 1) {
      if ((c & bit) == 0) {
        renderer.addDebugLine(corners[static_cast<std::size_t>(c)], corners[static_cast<std::size_t>(c | bit)], color);
      }
    }
  }
}
