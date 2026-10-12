#pragma once

#include <array>
#include <cstdint>
#include <optional>

#include <glm/glm.hpp>

#include "Engine/Frustum.hpp"
#include "Engine/Lighting.hpp"

/**
 * @brief Whether a box, seen from the sun (the shadow map's clip space), touches the outline of what is seen (SunShadow::hullEdges): if it lies outside one of the
 * polygon's edges, it does not.
 * @param shadow The frame's sun shadow.
 * @param boxMin The box's minimum corner, in world space.
 * @param boxMax Its maximum corner.
 * @return False only if the box is entirely outside the outline (always true when the outline isn't known).
 */
bool insideShadowHull(SunShadow const &shadow, glm::vec3 const &boxMin, glm::vec3 const &boxMax);

/**
 * @brief The part of the world that can cast a shadow that matters in a frame, made larger by a margin, so that a list of the chunks in it stays right for the frames
 * after it, while the camera and the sun move by less than the margin.
 *
 * What casts a shadow that matters (what the traced shadows' structures are made of) is what touches the sun's frustum and the outline of what is seen (World::cullRange()):
 * both follow the camera, so the list changed every frame. A region made with a margin admits every chunk that is within the margin of that, and holds() says, exactly,
 * whether what another frame's frustum and outline let through lies inside it (the corners of the part of the prism that is in the frustum are tested against it): then
 * every chunk that frame would have listed is in the list that was made from the region, and the list is kept. The check is geometry, not a guess about how far a camera
 * moves: a camera that turned fast, a sun that moved, a view that changed shape, all just fail it, and the list is made again.
 */
class CasterRegion {
public:
  CasterRegion() = default;

  /**
   * @param shadow The frame's sun shadow (its matrix gives the frustum; its outline is used when `useOutline`).
   * @param margin How far from the region, in blocks, a box is still admitted.
   * @param useOutline False to treat the outline as unknown (everything in the frustum counts).
   */
  CasterRegion(SunShadow const &shadow, float margin, bool useOutline);

  /** @brief Whether the region was made from a frame's shadow. */
  bool isValid() const { return frustum.has_value(); }

  /**
   * @brief Whether a box is within the margin of the region (the frustum's box test and the outline's test, on the box made larger by the margin).
   */
  bool admits(glm::vec3 const &boxMin, glm::vec3 const &boxMax) const;

  /**
   * @brief Whether every box that another frame's culling lets through (the planes of its frustum and the edges of its outline, tested as World::cullRange() tests
   * them: a box that is on the inside of each of them, not only one that touches the volume) is admitted by this region.
   * @param shadow The other frame's sun shadow.
   * @param shadowOutline Whether that frame's culling uses its outline.
   * @param boxHalfExtent The most a box reaches from its middle along each axis (half a chunk's width).
   */
  bool holds(SunShadow const &shadow, bool shadowOutline, float boxHalfExtent) const;

private:
  SunShadow shadow;
  float margin = 0.0f;
  std::optional<Frustum> frustum;
};
