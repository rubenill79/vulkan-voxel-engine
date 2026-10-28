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
  CHECK(cvars.maxTextures.get() == 65536);
  CHECK(cvars.anisotropy.get() == 1.0f);
  CHECK(cvars.uploadBudgetMb.get() == 16);
  CHECK(cvars.stagingMb.get() == 128);
  CHECK(cvars.transientKeepFrames.get() == 3);
  CHECK(cvars.gpu.get().empty());
  CHECK(cvars.presentMode.get() == PresentPreference::Fifo);
  CHECK_FALSE(cvars.syncValidation.get()); // slow: the tests and the stress run ask for it, a player's build does not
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

  CHECK(registry.set("render.sync_validation", "true"));
  CHECK(registry.info("render.sync_validation")->pendingRestart);
  CHECK_FALSE(cvars.syncValidation.get());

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

TEST_CASE("the_rounds_a_transient_is_kept_are_held_to_zero_to_sixty_and_read_once") {
  cvar::Registry registry;
  RenderCvars const cvars(registry);
  registry.finishStartup();
  CHECK(registry.set("render.transient_keep_frames", "0"));
  CHECK(registry.set("render.transient_keep_frames", "60"));
  CHECK_FALSE(registry.set("render.transient_keep_frames", "61"));
  CHECK_FALSE(registry.set("render.transient_keep_frames", "-1"));
  CHECK(registry.set("render.transient_keep_frames", "10"));
  CHECK(registry.info("render.transient_keep_frames")->pendingRestart);
  CHECK(cvars.transientKeepFrames.get() == 3); // the value in use does not move until the next run
}

TEST_CASE("the_texture_upload_and_filtering_cvars_are_held_to_their_ranges_and_only_the_anisotropy_is_live") {
  cvar::Registry registry;
  RenderCvars const cvars(registry);
  registry.finishStartup();

  CHECK(registry.set("render.anisotropy", "8"));
  CHECK_FALSE(registry.info("render.anisotropy")->pendingRestart);
  CHECK(cvars.anisotropy.get() == 8.0f);
  CHECK_FALSE(registry.set("render.anisotropy", "0.5"));
  CHECK_FALSE(registry.set("render.anisotropy", "17"));
  CHECK(cvars.anisotropy.get() == 8.0f);

  for (char const *name : {"render.max_textures", "render.upload_budget_mb", "render.staging_mb"}) {
    CAPTURE(name);
    CHECK(registry.set(name, "32"));
    CHECK(registry.info(name)->pendingRestart);
  }
  // The values in use do not move until the next run.
  CHECK(cvars.maxTextures.get() == 65536);
  CHECK(cvars.uploadBudgetMb.get() == 16);
  CHECK(cvars.stagingMb.get() == 128);

  CHECK_FALSE(registry.set("render.max_textures", "15"));
  CHECK_FALSE(registry.set("render.max_textures", "1048577"));
  CHECK_FALSE(registry.set("render.upload_budget_mb", "0"));
  CHECK_FALSE(registry.set("render.upload_budget_mb", "1025"));
  CHECK_FALSE(registry.set("render.staging_mb", "0"));
  CHECK_FALSE(registry.set("render.staging_mb", "4097"));
  CHECK(registry.set("render.max_textures", "16"));
  CHECK(registry.set("render.max_textures", "1048576"));
  CHECK(registry.set("render.upload_budget_mb", "1024"));
  CHECK(registry.set("render.staging_mb", "4096"));
}
