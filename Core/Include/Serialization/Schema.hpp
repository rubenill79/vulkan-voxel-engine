#pragma once

#include <map>
#include <string>
#include <string_view>

#include "Serialization/Type.hpp"
#include "Serialization/Value.hpp"

/**
 * @brief JSON Schema (draft-07) written out of the descriptors: Docs/adr/003-reflection-and-serialization.md.
 *
 * For editors' autocomplete and validation of the files a modder writes (`"$schema": "blocks.schema.json"` in VS Code), and
 * the "validate this mod" step of the tools, without a second description of the data to keep in step with the first.
 * The schema describes the documents that `writeObject` makes (and the text writer prints), and says nothing that
 * `readObject` would refuse, with these differences, all on the side of letting more through:
 *
 * - **Nothing is required.** A field missing from a document keeps its default, so a partial document is valid.
 * - **Unknown keys are allowed** (the reader warns about them), and so are `"$version"`-less structs. A field under one of
 *   its former names (`renamedFrom`) is allowed as an unknown key, and not checked; the current name carries a note of the
 *   former ones in `x-renamedFrom`.
 * - **A number is a number.** A `float` field takes any JSON number, though the reader refuses one too large for a `float`;
 *   an integer field takes exactly the range of its width, and also a number with no fraction written as a real (`3.0`),
 *   because JSON Schema cannot tell `3.0` from `3` (the reader refuses it: a real never goes into an integer field).
 * - **An entity is a whole number or `null`** (the number of an entity in the document); whether that entity exists is for
 *   the load.
 * - **The inspector's extras are annotations, not limits**: a range is `x-range`, a unit `x-unit`, a tooltip key
 *   `x-tooltip`, a colour `x-color`, a hidden field `x-hidden`, and `readOnly` is the draft's own. The reader does not enforce
 *   a range, so neither does the schema.
 *
 * Every struct and enum is a named entry in `definitions` (so a struct that contains itself is a cycle of `$ref`s), sorted
 * by name, and the same descriptors give the same text. The binary format has no schema in this sense: it carries its own.
 */
namespace serialization {

/** @brief The `"$schema"` of what is written. */
inline constexpr std::string_view jsonSchemaDialect = "http://json-schema.org/draft-07/schema#";

struct SchemaOptions {
  /** @brief The schema's `"$id"`; none if empty. */
  std::string id;
  /** @brief Its `"title"`; empty means the name of the root struct or enum, and none for any other root. */
  std::string title;
};

/**
 * @brief Collects the definitions of the structs and enums that the schemas of several types reach, so that a document that
 * holds many types (a world snapshot: one object of components by name) has them once.
 */
class SchemaBuilder {
public:
  /**
   * @brief The schema of a type: written out where it is a plain kind, and a `{"$ref": "#/definitions/<name>"}` for a struct or
   * an enum, whose definition is collected (with everything it reaches).
   */
  Value schemaOf(TypeDesc const &type);

  /**
   * @brief The whole document: `"$schema"`, `"$id"` and `"title"` when given, the members of `root` (an object), and the
   * collected `"definitions"`. It hands the definitions over, and the builder is empty again afterwards.
   */
  Value finish(Value root, std::string_view title = {}, std::string_view id = {});

private:
  Value fieldSchema(FieldDesc const &field);
  Value structDefinition(StructDesc const &desc);

  std::map<std::string, Value, std::less<>> definitions_;
};

/** @brief The schema of the documents of a type, a whole file: a struct's `$ref` beside its `definitions`, or a plain root. */
Value jsonSchema(TypeDesc const &type, SchemaOptions const &options = {});

template <class T> Value jsonSchemaOf(SchemaOptions const &options = {}) { return jsonSchema(typeOf<T>(), options); }

} // namespace serialization
