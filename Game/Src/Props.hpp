#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <glm/glm.hpp>

#include "Engine/BinaryIO.hpp"
#include "MachineSpec.hpp"
#include "ModelLight.hpp"
#include "Engine/ModelRenderer.hpp"
#include "Engine/Ray.hpp"
#include "Engine/Renderer.hpp"

/** @brief Some items: (item kind, how many) pairs, the kind being an index into Props::getKinds(). */
using ItemCounts = std::vector<std::pair<uint32_t, uint32_t>>;

/**
 * @brief A kind of thing that can be put anywhere in the world: a model, and how big it is made (see Content's models).
 */
struct PropKind {
  /** @brief What a saved world calls it (the model file's name in lower case). */
  std::string id;
  /** @brief What the Build menu calls it. */
  std::string name;
  std::shared_ptr<Model const> model;
  /** @brief How much bigger than the file it is made. */
  float scale = 1.0f;
  /** @brief Whether the Build menu offers it (one that is not can still be in a saved world). */
  bool placeable = true;
  /** @brief What it does in the factory (see Factory); nothing, for a thing that is only there to look at. */
  MachineSpec machine;
  /** @brief The light it gives (a lamp): every one placed shines on the world. */
  std::optional<ModelLight> light;
};

/**
 * @brief One placed thing: where it is (free, not on the block grid), which way it faces and how big it is.
 */
struct Prop {
  uint32_t kind = 0;
  /** @brief Where the model's own origin is, in the world. */
  glm::vec3 position{0.0f};
  /** @brief Its turn about the vertical, in radians. */
  float yaw = 0.0f;
  /** @brief How much bigger than the kind's own size (1: as it is). */
  float scale = 1.0f;
  /** @brief Which one it is, for as long as it is there: given by Props::add() (0 is none), and kept in a saved world. What the factory remembers of it is kept by this. */
  uint32_t id = 0;
};

/**
 * @brief The things placed in the world, and the kinds that can be placed.
 *
 * Every prop is drawn every frame (the renderer leaves out what the camera does not see), and one is found by the ray of the cursor by testing
 * the box of each. That is enough for a few thousand; a world with many more wants these in a grid.
 */
class Props {
public:
  /**
   * @brief Add a kind that can be placed.
   * @param kind The kind.
   * @return Its number.
   */
  uint32_t addKind(PropKind kind);

  /** @brief The kinds, in the order they were added. */
  std::vector<PropKind> const &getKinds() const { return kinds; }

  /** @brief Find a kind by its id, if there is one. */
  std::optional<uint32_t> findKind(std::string const &id) const;

  /**
   * @brief What placing a model costs, as the items it names (a term whose item is not a model with role = item is left out).
   * @param kind The model's kind.
   * @return The items; empty if it is free.
   */
  ItemCounts costOf(uint32_t kind) const;

  /**
   * @brief Put a prop into the world.
   * @param prop The prop (its id is ignored).
   * @return The id it was given, which no other prop that is there has.
   */
  uint32_t add(Prop prop);

  /** @brief Take a prop out of the world (the numbers of the others may change). */
  void remove(std::size_t index);

  /** @brief Take all of them out. */
  void clear();

  /** @brief A number that goes up whenever a prop is put in, taken out or the props are replaced: whoever keeps something about them checks it. */
  uint64_t getRevision() const { return revision; }

  /** @brief A number that goes up whenever the props are all replaced (a new world, a load): the ids that were are not the ones that are. */
  uint64_t getGeneration() const { return generation; }

  /** @brief How many there are. */
  std::size_t size() const { return props.size(); }

  /** @brief The props, for reading. */
  std::vector<Prop> const &all() const { return props; }

  /**
   * @brief Work out where and how a prop is put when it is placed against the face of a block (or anything else with a flat face that looks along an axis).
   * @param kind Which kind.
   * @param point Where on the face the cursor points, in the world.
   * @param normal The direction the face looks (an axis, positive or negative; zero: it is placed at the point as it is).
   * @param yaw The prop's turn about the vertical, in radians.
   * @param scale How much bigger than the kind's own size.
   * @param snap What its position along the face is rounded to, in blocks (0: not rounded). Out of the face it is never rounded: the prop
   * rests on the face, or against it (its box is pushed out of the block far enough that it does not reach in).
   * @return The prop.
   */
  Prop placeAgainst(uint32_t kind, glm::vec3 const &point, glm::ivec3 const &normal, float yaw, float scale, float snap) const;

  /**
   * @brief The matrix that puts a prop's model where it is: from the model's space to the world's.
   */
  glm::mat4 transformOf(Prop const &prop) const;

  /**
   * @brief The eight corners of the box that holds a prop, in the world: corner c is at the low x if bit 0 of c is clear, the low y if bit 1 is, the low z if
   * bit 2 is.
   */
  std::array<glm::vec3, 8> cornersOf(Prop const &prop) const;

  /** @brief The prop a ray hits first. */
  struct Hit {
    std::size_t index;
    float distance;
  };

  /**
   * @brief Find the prop a ray hits first (the ray has to meet the box that holds it).
   * @param ray The ray (its direction is a unit vector).
   * @param maxDistance How far along it to look.
   * @return The prop, or nothing.
   */
  std::optional<Hit> pick(Ray const &ray, float maxDistance) const;

  /**
   * @brief Give the renderer all the props for this frame (it forgets them afterwards: call it every frame).
   * @param renderer The renderer.
   */
  void draw(Renderer &renderer) const;

  /** @brief The version of the format write() makes (the save section's version). */
  static constexpr uint32_t SAVE_VERSION = 2;

  /** @brief Write the props (by the id of their kinds, so that adding a model does not change what a world means). */
  void write(BinaryWriter &out) const;

  /**
   * @brief Replace the props with those that were written. A prop whose kind is not here any more (its file was taken away) is left out, and said so.
   * @param in The data.
   * @param version The version it was written in (1: from before the props had ids, which are given in the order they were written).
   * @throws std::runtime_error If the data is cut short or wrong; nothing has changed then.
   */
  void read(BinaryReader &in, uint32_t version = SAVE_VERSION);

private:
  std::vector<PropKind> kinds;
  std::vector<Prop> props;
  uint32_t nextId = 1;
  uint64_t revision = 0;
  uint64_t generation = 0;
};

/**
 * @brief Draw the twelve edges of a box of corners (see Props::cornersOf()) as debug lines.
 */
void addBoxLines(Renderer &renderer, std::array<glm::vec3, 8> const &corners, glm::vec3 const &color);
