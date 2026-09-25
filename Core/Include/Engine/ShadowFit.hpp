#pragma once

#include <cstdint>
#include <span>
#include <glm/glm.hpp>

#include "Engine/Lighting.hpp"

/**
 * @brief Set up the sun's shadow map for a frame: an orthographic view along the sun's rays, fitted around
 * the part of the world the camera can see so that the map's texels are spent where they are needed.
 *
 * The fitted region is the intersection of the camera's view frustum with the world's bounding box, wrapped
 * in a sphere and snapped to whole texels, so the shadow map doesn't shimmer while the camera moves. The
 * depth range covers the whole box, so things outside the view can still cast shadows into it.
 * @param cameraViewProjection The camera's projection matrix times its view matrix (Vulkan depth 0 to 1).
 * @param sunDirection The unit vector from the scene toward the sun.
 * @param worldMin The minimum corner of the box that contains everything that can cast or receive shadows.
 * @param worldMax The maximum corner of that box.
 * @param shadowMapSize The width and height of the shadow map, in texels.
 * @param otherViews The projection times the view of the other cameras that look up shadows in the map (the reflections of the
 * water): what they see of the box is in SunShadow::hullEdges too, but doesn't change how the map is fitted.
 * @return The shadow setup, with enabled set.
 */
SunShadow fitSunShadow(glm::mat4 const &cameraViewProjection, glm::vec3 const &sunDirection,
                       glm::vec3 const &worldMin, glm::vec3 const &worldMax, uint32_t shadowMapSize,
                       std::span<glm::mat4 const> otherViews = {});
