#pragma once

#include <string>
#include <type_traits>
#include <utility>

#include "Serialization/Type.hpp"

namespace assets {

/**
 * @brief What a component or a data struct holds to name an asset: the virtual path of its file.
 *
 * `T` says what the asset is turned into (`AssetRef<Texture>`) and is never used, so it may be an incomplete type; it
 * only keeps a texture reference from being handed to a cache of materials. The path is what asset ids are made of
 * (`idOf`, ADR 005), so a mod that replaces the file replaces what the reference reaches, and it is what a document
 * holds (`Kind::Asset`: the path as text, `null` when empty). Whether the path is a valid one and whether a file is
 * there is the VFS's and the database's to say; a reference is only a name. `AssetResources<T>::acquire(ref)` loads it.
 * Docs/adr/006-world-snapshots.md.
 */
template <class T> struct AssetRef {
  std::string path;

  bool empty() const noexcept { return path.empty(); }

  friend bool operator==(AssetRef const &, AssetRef const &) = default;
};

} // namespace assets

namespace serialization {

namespace detail {

template <class Ref> constexpr TypeDesc assetRefDesc() {
  static_assert(std::is_standard_layout_v<Ref> && sizeof(Ref) == sizeof(std::string),
                "the walker reads and writes the path as the std::string that is the reference's first member");
  TypeDesc desc;
  desc.kind = Kind::Asset;
  desc.size = static_cast<std::uint32_t>(sizeof(Ref));
  return desc;
}

} // namespace detail

template <class T> struct Leaf<assets::AssetRef<T>> {
  static constexpr TypeDesc value = detail::assetRefDesc<assets::AssetRef<T>>();
};

} // namespace serialization
