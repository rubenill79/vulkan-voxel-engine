#pragma once

#include <cmath>
#include <cstdint>
#include <regex>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Serialization/Value.hpp"

namespace support {

/**
 * A validator for the part of JSON Schema (draft-07) that `serialization::SchemaBuilder` writes, and nothing more: a
 * keyword it does not know is itself a problem, so that a schema that starts to use a new one cannot pass unchecked.
 * It is the test's own judge of the schema; a run against a real validator is in the notes of Docs/adr/003.
 */
class SchemaValidator {
public:
  /** The schema is copied: a validator made from `jsonSchemaOf<T>()` must not point at a temporary. */
  explicit SchemaValidator(serialization::Value root) : root_(std::move(root)) {}

  /** The problems of the instance, each with its place (`$.stacks[1].count: ...`); empty if it is valid. */
  std::vector<std::string> validate(serialization::Value const &instance) const {
    std::vector<std::string> problems;
    check(root_, instance, "$", problems, 0);
    return problems;
  }

  bool accepts(serialization::Value const &instance) const { return validate(instance).empty(); }

private:
  using Value = serialization::Value;

  static bool isNumber(Value const &v) { return v.isInteger() || v.isReal(); }

  static bool typeMatches(std::string_view type, Value const &v) {
    if (type == "null") return v.isNull();
    if (type == "boolean") return v.isBool();
    if (type == "integer") return v.isInteger() || (v.isReal() && std::floor(*v.asReal()) == *v.asReal()); // 3.0 is one
    if (type == "number") return isNumber(v);
    if (type == "string") return v.isString();
    if (type == "array") return v.isArray();
    if (type == "object") return v.isObject();
    return false;
  }

  /** Compares two numbers exactly when both are integers (64-bit bounds included); as long doubles otherwise. */
  static int compare(Value const &a, Value const &b) {
    if (a.isInteger() && b.isInteger()) {
      auto const x = a.asInt64();
      auto const y = b.asInt64();
      if (x && y) {
        return *x < *y ? -1 : (*x > *y ? 1 : 0);
      }
      if (!x && !y) { // both above the range of int64_t
        return *a.asUInt64() < *b.asUInt64() ? -1 : (*a.asUInt64() > *b.asUInt64() ? 1 : 0);
      }
      return x ? -1 : 1; // the one that does not fit int64_t is the larger
    }
    auto const real = [](Value const &v) -> long double {
      if (v.isReal()) return *v.asReal();
      return v.asInt64() ? static_cast<long double>(*v.asInt64()) : static_cast<long double>(*v.asUInt64());
    };
    long double const x = real(a);
    long double const y = real(b);
    return x < y ? -1 : (x > y ? 1 : 0);
  }

  static std::string childPath(std::string const &path, std::string const &key) { return path + "." + key; }

  Value const *resolve(std::string_view reference) const {
    constexpr std::string_view prefix = "#/definitions/";
    if (!reference.starts_with(prefix)) return nullptr;
    Value const *definitions = root_.find("definitions");
    return definitions == nullptr ? nullptr : definitions->find(reference.substr(prefix.size()));
  }

  void check(Value const &schema, Value const &instance, std::string const &path, std::vector<std::string> &problems,
             unsigned depth) const {
    auto const problem = [&](std::string message) { problems.push_back(path + ": " + std::move(message)); };
    if (depth > 200) {
      problem("the validator went too deep");
      return;
    }
    serialization::Value::Object const *keywords = schema.asObject();
    if (keywords == nullptr) {
      problem("a schema must be an object");
      return;
    }
    if (Value const *ref = schema.find("$ref")) { // the siblings of a $ref are ignored, as the draft says
      Value const *target = ref->asString() ? resolve(*ref->asString()) : nullptr;
      if (target == nullptr) {
        problem("a reference that does not resolve");
        return;
      }
      check(*target, instance, path, problems, depth + 1);
      return;
    }
    static std::set<std::string, std::less<>> const known{
        "$schema", "$id",     "title",      "definitions", "type",     "enum",     "minimum",          "maximum",
        "items",   "minItems", "maxItems",  "properties",  "patternProperties",   "additionalProperties",
        "anyOf",   "allOf",   "required",   "readOnly",    "contentEncoding"};
    for (std::size_t k = 0; k < keywords->size(); ++k) {
      std::string const &keyword = keywords->key(k);
      if (!keyword.starts_with("x-") && !known.contains(keyword)) {
        problem("the validator does not know the keyword \"" + keyword + "\"");
      }
    }
    if (Value const *type = schema.find("type")) {
      bool matched = false;
      if (type->isString()) {
        matched = typeMatches(*type->asString(), instance);
      } else if (type->isArray()) {
        for (Value const &alternative : *type->asArray()) {
          matched = matched || (alternative.isString() && typeMatches(*alternative.asString(), instance));
        }
      }
      if (!matched) {
        problem("has the wrong type");
        return;
      }
    }
    if (Value const *names = schema.find("enum")) {
      bool found = false;
      for (Value const &name : *names->asArray()) {
        found = found || name == instance;
      }
      if (!found) problem("is not one of the listed values");
    }
    if (isNumber(instance)) {
      if (Value const *minimum = schema.find("minimum"); minimum && compare(instance, *minimum) < 0) {
        problem("is below the minimum");
      }
      if (Value const *maximum = schema.find("maximum"); maximum && compare(instance, *maximum) > 0) {
        problem("is above the maximum");
      }
    }
    if (Value const *alternatives = schema.find("anyOf")) {
      bool any = false;
      for (Value const &alternative : *alternatives->asArray()) {
        std::vector<std::string> scratch;
        check(alternative, instance, path, scratch, depth + 1);
        any = any || scratch.empty();
      }
      if (!any) problem("matches none of the alternatives");
    }
    if (Value const *parts = schema.find("allOf")) {
      for (Value const &part : *parts->asArray()) {
        check(part, instance, path, problems, depth + 1);
      }
    }
    if (Value::Array const *elements = instance.asArray()) {
      if (Value const *items = schema.find("items")) {
        for (std::size_t i = 0; i < elements->size(); ++i) {
          check(*items, (*elements)[i], path + "[" + std::to_string(i) + "]", problems, depth + 1);
        }
      }
      if (Value const *least = schema.find("minItems"); least && elements->size() < *least->asUInt64()) {
        problem("has too few elements");
      }
      if (Value const *most = schema.find("maxItems"); most && elements->size() > *most->asUInt64()) {
        problem("has too many elements");
      }
    }
    if (Value::Object const *members = instance.asObject()) {
      Value const *properties = schema.find("properties");
      Value const *patterns = schema.find("patternProperties");
      Value const *additional = schema.find("additionalProperties");
      for (std::size_t m = 0; m < members->size(); ++m) {
        std::string const &key = members->key(m);
        std::string const where = childPath(path, key);
        bool described = false;
        if (properties != nullptr) {
          if (Value const *propertySchema = properties->find(key)) {
            described = true;
            check(*propertySchema, members->value(m), where, problems, depth + 1);
          }
        }
        if (patterns != nullptr) {
          Value::Object const *list = patterns->asObject();
          for (std::size_t p = 0; p < list->size(); ++p) {
            if (std::regex_search(key, std::regex(list->key(p)))) {
              described = true;
              check(list->value(p), members->value(m), where, problems, depth + 1);
            }
          }
        }
        if (!described && additional != nullptr) {
          if (additional->isBool()) {
            if (!*additional->asBool()) problems.push_back(where + ": is not allowed here");
          } else {
            check(*additional, members->value(m), where, problems, depth + 1);
          }
        }
      }
      if (Value const *required = schema.find("required")) {
        for (Value const &name : *required->asArray()) {
          if (instance.find(*name.asString()) == nullptr) problem("lacks \"" + *name.asString() + "\"");
        }
      }
    }
  }

  Value root_;
};

} // namespace support
