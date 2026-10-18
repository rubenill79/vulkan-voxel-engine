#include <set>
#include <string>

#include <doctest/doctest.h>
#include "Assets/Types.hpp"

TEST_CASE("an_asset_id_is_a_fixed_function_of_the_path") {
  // Pinned: the id names an asset in saved data and across machines, so it must not move.
  CHECK(assets::idOf("Textures/grass.png").value == 0x011cc8e3e7db84edull);
  CHECK(assets::idOf("config/cvars.json").value == 0xbb7eeea37ffcaed7ull);
  CHECK(assets::idOf("a").value == 0xa8454d7b3ac94a6cull);
  CHECK(assets::idOf("Blocks/stone.block.json").value == 0x5cd5444f0acb57d5ull);
  // The empty path hashes to a number like any other; the database never offers it.
  CHECK(assets::idOf("").value == 0x29e7bcb64e7578f6ull);
}

TEST_CASE("paths_that_differ_in_any_way_have_different_ids_and_no_id_is_the_null_one") {
  std::set<std::uint64_t> seen;
  for (int i = 0; i < 20'000; ++i) {
    std::uint64_t const id = assets::idOf("Assets/Folder" + std::to_string(i % 97) + "/file" + std::to_string(i) + ".png").value;
    CHECK(id != 0);
    CHECK(seen.insert(id).second);
  }
  CHECK(assets::idOf("Textures/Grass.png").value != assets::idOf("Textures/grass.png").value); // case counts
  CHECK(assets::idOf("a/b").value != assets::idOf("a//b").value);
  CHECK(assets::idOf("a").value != assets::idOf("a ").value);
}

TEST_CASE("every_status_has_its_own_name")  {
  CHECK(assets::statusName(assets::Status::Pending) == "pending");
  CHECK(assets::statusName(assets::Status::Importing) == "importing");
  CHECK(assets::statusName(assets::Status::Ready) == "ready");
  CHECK(assets::statusName(assets::Status::Failed) == "failed");
}
