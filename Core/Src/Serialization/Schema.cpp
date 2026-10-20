#include "Serialization/Schema.hpp"

#include <cstdint>
#include <utility>
#include <vector>

#include "Serialization/Convert.hpp"

namespace serialization {

namespace {

using Members = std::vector<std::pair<std::string, Value>>;

Value text(std::string_view string) { return Value::string(std::string(string)); }

Value makeObject(Members members) {
  Value::Object object;
  for (auto &[key, value] : members) {
    object.add(std::move(key), std::move(value));
  }
  return Value::object(std::move(object));
}

Value typeOnly(std::string_view type) { return makeObject({{"type", text(type)}}); }

Value reference(std::string_view name) { return makeObject({{"$ref", text("#/definitions/" + std::string(name))}}); }

/** @brief An integer type: the range of its width, exactly (64-bit bounds are numbers of their own, not rounded reals). */
Value integerSchema(TypeDesc const &type) {
  unsigned const bits = type.bytes * 8u;
  Members members{{"type", text("integer")}};
  if (type.kind == Kind::Int) {
    std::int64_t const maximum = bits == 64 ? INT64_MAX : (std::int64_t{1} << (bits - 1)) - 1;
    members.emplace_back("minimum", Value::integer(-maximum - 1));
    members.emplace_back("maximum", Value::integer(maximum));
  } else {
    std::uint64_t const maximum = bits == 64 ? UINT64_MAX : (std::uint64_t{1} << bits) - 1;
    members.emplace_back("minimum", Value::integer(0));
    members.emplace_back("maximum", Value::unsignedInteger(maximum));
  }
  return makeObject(std::move(members));
}

Value enumDefinition(EnumDesc const &desc) {
  Value::Array names;
  for (EnumValue const &entry : desc.values) {
    names.push_back(text(entry.name));
  }
  return makeObject({{"type", text("string")}, {"enum", Value::array(std::move(names))}});
}

} // namespace

Value SchemaBuilder::schemaOf(TypeDesc const &type) {
  switch (type.kind) {
  case Kind::Bool:
    return typeOnly("boolean");
  case Kind::Int:
  case Kind::UInt:
    return integerSchema(type);
  case Kind::Float:
    return typeOnly("number");
  case Kind::String:
    return typeOnly("string");
  case Kind::Enum: {
    EnumDesc const &desc = type.enumeration();
    if (!definitions_.contains(desc.name)) {
      definitions_.emplace(std::string(desc.name), enumDefinition(desc));
    }
    return reference(desc.name);
  }
  case Kind::Struct: {
    StructDesc const &desc = type.structure();
    if (!definitions_.contains(desc.name)) {
      // The place is taken before the fields are walked, so that a struct that reaches itself finds its definition there.
      definitions_.emplace(std::string(desc.name), Value());
      Value definition = structDefinition(desc);
      definitions_.find(desc.name)->second = std::move(definition);
    }
    return reference(desc.name);
  }
  case Kind::Sequence:
    return makeObject({{"type", text("array")}, {"items", schemaOf(type.element())}});
  case Kind::FixedArray:
    return makeObject({{"type", text("array")},
                       {"items", schemaOf(type.element())},
                       {"minItems", Value::unsignedInteger(type.count)},
                       {"maxItems", Value::unsignedInteger(type.count)}});
  case Kind::Optional: {
    Value::Array alternatives;
    alternatives.push_back(typeOnly("null"));
    alternatives.push_back(schemaOf(type.element()));
    return makeObject({{"anyOf", Value::array(std::move(alternatives))}});
  }
  case Kind::Map:
    return makeObject({{"type", text("object")}, {"additionalProperties", schemaOf(type.element())}});
  case Kind::Entity: {
    Value::Array types;
    types.push_back(text("integer"));
    types.push_back(text("null"));
    return makeObject({{"type", Value::array(std::move(types))}, {"minimum", Value::integer(0)}});
  }
  case Kind::Asset: {
    Value::Array types;
    types.push_back(text("string"));
    types.push_back(text("null"));
    return makeObject({{"type", Value::array(std::move(types))}});
  }
  case Kind::Blob:
    return makeObject({{"type", text("string")}, {"contentEncoding", text("base64")}});
  }
  return Value::object();
}

Value SchemaBuilder::fieldSchema(FieldDesc const &field) {
  Value schema = schemaOf(field.type());
  Members extras;
  if (field.hasRange) {
    Value::Array range;
    range.push_back(Value::real(field.rangeMin));
    range.push_back(Value::real(field.rangeMax));
    extras.emplace_back("x-range", Value::array(std::move(range)));
  }
  if (!field.unitName.empty()) {
    extras.emplace_back("x-unit", text(field.unitName));
  }
  if (!field.tooltipKey.empty()) {
    extras.emplace_back("x-tooltip", text(field.tooltipKey));
  }
  if ((field.flags & FieldColor) != 0) {
    extras.emplace_back("x-color", Value::boolean(true));
  }
  if ((field.flags & FieldHidden) != 0) {
    extras.emplace_back("x-hidden", Value::boolean(true));
  }
  if ((field.flags & FieldReadOnly) != 0) {
    extras.emplace_back("readOnly", Value::boolean(true));
  }
  Value::Array formerNames;
  for (std::string_view const alias : field.aliases) {
    if (!alias.empty()) {
      formerNames.push_back(text(alias));
    }
  }
  if (!formerNames.empty()) {
    extras.emplace_back("x-renamedFrom", Value::array(std::move(formerNames)));
  }
  if (extras.empty()) {
    return schema;
  }
  // The siblings of a "$ref" are ignored by the draft, so a reference carrying notes is wrapped in an "allOf".
  if (schema.find("$ref") != nullptr) {
    Value::Array parts;
    parts.push_back(std::move(schema));
    extras.insert(extras.begin(), std::pair<std::string, Value>("allOf", Value::array(std::move(parts))));
    return makeObject(std::move(extras));
  }
  Value::Object *members = schema.asObject();
  for (auto &[key, value] : extras) {
    members->set(std::move(key), std::move(value));
  }
  return schema;
}

Value SchemaBuilder::structDefinition(StructDesc const &desc) {
  Value::Object properties;
  properties.add(std::string(versionKey),
                 makeObject({{"type", text("integer")},
                             {"minimum", Value::integer(1)},
                             {"maximum", Value::unsignedInteger(desc.version)}}));
  for (FieldDesc const &field : desc.fields) {
    properties.add(std::string(field.name), fieldSchema(field));
  }
  return makeObject({{"type", text("object")}, {"properties", Value::object(std::move(properties))}});
}

Value SchemaBuilder::finish(Value root, std::string_view title, std::string_view id) {
  Value::Object document;
  document.add("$schema", text(jsonSchemaDialect));
  if (!id.empty()) {
    document.add("$id", text(id));
  }
  if (!title.empty()) {
    document.add("title", text(title));
  }
  if (Value::Object const *members = root.asObject()) {
    for (std::size_t i = 0; i < members->size(); ++i) {
      document.set(members->key(i), members->value(i));
    }
  }
  if (!definitions_.empty()) {
    Value::Object definitions;
    for (auto &[name, definition] : definitions_) { // a std::map: sorted by name
      definitions.add(name, std::move(definition));
    }
    document.add("definitions", Value::object(std::move(definitions)));
    definitions_.clear();
  }
  return Value::object(std::move(document));
}

Value jsonSchema(TypeDesc const &type, SchemaOptions const &options) {
  SchemaBuilder builder;
  Value root = builder.schemaOf(type);
  std::string_view title = options.title;
  if (title.empty()) {
    if (type.kind == Kind::Struct) {
      title = type.structure().name;
    } else if (type.kind == Kind::Enum) {
      title = type.enumeration().name;
    }
  }
  return builder.finish(std::move(root), title, options.id);
}

} // namespace serialization
