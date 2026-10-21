#include <doctest/doctest.h>

#include "Cvar/Cvar.hpp"
#include "Events/EventBus.hpp"
#include "RHI/RenderCvars.hpp"

using namespace rhi;

TEST_CASE("the_render_cvars_start_at_their_defaults_and_take_the_names_the_console_uses") {
  events::EventBus bus;
  cvar::Registry registry(&bus);
  RenderCvars const cvars(registry);

  CHECK(cvars.framesInFlight.get() == 2);
  CHECK(cvars.gpu.get().empty());
  CHECK(cvars.presentMode.get() == PresentPreference::Fifo);
#ifdef NDEBUG
  CHECK_FALSE(cvars.validation.get());
#else
  CHECK(cvars.validation.get());
#endif

  CHECK(registry.set("render.present_mode", "Mailbox"));
  CHECK(cvars.presentMode.get() == PresentPreference::Mailbox);
  CHECK(registry.set("render.present_mode", "Immediate"));
  CHECK(cvars.presentMode.get() == PresentPreference::Immediate);
  CHECK_FALSE(registry.set("render.present_mode", "Triple"));
  CHECK(cvars.presentMode.get() == PresentPreference::Immediate);
}

TEST_CASE("the_validation_layer_the_gpu_and_the_frames_in_flight_are_read_once_and_the_present_mode_is_live") {
  cvar::Registry registry;
  RenderCvars const cvars(registry);
  registry.finishStartup();

  CHECK(registry.set("render.gpu", "Some GPU"));
  CHECK(registry.info("render.gpu")->pendingRestart);
  CHECK(cvars.gpu.get().empty()); // the value in use does not move until the next run

  CHECK(registry.set("render.frames_in_flight", "3"));
  CHECK(registry.info("render.frames_in_flight")->pendingRestart);
  CHECK(cvars.framesInFlight.get() == 2);

  CHECK(registry.set("render.validation", cvars.validation.get() ? "false" : "true"));
  CHECK(registry.info("render.validation")->pendingRestart);

  CHECK(registry.set("render.present_mode", "Mailbox"));
  CHECK_FALSE(registry.info("render.present_mode")->pendingRestart);
  CHECK(cvars.presentMode.get() == PresentPreference::Mailbox);
}

TEST_CASE("frames_in_flight_is_held_between_1_and_the_most_the_loop_supports") {
  cvar::Registry registry;
  RenderCvars const cvars(registry);
  CHECK(registry.set("render.frames_in_flight", "1"));
  CHECK(registry.set("render.frames_in_flight", "3"));
  CHECK(cvars.framesInFlight.get() == 3);
  CHECK_FALSE(registry.set("render.frames_in_flight", "0"));
  CHECK_FALSE(registry.set("render.frames_in_flight", "4"));
  CHECK(cvars.framesInFlight.get() == 3);
}
