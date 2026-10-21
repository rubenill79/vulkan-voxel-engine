#include <array>
#include <cstdint>
#include <vector>

#include <doctest/doctest.h>

#include "RHI/Policy.hpp"

using namespace rhi;

TEST_CASE("the_first_frames_wait_for_nothing_and_a_later_one_waits_for_the_frame_that_shares_its_slot") {
  // Two frames in flight: frame 3 reuses frame 1's slot, so it waits for frame 1.
  CHECK(framesToWaitFor(1, 2) == 0);
  CHECK(framesToWaitFor(2, 2) == 0);
  CHECK(framesToWaitFor(3, 2) == 1);
  CHECK(framesToWaitFor(4, 2) == 2);
  CHECK(framesToWaitFor(1'000'000, 2) == 999'998);
  // One frame in flight: every frame waits for the one before it.
  CHECK(framesToWaitFor(1, 1) == 0);
  CHECK(framesToWaitFor(2, 1) == 1);
  CHECK(framesToWaitFor(3, 1) == 2);
  // Three.
  CHECK(framesToWaitFor(3, 3) == 0);
  CHECK(framesToWaitFor(4, 3) == 1);
}

TEST_CASE("frames_use_the_slots_in_turn_and_the_frame_a_slot_waits_for_always_shared_that_slot") {
  CHECK(slotOf(1, 2) == 0);
  CHECK(slotOf(2, 2) == 1);
  CHECK(slotOf(3, 2) == 0);
  CHECK(slotOf(4, 2) == 1);
  CHECK(slotOf(1, 3) == 0);
  CHECK(slotOf(3, 3) == 2);
  CHECK(slotOf(4, 3) == 0);
  CHECK(slotOf(1, 1) == 0);
  CHECK(slotOf(7, 1) == 0);
  // The two functions agree on what a slot is: the frame to wait for is the previous user of the same slot.
  for (std::uint32_t inFlight = 1; inFlight <= maxFramesInFlight; ++inFlight) {
    for (std::uint64_t frame = 1; frame <= 40; ++frame) {
      std::uint64_t const waited = framesToWaitFor(frame, inFlight);
      if (waited != 0) {
        CHECK(slotOf(waited, inFlight) == slotOf(frame, inFlight));
      }
      CHECK(slotOf(frame, inFlight) < inFlight);
    }
  }
}

TEST_CASE("the_present_mode_asked_for_is_used_when_the_surface_has_it_and_fifo_otherwise") {
  using vk::PresentModeKHR;
  std::array<PresentModeKHR, 3> const all{PresentModeKHR::eFifo, PresentModeKHR::eMailbox, PresentModeKHR::eImmediate};
  std::array<PresentModeKHR, 1> const onlyFifo{PresentModeKHR::eFifo};
  std::array<PresentModeKHR, 2> const noMailbox{PresentModeKHR::eFifo, PresentModeKHR::eImmediate};
  std::array<PresentModeKHR, 2> const noImmediate{PresentModeKHR::eFifo, PresentModeKHR::eMailbox};

  CHECK(choosePresentMode(all, PresentPreference::Fifo) == PresentModeKHR::eFifo);
  CHECK(choosePresentMode(all, PresentPreference::Mailbox) == PresentModeKHR::eMailbox);
  CHECK(choosePresentMode(all, PresentPreference::Immediate) == PresentModeKHR::eImmediate);
  CHECK(choosePresentMode(onlyFifo, PresentPreference::Mailbox) == PresentModeKHR::eFifo);
  CHECK(choosePresentMode(onlyFifo, PresentPreference::Immediate) == PresentModeKHR::eFifo);
  CHECK(choosePresentMode(noMailbox, PresentPreference::Mailbox) == PresentModeKHR::eFifo);
  CHECK(choosePresentMode(noMailbox, PresentPreference::Immediate) == PresentModeKHR::eImmediate);
  CHECK(choosePresentMode(noImmediate, PresentPreference::Immediate) == PresentModeKHR::eFifo);
  // Not even fifo listed (a driver that breaks the rule): still fifo, which is the one the specification guarantees.
  CHECK(choosePresentMode(std::span<PresentModeKHR const>{}, PresentPreference::Mailbox) == PresentModeKHR::eFifo);
}

TEST_CASE("the_surface_format_is_an_8_bit_srgb_one_if_there_is_any_and_the_first_listed_otherwise") {
  using vk::ColorSpaceKHR;
  using vk::Format;
  using vk::SurfaceFormatKHR;
  auto const srgb = [](Format format) { return SurfaceFormatKHR{format, ColorSpaceKHR::eSrgbNonlinear}; };

  std::array<SurfaceFormatKHR, 3> const both{srgb(Format::eR8G8B8A8Srgb), srgb(Format::eB8G8R8A8Unorm), srgb(Format::eB8G8R8A8Srgb)};
  // Blue-red-green-alpha comes first even when listed later.
  CHECK(chooseSurfaceFormat(both)->format == Format::eB8G8R8A8Srgb);

  std::array<SurfaceFormatKHR, 2> const onlyRgba{srgb(Format::eB8G8R8A8Unorm), srgb(Format::eR8G8B8A8Srgb)};
  CHECK(chooseSurfaceFormat(onlyRgba)->format == Format::eR8G8B8A8Srgb);

  // The right format in the wrong color space is not a match.
  std::array<SurfaceFormatKHR, 2> const wrongSpace{srgb(Format::eA2B10G10R10UnormPack32),
                                                   SurfaceFormatKHR{Format::eB8G8R8A8Srgb, ColorSpaceKHR::eExtendedSrgbLinearEXT}};
  CHECK(chooseSurfaceFormat(wrongSpace)->format == Format::eA2B10G10R10UnormPack32); // the first listed, not the one in the wrong space
  CHECK(chooseSurfaceFormat(wrongSpace)->colorSpace == ColorSpaceKHR::eSrgbNonlinear);
  // And the right space with the right format later in the list still wins over a wrong-space one before it.
  std::array<SurfaceFormatKHR, 2> const rightLater{SurfaceFormatKHR{Format::eB8G8R8A8Srgb, ColorSpaceKHR::eExtendedSrgbLinearEXT},
                                                   srgb(Format::eR8G8B8A8Srgb)};
  CHECK(chooseSurfaceFormat(rightLater)->format == Format::eR8G8B8A8Srgb);

  CHECK_FALSE(chooseSurfaceFormat(std::span<SurfaceFormatKHR const>{}).has_value());
}

TEST_CASE("the_extent_is_the_surfaces_own_when_it_says_and_the_framebuffer_within_the_limits_when_it_does_not") {
  vk::SurfaceCapabilitiesKHR caps;
  // The limits differ on the two sides, so that a width taken for a height shows.
  caps.minImageExtent = vk::Extent2D{16, 32};
  caps.maxImageExtent = vk::Extent2D{4096, 2048};

  caps.currentExtent = vk::Extent2D{800, 600};
  CHECK(chooseExtent(caps, 1920, 1080).width == 800);
  CHECK(chooseExtent(caps, 1920, 1080).height == 600);

  caps.currentExtent = vk::Extent2D{~std::uint32_t{0}, ~std::uint32_t{0}};
  CHECK(chooseExtent(caps, 1920, 1080).width == 1920);
  CHECK(chooseExtent(caps, 1920, 1080).height == 1080);
  CHECK(chooseExtent(caps, 8000, 9000).width == 4096);
  CHECK(chooseExtent(caps, 8000, 9000).height == 2048);
  CHECK(chooseExtent(caps, 1, 2).width == 16);
  CHECK(chooseExtent(caps, 1, 2).height == 32);
  // Each side is held between the limits on its own.
  CHECK(chooseExtent(caps, 16, 9000).width == 16);
  CHECK(chooseExtent(caps, 16, 9000).height == 2048);
  CHECK(chooseExtent(caps, 9000, 1).width == 4096);
  CHECK(chooseExtent(caps, 9000, 1).height == 32);
}

TEST_CASE("the_image_count_is_one_more_than_the_minimum_within_the_maximum_and_a_maximum_of_zero_is_none") {
  vk::SurfaceCapabilitiesKHR caps;
  caps.minImageCount = 2;
  caps.maxImageCount = 0;
  CHECK(chooseImageCount(caps) == 3);
  caps.maxImageCount = 8;
  CHECK(chooseImageCount(caps) == 3);
  caps.maxImageCount = 3;
  CHECK(chooseImageCount(caps) == 3);
  caps.maxImageCount = 2;
  CHECK(chooseImageCount(caps) == 2);
  caps.minImageCount = 1;
  caps.maxImageCount = 0;
  CHECK(chooseImageCount(caps) == 2);
}

TEST_CASE("a_window_with_no_area_skips_the_frame_and_a_changed_or_stale_swapchain_is_made_again") {
  vk::Extent2D const extent{1280, 720};
  CHECK(swapchainAction(1280, 720, extent, false) == SwapchainAction::Proceed);
  CHECK(swapchainAction(1280, 720, extent, true) == SwapchainAction::Recreate);
  CHECK(swapchainAction(1281, 720, extent, false) == SwapchainAction::Recreate);
  CHECK(swapchainAction(1280, 719, extent, false) == SwapchainAction::Recreate);
  CHECK(swapchainAction(640, 360, extent, false) == SwapchainAction::Recreate);
  // Minimized: skipped, whether or not the swapchain is stale, and even if the old size is the same as the new.
  CHECK(swapchainAction(0, 0, extent, false) == SwapchainAction::Skip);
  CHECK(swapchainAction(0, 720, extent, false) == SwapchainAction::Skip);
  CHECK(swapchainAction(1280, 0, extent, true) == SwapchainAction::Skip);
  CHECK(swapchainAction(0, 0, vk::Extent2D{0, 0}, false) == SwapchainAction::Skip);
}
