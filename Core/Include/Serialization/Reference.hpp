#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <string>

namespace serialization {

/**
 * @brief The bits of the null entity handle (`ecs::Entity{}`: index all ones, generation 0), which `Kind::Entity` reads
 * and writes as `null` without asking anybody. `ECS/EntityType.hpp` checks that this is what the ECS means.
 */
inline constexpr std::uint64_t nullEntityBits = 0xFFFFFFFFull;

/** @brief Whether handle bits are a null handle: the index half is all ones, whatever the generation (`Entity::isNull`). */
constexpr bool isNullEntity(std::uint64_t handle) noexcept { return (handle & 0xFFFFFFFFull) == 0xFFFFFFFFull; }

/**
 * @brief What a document that holds references to things outside the walker's knowledge tells it:
 * Docs/adr/006-world-snapshots.md.
 *
 * An entity handle in memory (an index and a generation) means nothing in another run, so a document holds the *number
 * of the entity in the document* instead, and an asset is the virtual path of its file. The walker (`Convert.hpp`) does
 * not know what an entity is or whether a path exists: it asks this, through `ReadOptions::references` and
 * `WriteOptions::references`. Without one, an entity field is only `null` (the null handle), and an asset field is
 * read and written as the text it is, with nobody told.
 *
 * The handle is passed as its 64 bits, `(generation << 32) | index`, so that this header needs nothing of the ECS.
 */
class ReferenceContext {
public:
  virtual ~ReferenceContext() = default;

  /**
   * @brief Writing: the number in the document of the entity with these (non-null) handle bits.
   * @return The number; nothing, to write `null` (the handle refers to nothing that exists); or why this handle cannot be
   * written, which fails the write.
   */
  virtual std::expected<std::optional<std::uint64_t>, std::string> writeEntity(std::uint64_t handle) = 0;

  /**
   * @brief Reading: the handle bits of the entity that this number stands for in the document, or why there is none
   * (the problem is reported at the number's place in the text).
   */
  virtual std::expected<std::uint64_t, std::string> readEntity(std::uint64_t number) = 0;

  /** @brief An asset field with this (non-empty) path was read or written. */
  virtual void noteAsset(std::string const &path) = 0;
};

} // namespace serialization
