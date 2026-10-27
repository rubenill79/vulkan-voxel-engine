// The part of the bindless set that needs no GPU: how many slots the images array gets. The set itself is tested on a GPU
// (Tests/RenderGpu/BindlessTests.cpp).

#include <cstdint>

#include <doctest/doctest.h>

#include "RHI/Bindless.hpp"

using namespace rhi;

TEST_CASE("the_images_array_gets_what_was_asked_when_the_gpu_allows_it") {
  CHECK(bindlessTextureCount(65536, 1048576) == 65536);
  CHECK(bindlessTextureCount(65536, 65536) == 65536);
}

TEST_CASE("the_images_array_is_cut_to_what_the_gpu_allows_in_one_set") {
  CHECK(bindlessTextureCount(65536, 65535) == 65535);
  CHECK(bindlessTextureCount(1048576, 500000) == 500000);
}

TEST_CASE("the_images_array_is_never_smaller_than_the_minimum_unless_the_gpu_allows_less") {
  CHECK(bindlessTextureCount(0, 1048576) == minimumBindlessTextures);
  CHECK(bindlessTextureCount(minimumBindlessTextures - 1, 1048576) == minimumBindlessTextures);
  CHECK(bindlessTextureCount(minimumBindlessTextures, 1048576) == minimumBindlessTextures);
  // The limit wins over the minimum: a table that the GPU cannot hold is no table.
  CHECK(bindlessTextureCount(0, 8) == 8);
}

TEST_CASE("a_gpu_that_reported_no_limit_gets_a_small_table") {
  CHECK(bindlessTextureCount(65536, 0) == 1024);
  CHECK(bindlessTextureCount(100, 0) == 100);
  CHECK(bindlessTextureCount(0, 0) == minimumBindlessTextures);
}
