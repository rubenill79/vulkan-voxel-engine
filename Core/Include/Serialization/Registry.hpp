#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Serialization/Type.hpp"
#include "Serialization/Value.hpp"

namespace serialization {

/**
 * @brief The described structs of a program by their stable names, and the migrations of old data.
 *
 * Made by the application and passed to whoever needs it (no global), the way the resource caches are; each layer has a
 * function that adds its own types. Adding is for start-up: once nothing is added any more, reads from several threads
 * are fine.
 */
class TypeRegistry {
public:
  /**
   * @brief Bring an object of a struct from one version to the next. It gets the object (a `Value` of kind object, the
   * file's own layout) and changes it in place, or returns false with the reason in `error`.
   */
  using Migration = std::function<bool(Value &object, std::string &error)>;

  /**
   * @brief Add a type, and every struct that is reachable from it through fields and containers.
   *
   * All or nothing: the types are checked first (a name used by two different structs, a field name used twice or
   * starting with `$`, a field outside the struct, an enum name used twice), each problem is logged on the channel
   * `serialization`, and a type with a problem adds nothing and makes this return false. Adding a type again is fine.
   */
  bool add(TypeDesc const &type);
  template <class T> bool add() { return add(typeOf<T>()); }

  /** @brief The struct with this stable name, or `nullptr`. */
  StructDesc const *find(std::string_view name) const noexcept;

  /** @brief All the structs, sorted by name (the order does not depend on the order of adding). */
  std::vector<StructDesc const *> all() const;

  /**
   * @brief Say how to bring a struct's data from `fromVersion` to `fromVersion + 1`.
   *
   * Needed for every step from a version that has files in the world to the current one; the reader chains them and
   * fails, naming the missing step, if one is absent. A second migration for the same step replaces the first.
   */
  void addMigration(std::string_view typeName, std::uint32_t fromVersion, Migration migration);

  /** @brief The migration from this version of the struct, or `nullptr`. */
  Migration const *migration(std::string_view typeName, std::uint32_t fromVersion) const noexcept;

private:
  std::map<std::string, StructDesc const *, std::less<>> structs_;
  std::map<std::string, EnumDesc const *, std::less<>> enums_;
  std::map<std::pair<std::string, std::uint32_t>, Migration> migrations_;
};

} // namespace serialization
