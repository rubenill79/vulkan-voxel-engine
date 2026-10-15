#pragma once

#include <cstdint>

#include <glm/glm.hpp>

/**
 * @brief What an emitter lets out (Renderer::addEmitter()); each kind's life, rate and size are in particles.slang.
 */
enum class ParticleKind : uint32_t {
  /** @brief Dark puffs that rise slowly, lean with the wind, grow and fade: a chimney's. */
  Smoke = 0,
  /** @brief White puffs that rise faster, grow more and are gone sooner: a vent's. */
  Steam = 1,
  /** @brief Small hot sparks that are thrown up and fall: added to the picture, they glow. */
  Sparks = 2,
};

/** @brief How many emitters are drawn in a frame: the nearest ones, when more are given. It must match MAX_EMITTERS in particles.slang and common.slang. */
constexpr uint32_t MAX_PARTICLE_EMITTERS = 64;

/** @brief How many particles one emitter has in the air at most (its rate times its kind's life, up to this). It must match PER_EMITTER in particles.slang. */
constexpr uint32_t PARTICLES_PER_EMITTER = 48;

/** @brief How far from the camera, in blocks, particles are drawn. It must match PARTICLE_REACH in particles.slang. */
constexpr float PARTICLE_REACH = 192.0f;

/**
 * @brief A place that lets particles out for as long as it is on (see Renderer::addEmitter()).
 *
 * The particles are not simulated: where each one is follows from the time it was let out, which is a number of its emitter's period, so an emitter is
 * only a place, a kind and the times it was on, and costs nothing between frames.
 */
struct ParticleEmitter {
  /** @brief Where the particles come out, in the world. */
  glm::vec3 position{0.0f};
  ParticleKind kind = ParticleKind::Smoke;
  /** @brief How big a particle starts, in blocks of radius (0: what its kind has). */
  float size = 0.0f;
  /** @brief How many it lets out a second (0: what its kind has). A kind's life times this is how many are in the air, up to PARTICLES_PER_EMITTER. */
  float rate = 0.0f;
  /** @brief The clock (Clouds::time) at which it began, and at which it ended (a very big number while it is on): only the particles let out between are drawn. */
  float start = 0.0f;
  float end = 1.0e30f;
  /** @brief The run before that one, when there was one (the default is none: it ended before it began), so that the smoke of a machine that stopped and started again is not cut off. */
  float previousStart = 1.0f;
  float previousEnd = 0.0f;
  /** @brief How strong it is, from 0 to 1: how opaque its particles are. */
  float strength = 1.0f;
  /** @brief What its size and its heights are multiplied by (the model's own scale). */
  float scale = 1.0f;
  /** @brief A number that tells it from the others: their particles are not alike. */
  uint32_t seed = 0;
};
