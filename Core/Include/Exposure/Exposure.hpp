#pragma once

#include <atomic>
#include <cstdint>
#include <optional>

#include <glm/glm.hpp>

#include "Atmosphere/Atmosphere.hpp"
#include "Jobs/JobSystem.hpp"

/**
 * @file
 * An exposure that follows the light of the scene (Docs/adr/021-stars-and-the-night-sky.md, section D). Pure: no graphics.
 *
 * The engine has no histogram of the picture, so the exposure is a **model**: the luminance of what the camera stands in (the sky over it and the ground under it, from the
 * atmosphere's reference integrator), relative to the same at noon on the ground. A noon is a ratio of 1 and an exposure of 1; a night is a ratio of a millionth and an exposure of the
 * cap. Not deterministic code (ADR 002 does not apply: nothing here is saved or hashed).
 *
 * **A query is not for a frame**: the reference integrator takes 4 to 60 milliseconds for one (the multiple scattering is an integral of its own at every step of the sky's march), so
 * a program asks through a `LightMeter`, which measures on a job and answers with the latest finished one.
 */
namespace exposure {

/** @brief What the camera stands in: where it is and where the sun is. Directions in one frame (the root's axes). */
struct LightQuery {
  /** The body's atmosphere, or none for an airless body (the ground is lit by the sun alone). */
  std::optional<atmosphere::AtmosphereDesc> air;
  double planetRadius = 6371000.0;
  /** The camera's height over the surface in metres (0 or more). */
  double cameraHeight = 0.0;
  /** The vertical at the camera and the direction of the sun: unit vectors. */
  glm::dvec3 up{0.0, 1.0, 0.0};
  glm::dvec3 sun{0.0, 1.0, 0.0};
  /** The ground's albedo when the body has no air (an atmosphere carries its own), 0 to 1. */
  float groundAlbedo = 0.3f;
  /** The steps of the integrations: a figure for a reference, 64 is within a percent (0.13% at worst against 256) and about 60 ms; 12 is within 2.3% in the day and 0.7% in a twilight, 10 ms. */
  std::uint32_t steps = 64;
};

/** @brief The Y of a linear sRGB colour (Rec. 709 luminance). */
double luminanceOf(glm::dvec3 const &rgb) noexcept;

/**
 * @brief The luminance of the light the camera stands in, per unit of the sun's illuminance: the larger of the zenith sky's (`skyReference` looking straight up from the camera's
 * height, with the sun where it is) and the lit ground's (`albedo * (the sun's light that reaches the ground, through the air and the planet's shadow) * max(cos of the sun's zenith angle, 0) / pi`).
 * With no air it is the ground alone, with the sun's light unattenuated. A sun or a vertical that is not a unit vector is normalised; one that has no direction gives 0.
 */
double sceneLuminance(LightQuery const &query);

/** @brief `sceneLuminance` with the sun overhead and the camera on the ground: what the scene's exposure of 1 was tuned for. */
double referenceLuminance(LightQuery const &query);

/**
 * @brief `sceneLuminance / referenceLuminance`: 1 at noon on the ground, a fraction in a twilight and about zero at night. Never negative, never above a few (a high sun at a great
 * height can pass 1 a little), 0 when the reference is 0.
 */
double lightRatio(LightQuery const &query);

/**
 * @brief The exposure for a light ratio: `1 / ratio` between 1 and `maxExposure`; a ratio that is zero, negative or not a number is the cap, and the cap is at least 1.
 */
double exposureFor(double ratio, double maxExposure) noexcept;

/**
 * @brief Move an exposure toward a target in the logarithm of its value, as the eye adapts: `current * (target / current)^(1 - exp(-dt / tau))`, with `tau` = `fallTime` when the exposure
 * is falling (the view got brighter: fast) and `riseTime` when it is rising (the view got darker: slow). A `dt` of 0 or less changes nothing; a time constant of 0 or less takes the target;
 * a current or a target that is not positive and finite is taken as the target (or 1 when the target is not either).
 */
double adaptExposure(double current, double target, double dt, double fallTime, double riseTime) noexcept;

/**
 * @brief The light ratio of a camera that moves, measured on the job system (a query is 4 to 60 ms: not for a frame, `LightQuery`'s note).
 *
 * `update(query)` is called once a frame by the owner thread: if no measurement is in flight and the query has moved from the last one asked for (the air, the radius, the albedo or the steps
 * are not the same, the height has changed by 2% of itself plus 20 m, or the sun's cosine to the vertical by 0.002: a tenth of a degree at the horizon, where a degree is a factor of two in
 * the light), a job is submitted at `Background` priority, and the answer is the ratio of the **latest finished** measurement (1 until the first has finished). So the ratio lags the camera by
 * a measurement and a frame, which the eye's adaptation (seconds) hides. The noon's luminance, the other half of the ratio, is measured once for as long as the air, the radius, the albedo and
 * the steps stay the same. One thread calls `update`; the meter's destructor waits for a measurement in flight.
 */
class LightMeter {
public:
  /** @brief What the meter has done: the measurements started and finished, and the noon's luminances made (each costs the same as a measurement). */
  struct Stats {
    std::uint64_t started = 0;
    std::uint64_t finished = 0;
    std::uint64_t references = 0;
  };

  /** @brief A meter whose measurements run on `jobs`, which outlives it. */
  explicit LightMeter(jobs::JobSystem &jobs);
  ~LightMeter();
  LightMeter(LightMeter const &) = delete;
  LightMeter &operator=(LightMeter const &) = delete;

  /** @brief Ask about `query` (maybe starting a measurement) and give the latest finished ratio. */
  double update(LightQuery const &query);
  /** @brief The latest finished ratio: 1 before the first. Any thread. */
  double ratio() const noexcept { return ratio_.load(std::memory_order_acquire); }
  /** @brief Whether a measurement is in flight. */
  bool measuring() const noexcept { return !group_.isDone(); }
  Stats stats() const noexcept;
  /** @brief Wait for the measurement in flight, if any (a test; a program that closes). */
  void waitIdle();

  /** @brief Whether a query is far enough from the last one asked for to be measured again (the rule above). */
  static bool moved(LightQuery const &asked, LightQuery const &now) noexcept;

private:
  void measure(LightQuery const &query) noexcept;

  jobs::JobSystem &jobs_;
  jobs::JobGroup group_;
  std::atomic<double> ratio_{1.0};
  std::atomic<std::uint64_t> finished_{0};
  std::atomic<std::uint64_t> references_{0};
  /** The owner thread's: the query of the last measurement started, and how many have been. */
  std::optional<LightQuery> asked_;
  std::uint64_t started_ = 0;
  /** The job's: the query the noon's luminance was made for and the luminance. One job at a time, so no lock. */
  std::optional<LightQuery> referenceOf_;
  double reference_ = 0.0;
};

} // namespace exposure
