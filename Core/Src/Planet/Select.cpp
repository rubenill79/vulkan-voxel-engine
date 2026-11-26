#include "Planet/Select.hpp"

#include <algorithm>
#include <cmath>
#include <set>

#include "Assert/Assert.hpp"
#include "Math/TrigDouble.hpp"

namespace planet {

namespace {

/** The closest a camera is taken to be to a tile's sphere: inside it, a tile is as near as it can be and its cells are as wide as they look from here. */
constexpr double nearestDistance = 1.0e-3;

double dot(glm::dvec3 const &a, glm::dvec3 const &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
double length(glm::dvec3 const &a) { return std::sqrt(dot(a, a)); }
glm::dvec3 cross(glm::dvec3 const &a, glm::dvec3 const &b) { return glm::dvec3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }

double tangentOfHalf(double angle) {
  double sine = 0.0;
  double cosine = 1.0;
  math::sincos(angle * 0.5, sine, cosine);
  return sine / cosine;
}

/** The camera's axes and the slopes of the view's side planes, made once for a selection. */
struct View {
  glm::dvec3 position;
  glm::dvec3 right;
  glm::dvec3 up;
  glm::dvec3 forward;
  double tanHorizontal = 0.0;
  double tanVertical = 0.0;
  double normHorizontal = 1.0; // sqrt(1 + tan^2): turns the plane's equation into a distance
  double normVertical = 1.0;
  double pixelsPerRadian = 1.0;
};

View makeView(SelectionCamera const &camera) {
  View view;
  view.position = camera.position;
  view.forward = camera.forward;
  glm::dvec3 const right = cross(camera.forward, camera.up);
  double const rightLength = length(right);
  view.right = rightLength > 0.0 ? glm::dvec3(right.x / rightLength, right.y / rightLength, right.z / rightLength) : glm::dvec3(1.0, 0.0, 0.0);
  view.up = cross(view.right, view.forward);
  view.tanVertical = tangentOfHalf(camera.verticalFov);
  view.tanHorizontal = view.tanVertical * camera.aspect;
  view.normHorizontal = std::sqrt(1.0 + view.tanHorizontal * view.tanHorizontal);
  view.normVertical = std::sqrt(1.0 + view.tanVertical * view.tanVertical);
  view.pixelsPerRadian = camera.viewportHeight / (2.0 * view.tanVertical);
  return view;
}

bool outside(View const &view, BoundingSphere const &sphere) {
  glm::dvec3 const relative = sphere.centre - view.position;
  if (length(relative) <= sphere.radius) {
    return false; // the camera is inside the sphere: some of it is in front of it whatever way it looks
  }
  double const x = dot(relative, view.right);
  double const y = dot(relative, view.up);
  double const z = dot(relative, view.forward);
  double const reachH = sphere.radius * view.normHorizontal;
  double const reachV = sphere.radius * view.normVertical;
  return (z * view.tanHorizontal - x) < -reachH || (z * view.tanHorizontal + x) < -reachH || (z * view.tanVertical - y) < -reachV || (z * view.tanVertical + y) < -reachV;
}

} // namespace

Relief reliefBound(Shape const &shape, TileKey key, ReliefLookup const &known) {
  if (known) {
    for (TileKey at = key;; at = parentOf(at)) {
      if (std::optional<Relief> const own = known(at)) {
        return widenedRelief(shape, cellSize(shape, at), *own);
      }
      if (at.level == 0) {
        break;
      }
    }
  }
  return fullRelief(shape);
}

bool belowHorizon(Shape const &shape, glm::dvec3 const &cameraPosition, BoundingSphere const &sphere) {
  double const core = shape.radius + static_cast<double>(fullRelief(shape).lowest);
  double const cameraDistance = length(cameraPosition);
  double const centreDistance = length(sphere.centre);
  if (!(cameraDistance > core) || !(centreDistance > sphere.radius)) {
    return false; // a camera in the core sees no horizon, and a sphere that holds the planet's centre has no direction
  }
  double const highest = centreDistance + sphere.radius;
  // The angles, at the planet's centre, between the camera's direction and the sphere's: how far apart they are, how far round the sphere reaches, and how far each end
  // can see past the core (a camera or a point at radius r sees the core's surface out to acos(core / r) from its own direction).
  double const apart = math::atan2(length(cross(cameraPosition, sphere.centre)), dot(cameraPosition, sphere.centre));
  double const reach = math::atan2(sphere.radius, std::sqrt(centreDistance * centreDistance - sphere.radius * sphere.radius));
  double const cameraSees = math::atan2(std::sqrt(cameraDistance * cameraDistance - core * core), core);
  double const pointSees = highest > core ? math::atan2(std::sqrt(highest * highest - core * core), core) : 0.0;
  return apart - reach > cameraSees + pointSees;
}

bool outsideFrustum(SelectionCamera const &camera, BoundingSphere const &sphere) { return outside(makeView(camera), sphere); }

Selection selectTiles(Shape const &shape, SelectionCamera const &camera, SelectionOptions const &options, ReliefLookup const &known, std::span<TileKey const> previous) {
  ENGINE_ASSERT(!checkShape(shape), "the shape passes checkShape");
  View const view = makeView(camera);

  // The tiles that were split last time: every proper ancestor of a leaf of the previous selection.
  std::set<TileKey> wasSplit;
  for (TileKey const leaf : previous) {
    if (!isValid(leaf)) {
      continue;
    }
    for (TileKey at = leaf; at.level > 0;) {
      at = parentOf(at);
      if (!wasSplit.insert(at).second) {
        break; // this one and everything above it are in already
      }
    }
  }

  Selection result;
  SelectionStats &stats = result.stats;
  std::vector<TileKey> frontier;
  for (unsigned face = 0; face < faceCount; ++face) {
    frontier.push_back(TileKey{static_cast<std::uint8_t>(face), 0, 0, 0});
  }
  while (!frontier.empty()) {
    std::vector<TileKey> next;
    for (std::size_t n = 0; n < frontier.size(); ++n) {
      TileKey const key = frontier[n];
      ++stats.visited;
      BoundingSphere const sphere = tileBoundingSphere(shape, key, reliefBound(shape, key, known));
      if (options.cullHorizon && belowHorizon(shape, camera.position, sphere)) {
        ++stats.culledHorizon;
        continue;
      }
      if (options.cullFrustum && outside(view, sphere)) {
        ++stats.culledFrustum;
        continue;
      }
      bool split = false;
      if (key.level < shape.finestLevel) {
        double const distance = std::max(length(camera.position - sphere.centre) - sphere.radius, nearestDistance);
        double const pixels = cellSize(shape, key) * view.pixelsPerRadian / distance;
        double const threshold = options.pixelsPerCell * (wasSplit.contains(key) ? options.hysteresis : 1.0);
        split = pixels > threshold;
        if (split) {
          // The leaves so far, the children already waiting, a leaf at least for each tile still to be looked at, and this tile's four children.
          std::size_t const committed = result.leaves.size() + next.size() + (frontier.size() - n - 1) + 4;
          if (committed > options.maxTiles) {
            split = false;
            stats.capped = true;
          }
        }
      }
      if (split) {
        for (unsigned quadrant = 0; quadrant < 4; ++quadrant) {
          next.push_back(childOf(key, quadrant));
        }
      } else {
        result.leaves.push_back(key);
      }
    }
    frontier = std::move(next);
  }
  std::stable_sort(result.leaves.begin(), result.leaves.end());
  stats.leaves = result.leaves.size();
  for (TileKey const leaf : result.leaves) {
    ++stats.perLevel[leaf.level];
  }
  return result;
}

std::vector<TileKey> wantedTiles(Shape const &shape, std::span<TileKey const> leaves, unsigned ancestorLevels, std::uint8_t baseLevels, glm::dvec3 const &position) {
  std::set<TileKey> keys;
  for (TileKey const leaf : leaves) {
    TileKey at = leaf;
    for (unsigned depth = 0;; ++depth) {
      if (!keys.insert(at).second || at.level == 0 || depth >= ancestorLevels) {
        break; // this one and everything above it that this walk would add are in already
      }
      at = parentOf(at);
    }
  }
  for (unsigned face = 0; face < faceCount; ++face) {
    for (unsigned level = 0; level <= baseLevels; ++level) {
      std::uint32_t const side = std::uint32_t{1} << level;
      for (std::uint32_t i = 0; i < side; ++i) {
        for (std::uint32_t j = 0; j < side; ++j) {
          keys.insert(TileKey{static_cast<std::uint8_t>(face), static_cast<std::uint8_t>(level), i, j});
        }
      }
    }
  }
  struct Item {
    TileKey key;
    double distance;
  };
  std::vector<Item> items;
  items.reserve(keys.size());
  for (TileKey const key : keys) {
    items.push_back({key, length(tileCentreDirection(key, shape.cells) * shape.radius - position)});
  }
  std::stable_sort(items.begin(), items.end(), [](Item const &a, Item const &b) {
    if (a.key.level != b.key.level) {
      return a.key.level < b.key.level;
    }
    if (a.distance != b.distance) {
      return a.distance < b.distance;
    }
    return a.key < b.key;
  });
  std::vector<TileKey> result;
  result.reserve(items.size());
  for (Item const &item : items) {
    result.push_back(item.key);
  }
  return result;
}

Cover coverWithReady(std::span<TileKey const> wanted, std::function<bool(TileKey)> const &ready) {
  Cover cover;
  std::set<TileKey> standIns;
  for (TileKey const leaf : wanted) {
    if (ready(leaf)) {
      continue;
    }
    bool found = false;
    for (TileKey at = leaf; at.level > 0;) {
      at = parentOf(at);
      if (ready(at)) {
        standIns.insert(at);
        found = true;
        break;
      }
    }
    if (!found) {
      ++cover.holes;
    }
  }
  // A stand-in under another stand-in is not drawn: the coarser one already covers its area.
  std::set<TileKey> kept;
  for (TileKey const standIn : standIns) {
    bool covered = false;
    for (TileKey at = standIn; at.level > 0 && !covered;) {
      at = parentOf(at);
      covered = standIns.contains(at);
    }
    if (!covered) {
      kept.insert(standIn);
    }
  }
  cover.standIns = kept.size();
  cover.draw.assign(kept.begin(), kept.end());
  for (TileKey const leaf : wanted) {
    if (!ready(leaf)) {
      continue;
    }
    bool covered = false;
    for (TileKey at = leaf; at.level > 0 && !covered;) {
      at = parentOf(at);
      covered = kept.contains(at);
    }
    if (!covered) {
      cover.draw.push_back(leaf);
    }
  }
  std::stable_sort(cover.draw.begin(), cover.draw.end());
  return cover;
}

} // namespace planet
