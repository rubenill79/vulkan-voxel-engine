#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>

/**
 * @brief How the scene is lit: one directional light (the sun) plus a constant ambient light, and the sky
 * color behind everything.
 *
 * Colors are linear RGB with the light's intensity already multiplied in, so values above 1 are possible
 * (though a surface lit by more than about 1 in total is drawn saturated). A surface's brightness is
 * (ambientColor + sunColor * max(dot(normal, sunDirection), 0)) times its baked ambient occlusion.
 */
struct Lighting {
  /** @brief The unit vector from the scene toward the sun (so a sun overhead is (0, 0, 1)). */
  glm::vec3 sunDirection = glm::normalize(glm::vec3(0.4f, 0.3f, 0.85f));
  /** @brief The sun's light. Black turns the sun off (night). */
  glm::vec3 sunColor = glm::vec3(0.65f);
  /** @brief The light that reaches every surface from every direction. */
  glm::vec3 ambientColor = glm::vec3(0.35f);
  /** @brief The color of the sky overhead (see Sky for the rest of it); also what the frame is cleared to. */
  glm::vec3 skyColor = glm::vec3(0.1f, 0.2f, 0.4f);
};

/**
 * @brief The rest of the sky, which is drawn behind everything: a gradient from the horizon up to Lighting::skyColor
 * overhead, warmed around the sun at sunrise and sunset, with the sun and the moon in it and, at night, stars.
 *
 * The far terrain fades into the sky at the horizon, and the water mirrors it (see Water), so both use the same colors.
 */
struct Sky {
  /** @brief Whether the sky is drawn; if not, the frame is just cleared to Lighting::skyColor. */
  bool enabled = true;
  /** @brief The color of the sky at the horizon, in linear RGB. */
  glm::vec3 horizonColor = glm::vec3(0.57f, 0.75f, 0.93f);
  /**
   * @brief The color of the moon as it is now, in linear RGB (pale high in the sky, and orange near the horizon, where
   * its light crosses more air).
   */
  glm::vec3 moonColor = glm::vec3(0.92f, 0.93f, 0.98f);
  /**
   * @brief How strongly the sky glows around a rising or setting sun: 0 for none, 1 for the usual. What color the glow
   * is follows from how high the sun is: red at the horizon, pink and purple once it has set, gold as it climbs.
   */
  float twilightGlow = 1.0f;
  /**
   * @brief The unit vector from the scene toward the moon. The moon's phase is not set: it follows from where the moon is
   * compared with the sun (opposite it, the moon is full; beside it, a half; in the same place, new).
   */
  glm::vec3 moonDirection = glm::normalize(glm::vec3(-0.4f, -0.3f, -0.85f));
  /** @brief How big the sun looks, as the angle across it in degrees. */
  float sunSize = 9.0f;
  /** @brief How big the moon looks, as the angle across it in degrees. */
  float moonSize = 7.0f;
  /** @brief How many stars there are, from 0 (none) to 1 (the whole night sky); the game brings it down by day. */
  float starBrightness = 0.0f;
  /** @brief Whether the sun, the moon and the stars are square (to suit the world) instead of round. */
  bool blocky = true;
};

/**
 * @brief The water: its top surface mirrors the sky (the sun, the moon, the stars and the clouds), more the lower the
 * angle you look at it from, and ripples.
 *
 * Only surfaces marked as reflective (BlockType::reflective, FarTerrainSample::reflective) are affected.
 */
struct Water {
  /** @brief Whether the water mirrors the sky. */
  bool reflections = true;
  /**
   * @brief How much of the sky shows in the water when looking straight down at it, from 0 to 1; at a low angle the
   * water is a mirror whatever this is.
   */
  float reflectivity = 0.25f;
  /** @brief How much the surface ripples, from 0 (a still mirror) to 1 (choppy). */
  float ripples = 0.5f;
  /**
   * @brief How much the depth of the water shows in it, from 0 (as it always was: the same everywhere) to 1: water that is a block
   * or two deep is clear and shows the bottom, and the deeper it is the darker, the bluer and the less see-through (about ten blocks
   * of it are all there is to be). Only the water of the chunks has a depth: the far terrain's is one color.
   */
  float depthShading = 1.0f;
  /**
   * @brief How much of the sun's light the ripples focus on the floor under shallow water, as moving bright lines (0: none, 1: as much as
   * the sun gives). It is drawn on the water's own layer, moved by where the floor is, so it needs the water's depth.
   */
  float caustics = 1.0f;
  /** @brief How much foam there is along the shores, where the water is under a block deep (0: none, 1: the most). */
  float foam = 1.0f;
  /**
   * @brief How much the sea swells, from 0 (the surface only ripples, as it did) to 1: long waves that run along the wind (Clouds::wind: the stronger it blows the
   * higher they are) tip the surface, so that the sky's mirror image and the sun's glitter move in bands; white caps break on the crests of deep water in a strong wind; and
   * the shore's foam and the clear shallows lap in and out with the waves. All of it is in the fragment shader (the surface itself stays flat).
   */
  float swell = 1.0f;
  /**
   * @brief How much the water varies from place to place, from 0 (the same everywhere, as it was) to 1: patches a few dozen blocks across, that drift with the wind, where the
   * surface is rough (a glitter of fine ripples, more white caps) or smooth (a still mirror), and patches where the water is lighter and warmer or darker and bluer and mirrors
   * more or less of the sky. All of it is in the fragment shader.
   */
  float variation = 1.0f;
  /**
   * @brief Whether the water also mirrors the terrain (the far terrain, the chunks near, the sky and the clouds behind them),
   * by drawing the world again as the water's plane reflects it. That costs a pass for each height of water that is in view.
   * Water it isn't done for (see planes) mirrors only the sky, the clouds, the sun and the moon. Needs reflections.
   */
  bool terrain = true;
  /** @brief How big those pictures are, compared with the screen's, from 0.25 to 1: smaller is cheaper and blurrier. */
  float resolution = 0.5f;
  /** @brief How far around what the camera looks at, in blocks, chunks are drawn in them; beyond that only the far terrain is. */
  float distance = 160.0f;
  /** @brief How many different heights of water in view get their own reflection at most, from 1 to MAX_MIRRORS. */
  int planes = 2;
};

/**
 * @brief The air: haze that makes what is far away fade into the color of the sky (the farther, the more, and the thicker near
 * the ground than high up), a mist that lies low over the land at sunrise and sunset, and shafts of sunlight where the air
 * is lit between the clouds and the mountains' shadows.
 *
 * The sun's light in the air is worked out once a frame, for a coarse grid of rays through the picture, by following each ray
 * through the air a step at a time and asking whether the sun reaches that point (through the clouds, and past the shadow map's
 * shadows); every pixel then reads its share from that (see AirMap).
 */
struct Atmosphere {
  /** @brief Whether there is any haze, mist or shafts of light. */
  bool enabled = true;
  /** @brief How far you can see through the air at ground level before about two thirds of what you see is haze, in blocks. */
  float visibility = 2500.0f;
  /** @brief How high the haze reaches: it thins out by a factor of e (about 2.7) over this many blocks of height. */
  float height = 120.0f;
  /** @brief How much mist lies low over the land at sunrise and sunset, from 0 (none) to 1 (thick). */
  float mist = 0.5f;
  /** @brief Whether the sun's light in the air is worked out with shadows (shafts of light); if not, the haze glows evenly. */
  bool shafts = true;
  /** @brief How bright the shafts are, from 0 to 3. */
  float shaftStrength = 1.5f;
};

/**
 * @brief How the far edge of the world fades into the sky: surfaces further than fadeStart from a center point (in the
 * ground plane) blend towards the sky color, and are all sky color from fadeEnd on, so the terrain's edge is never
 * seen. Only distant terrain is affected: the fade normally starts far beyond the loaded chunks.
 */
struct Fog {
  /** @brief The point the distances are measured from (x and y), e.g. what the camera looks at. */
  glm::vec2 center{0.0f};
  /** @brief The distance from the center where the fade begins, in blocks. */
  float fadeStart = 1.0e9f;
  /** @brief The distance where the fade is complete, in blocks. */
  float fadeEnd = 1.0e9f;
};

/**
 * @brief How the chunks around the camera blend into the far terrain at the edge of the loaded world, instead of ending in a line.
 *
 * The chunks nearer than start are drawn as they are; from there to end they dissolve (dithered, so that more and more of each pixel
 * shows what is drawn under them, which is the far terrain: it covers the ground under the chunks too); and beyond end they are not
 * drawn at all. The edge is where a chunk that has just been loaded comes in, so it comes in unseen.
 */
struct ChunkFade {
  /** @brief Whether the chunks dissolve at all. */
  bool enabled = false;
  /** @brief The point the distances are measured from (x and y), what the streaming is centered on. */
  glm::vec2 center{0.0f};
  /** @brief The distance from the center where the dissolving begins, in blocks. */
  float start = 1.0e9f;
  /** @brief The distance where the chunks are gone, in blocks. */
  float end = 1.0e9f;
};

/**
 * @brief The clouds: a few layers of drifting cloud, high above the ground, drawn over the scene.
 *
 * The layers are horizontal sheets, one above the other, each with its own pattern and drift, so that from high up
 * you look through them at the ground (with gaps in the coverage to see it by), and from below you see them in the
 * sky. They are lit by the sun and the ambient light, so they go dark at night.
 */
struct Clouds {
  /** @brief How many layers there are. */
  static constexpr int LAYERS = 3;

  /** @brief Whether the clouds are drawn. */
  bool enabled = true;
  /** @brief How much of the sky is cloud, from 0 (clear) to 1 (overcast). */
  float coverage = 0.5f;
  /** @brief How solid the clouds are, from 0 to 1. */
  float opacity = 0.9f;
  /**
   * @brief Whether the clouds are made of square blocks (to suit the world) instead of soft. Blocky clouds are slabs
   * with a thickness, seen from every side; soft ones are flat sheets.
   */
  bool blocky = true;
  /** @brief How thick a blocky cloud is, in blocks. */
  float thickness = 12.0f;
  /**
   * @brief How much taller and shorter than that the columns of a blocky cloud are, from 0 (all the same) to about 0.9:
   * a column is between thickness * (1 - variation) and thickness * (1 + variation) tall.
   */
  float variation = 0.5f;
  /**
   * @brief How much of the sun's light a solid cloud blocks, from 0 (the clouds cast no shadows) to 1 (a solid cloud's
   * shadow is black, apart from the ambient light).
   */
  float shadowStrength = 0.75f;
  /** @brief The height of the lowest layer, in blocks. */
  float altitude = 100.0f;
  /** @brief How far apart the layers are, in blocks. */
  float layerSpacing = 40.0f;
  /** @brief How fast the clouds drift, in blocks per second (each layer a little differently). */
  glm::vec2 wind{8.0f, 3.0f};
  /** @brief The size of the biggest cloud shapes, in blocks. */
  float scale = 500.0f;
  /** @brief Clouds fade out between these distances from the camera (over the ground), so that they don't end at a line. */
  float fadeStart = 2000.0f;
  float fadeEnd = 4500.0f;
  /** @brief The time the drift is measured from, in seconds; the engine sets it every frame. */
  float time = 0.0f;
};

/** @brief How many cells the weather's climate map has along each side (see Weather::climate). */
constexpr int WEATHER_GRID = 16;

/**
 * @brief The weather: fronts, which are a broad noise (WEATHER_FRONT_FREQUENCY) that drifts, and are wetter in some places than in others.
 * Where a front is almost as wet as the place's threshold the clouds thicken, and where it is wetter than that it rains or snows. The
 * threshold, and whether it snows, depend on the climate of each place: a coarse map of it around the camera is part of the weather. The
 * clouds' shader, the rain's and the game (for the light and the sky where the camera looks) all work it out the same way (see
 * common.slang), so the rain falls from the thick clouds and nowhere else, and each land has the weather that suits it.
 */
struct Weather {
  /** @brief Whether there are fronts at all: without, the clouds are as their settings say and nothing falls. */
  bool enabled = false;
  /** @brief Where the pattern of the fronts is: what is added to the position (times WEATHER_FRONT_FREQUENCY) before the noise is looked up. */
  glm::vec2 frontOffset{0.0f};
  /** @brief What is added to the fronts' wetness everywhere (the fronts' noise is from 0 to 1, mostly between 0.3 and 0.7). */
  float wetter = 0.0f;
  /**
   * @brief How much the weather is set by hand, from 0 (the fronts and the climate decide) to 1 (it is `wetness` and `snow`): in an area,
   * within handInner of `handCenter`, and less and less out to handOuter, beyond which the fronts and the climate decide.
   */
  float setByHand = 0.0f;
  glm::vec2 handCenter{0.0f};
  float handInner = 400.0f;
  float handOuter = 1100.0f;
  float wetness = 0.0f;
  /** @brief How much of what falls is snow when the weather is set by hand, from 0 to 1; negative: as the climate says. */
  float snow = -1.0f;
  /** @brief The height it falls from (the bottom of the clouds), in blocks. */
  float top = 150.0f;
  /** @brief Where the camera looks (x, y): the rain and the snow fall around it. */
  glm::vec2 focus{0.0f};
  /** @brief How many drops of rain and flakes of snow there are, and how much they show, compared with the usual (1), from 0 to 2. */
  float rainAmount = 1.0f;
  float snowAmount = 1.0f;
  /**
   * @brief How much snow has settled on the ground, from 0 to 1 (it grows while it snows and melts when it stops): the tops of the blocks
   * turn white where the climate is one of snow (see weatherSnowCover in common.slang).
   */
  float snowCover = 0.0f;
  /**
   * @brief How wet the ground is, from 0 to 1 (it grows while it rains and dries slowly when it stops): the tops of the blocks are darker
   * and the flat ground has puddles that mirror the sky. `rainNow` is how hard it rains where the camera looks (the rings of the drops in
   * the puddles).
   */
  float wetCover = 0.0f;
  float rainNow = 0.0f;
  /**
   * @brief The climate map: WEATHER_GRID by WEATHER_GRID cells, `cellSize` blocks across, the first (x fastest, then y) with its corner at
   * `gridOrigin`; the values are for the middle of each cell and blended between. Each cell: x how wet a front has to be for rain there,
   * y how much of what falls is snow (0 to 1), z the height of the ground (in blocks).
   */
  std::array<glm::vec4, WEATHER_GRID * WEATHER_GRID> climate{};
  glm::vec2 gridOrigin{0.0f};
  float cellSize = 320.0f;
};

/** @brief How big the weather fronts are: one over their size, in blocks. */
constexpr float WEATHER_FRONT_FREQUENCY = 1.0f / 1000.0f;

/** @brief The threshold for rain when the weather is set by hand. */
constexpr float WEATHER_HAND_THRESHOLD = 0.65f;

/**
 * @brief How the sun's shadow map is set up for one frame: the orthographic view from the sun that the
 * scene is rendered into, and what is needed to look shadows up again.
 */
struct SunShadow {
  /** @brief Whether the sun casts shadows this frame; if not, everything is lit. */
  bool enabled = false;
  /** @brief World space to the shadow map's clip space (an orthographic view along the sun's rays). */
  glm::mat4 viewProjection{1.0f};
  /** @brief How many world units one shadow map texel covers. */
  float texelSize = 1.0f;
  /** @brief How many world units the shadow map's depth range 0 to 1 spans. */
  float depthRange = 1.0f;

  /** @brief One edge of the polygon below: a point p is inside it if dot(normal, p) <= offset. */
  struct HullEdge {
    glm::vec2 normal{0.0f};
    float offset = 0.0f;
  };
  /** @brief The most edges the polygon can have. */
  static constexpr std::size_t MAX_HULL_EDGES = 32;
  /**
   * @brief The edges of a convex polygon, in the shadow map's clip space (x and y), that holds everything that is seen in the
   * frame and can be lit or shadowed by the map: the outline, along the sun's rays, of what the camera (and the reflections)
   * see of the world, with a margin for the filtering of the map. Something that lies outside one of the edges, seen from the
   * sun, has nothing under it that is seen, so it can cast no shadow that matters: the map needs nothing of it. The map is
   * fitted to a square around a sphere around what is seen, which is a lot more than a view that reaches out in a wedge.
   */
  std::array<HullEdge, MAX_HULL_EDGES> hullEdges{};
  /** @brief How many of hullEdges there are; zero when the polygon isn't known (then every chunk in the map is drawn). */
  uint32_t hullEdgeCount = 0;
};
