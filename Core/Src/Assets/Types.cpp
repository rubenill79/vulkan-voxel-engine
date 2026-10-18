#include "Assets/Types.hpp"

#include "Math/Hash.hpp"

namespace assets {

namespace {

/** "ASSETID1": any fixed number would do; this one is the same in every build so that ids are too. */
constexpr std::uint64_t idSeed = 0x4153534554494431ull;

} // namespace

resources::AssetId idOf(std::string_view path) noexcept {
  std::uint64_t const hash = math::hashBytes(path.data(), path.size(), idSeed);
  return resources::AssetId{hash == 0 ? 1 : hash};
}

std::string_view statusName(Status status) noexcept {
  switch (status) {
  case Status::Pending:
    return "pending";
  case Status::Importing:
    return "importing";
  case Status::Ready:
    return "ready";
  case Status::Failed:
    return "failed";
  }
  return "unknown";
}

} // namespace assets
