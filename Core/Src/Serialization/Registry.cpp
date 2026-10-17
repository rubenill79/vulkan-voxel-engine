#include "Serialization/Registry.hpp"

#include <algorithm>
#include <set>
#include <string>

#include "Assert/Assert.hpp"
#include "Logging/Log.hpp"

namespace serialization {

namespace {

logging::Channel const channel{"serialization"};

constexpr std::size_t maxNameBytes = 128;

/** A stable name: starts with a letter, then letters, digits and `_ . : -` (a mod's types are `mod:Name`). */
bool validName(std::string_view name) noexcept {
  if (name.empty() || name.size() > maxNameBytes) {
    return false;
  }
  auto const letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
  if (!letter(name[0])) {
    return false;
  }
  return std::ranges::all_of(name, [&](char c) {
    return letter(c) || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == ':' || c == '-';
  });
}

/** Everything reachable from a type that needs checking and registering. */
struct Reachable {
  std::vector<StructDesc const *> structs;
  std::vector<EnumDesc const *> enums;
  std::set<void const *> seen;

  void visit(TypeDesc const &type) {
    switch (type.kind) {
    case Kind::Struct: {
      StructDesc const &desc = type.structure();
      if (!seen.insert(&desc).second) {
        return;
      }
      structs.push_back(&desc);
      for (FieldDesc const &field : desc.fields) {
        visit(field.type());
      }
      break;
    }
    case Kind::Enum: {
      EnumDesc const &desc = type.enumeration();
      if (seen.insert(&desc).second) {
        enums.push_back(&desc);
      }
      break;
    }
    case Kind::Sequence:
    case Kind::FixedArray:
    case Kind::Optional:
    case Kind::Map:
      visit(type.element());
      break;
    default:
      break;
    }
  }
};

bool checkStruct(StructDesc const &desc) {
  bool ok = true;
  auto const problem = [&](std::string const &what) {
    logging::error(channel, "the type \"{}\" is not valid: {}", desc.name, what);
    ok = false;
  };
  if (!validName(desc.name)) {
    problem("its name must start with a letter, hold only letters, digits and _ . : -, and be at most 128 bytes");
  }
  if (desc.version == 0) {
    problem("its version starts at 1");
  }
  std::set<std::string_view> names;
  for (FieldDesc const &field : desc.fields) {
    if (field.name.empty() || field.name[0] == '$') {
      problem("a field has an empty name or one that starts with '$' (those are the format's own)");
      continue;
    }
    if (!names.insert(field.name).second) {
      problem("the field name \"" + std::string(field.name) + "\" is used twice");
    }
    if (field.type == nullptr) {
      problem("the field \"" + std::string(field.name) + "\" has no type");
      continue;
    }
    if (std::uint64_t{field.offset} + field.type().size > desc.size) {
      problem("the field \"" + std::string(field.name) + "\" is not inside the struct");
    }
  }
  for (FieldDesc const &field : desc.fields) {
    for (std::string_view alias : field.aliases) {
      if (alias.empty()) {
        continue;
      }
      if (alias[0] == '$') {
        problem("the former name \"" + std::string(alias) + "\" starts with '$'");
      } else if (!names.insert(alias).second) {
        problem("the former name \"" + std::string(alias) + "\" is also another name of the struct");
      }
    }
  }
  return ok;
}

bool checkEnum(EnumDesc const &desc) {
  bool ok = true;
  auto const problem = [&](std::string const &what) {
    logging::error(channel, "the enum \"{}\" is not valid: {}", desc.name, what);
    ok = false;
  };
  if (!validName(desc.name)) {
    problem("its name must start with a letter, hold only letters, digits and _ . : -, and be at most 128 bytes");
  }
  if (desc.values.empty()) {
    problem("it has no values");
  }
  std::set<std::string_view> names;
  std::set<std::int64_t> numbers;
  for (EnumValue const &entry : desc.values) {
    if (entry.name.empty() || !names.insert(entry.name).second) {
      problem("a value name is empty or used twice: \"" + std::string(entry.name) + "\"");
    }
    if (!numbers.insert(entry.value).second) {
      problem("two values have the number " + std::to_string(entry.value) + " (it could not be written back)");
    }
  }
  return ok;
}

} // namespace

bool TypeRegistry::add(TypeDesc const &type) {
  Reachable reachable;
  reachable.visit(type);

  bool ok = true;
  std::map<std::string_view, void const *> batch; // names in this call, struct and enum alike
  for (StructDesc const *desc : reachable.structs) {
    ok = checkStruct(*desc) && ok;
    auto const [position, inserted] = batch.emplace(desc->name, desc);
    if (!inserted && position->second != desc) {
      logging::error(channel, "the name \"{}\" is used by two different types", desc->name);
      ok = false;
    }
    auto const existing = structs_.find(desc->name);
    if (existing != structs_.end() && existing->second != desc) {
      logging::error(channel, "the name \"{}\" is already used by another type", desc->name);
      ok = false;
    }
  }
  for (EnumDesc const *desc : reachable.enums) {
    ok = checkEnum(*desc) && ok;
    auto const [position, inserted] = batch.emplace(desc->name, desc);
    if (!inserted && position->second != desc) {
      logging::error(channel, "the name \"{}\" is used by two different types", desc->name);
      ok = false;
    }
    auto const existing = enums_.find(desc->name);
    if (existing != enums_.end() && existing->second != desc) {
      logging::error(channel, "the name \"{}\" is already used by another enum", desc->name);
      ok = false;
    }
  }
  if (!ok) {
    return false;
  }
  for (StructDesc const *desc : reachable.structs) {
    structs_.emplace(std::string(desc->name), desc);
  }
  for (EnumDesc const *desc : reachable.enums) {
    enums_.emplace(std::string(desc->name), desc);
  }
  return true;
}

StructDesc const *TypeRegistry::find(std::string_view name) const noexcept {
  auto const found = structs_.find(name);
  return found == structs_.end() ? nullptr : found->second;
}

std::vector<StructDesc const *> TypeRegistry::all() const {
  std::vector<StructDesc const *> result;
  result.reserve(structs_.size());
  for (auto const &entry : structs_) { // a map: already in name order
    result.push_back(entry.second);
  }
  return result;
}

void TypeRegistry::addMigration(std::string_view typeName, std::uint32_t fromVersion, Migration migration) {
  ENGINE_ASSERT(fromVersion >= 1, "versions start at 1");
  ENGINE_ASSERT(migration != nullptr, "a migration must be a function");
  migrations_.insert_or_assign({std::string(typeName), fromVersion}, std::move(migration));
}

TypeRegistry::Migration const *TypeRegistry::migration(std::string_view typeName, std::uint32_t fromVersion) const
    noexcept {
  auto const found = migrations_.find({std::string(typeName), fromVersion});
  return found == migrations_.end() ? nullptr : &found->second;
}

} // namespace serialization
