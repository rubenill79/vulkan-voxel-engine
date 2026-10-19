#include "Serialization/Value.hpp"

#include <bit>
#include <cmath>
#include <limits>
#include <utility>

#include "Assert/Assert.hpp"

namespace serialization {

Value Value::boolean(bool value) {
  Value result;
  result.storage_ = value;
  return result;
}

Value Value::integer(std::int64_t value) {
  Value result;
  result.storage_ = value;
  return result;
}

Value Value::unsignedInteger(std::uint64_t value) {
  if (value <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
    return integer(static_cast<std::int64_t>(value));
  }
  Value result;
  result.storage_ = value;
  return result;
}

Value Value::real(double value) {
  ENGINE_ASSERT(std::isfinite(value), "a Value cannot hold NaN or infinity");
  Value result;
  result.storage_ = value;
  return result;
}

Value Value::string(std::string value) {
  Value result;
  result.storage_ = std::move(value);
  return result;
}

Value Value::array(Array elements) {
  Value result;
  result.storage_ = std::move(elements);
  return result;
}

Value Value::object(Object members) {
  Value result;
  result.storage_ = std::move(members);
  return result;
}

Value Value::bytes(Bytes data) {
  Value result;
  result.storage_ = std::move(data);
  return result;
}

Value::Kind Value::kind() const noexcept { return static_cast<Kind>(storage_.index()); }

std::optional<bool> Value::asBool() const noexcept {
  if (auto const *value = std::get_if<bool>(&storage_)) {
    return *value;
  }
  return std::nullopt;
}

std::optional<std::int64_t> Value::asInt64() const noexcept {
  if (auto const *value = std::get_if<std::int64_t>(&storage_)) {
    return *value;
  }
  return std::nullopt;
}

std::optional<std::uint64_t> Value::asUInt64() const noexcept {
  if (auto const *value = std::get_if<std::int64_t>(&storage_)) {
    if (*value >= 0) {
      return static_cast<std::uint64_t>(*value);
    }
    return std::nullopt;
  }
  if (auto const *value = std::get_if<std::uint64_t>(&storage_)) {
    return *value;
  }
  return std::nullopt;
}

std::optional<double> Value::asReal() const noexcept {
  if (auto const *value = std::get_if<double>(&storage_)) {
    return *value;
  }
  return std::nullopt;
}

std::string const *Value::asString() const noexcept { return std::get_if<std::string>(&storage_); }

Value::Array const *Value::asArray() const noexcept { return std::get_if<Array>(&storage_); }

Value::Array *Value::asArray() noexcept { return std::get_if<Array>(&storage_); }

Value::Object const *Value::asObject() const noexcept { return std::get_if<Object>(&storage_); }

Value::Object *Value::asObject() noexcept { return std::get_if<Object>(&storage_); }

Value::Bytes const *Value::asBytes() const noexcept { return std::get_if<Bytes>(&storage_); }

void Value::Object::add(std::string key, Value value) {
  keys_.push_back(std::move(key));
  values_.push_back(std::move(value));
}

void Value::Object::reserve(std::size_t count) {
  keys_.reserve(count);
  values_.reserve(count);
}

Value const *Value::Object::find(std::string_view key) const noexcept {
  for (std::size_t i = 0; i < keys_.size(); ++i) {
    if (keys_[i] == key) {
      return &values_[i];
    }
  }
  return nullptr;
}

Value *Value::Object::find(std::string_view key) noexcept {
  return const_cast<Value *>(static_cast<Object const *>(this)->find(key));
}

Value &Value::Object::set(std::string key, Value value) {
  if (Value *existing = find(key)) {
    *existing = std::move(value);
    return *existing;
  }
  add(std::move(key), std::move(value));
  return values_.back();
}

bool operator==(Value::Object const &a, Value::Object const &b) noexcept {
  return a.keys_ == b.keys_ && a.values_ == b.values_;
}

Value const *Value::find(std::string_view key) const noexcept {
  if (auto const *members = asObject()) {
    return members->find(key);
  }
  return nullptr;
}

Value *Value::find(std::string_view key) noexcept {
  return const_cast<Value *>(static_cast<Value const *>(this)->find(key));
}

void Value::append(Value element) {
  Array *elements = asArray();
  ENGINE_CHECK(elements != nullptr, "append on a Value that is not an array");
  if (elements != nullptr) {
    elements->push_back(std::move(element));
  }
}

Value &Value::set(std::string key, Value value) {
  Object *members = asObject();
  ENGINE_CHECK(members != nullptr, "set on a Value that is not an object");
  static Value dummy; // only reached when the check above has returned, which a handler that carries on allows
  if (members == nullptr) {
    return dummy;
  }
  return members->set(std::move(key), std::move(value));
}

std::size_t Value::nodeCount() const noexcept {
  std::size_t count = 1;
  if (auto const *elements = asArray()) {
    for (Value const &element : *elements) {
      count += element.nodeCount();
    }
  } else if (auto const *members = asObject()) {
    for (std::size_t i = 0; i < members->size(); ++i) {
      count += members->value(i).nodeCount();
    }
  }
  return count;
}

bool operator==(Value const &a, Value const &b) noexcept {
  if (a.kind() != b.kind()) {
    return false;
  }
  switch (a.kind()) {
  case Value::Kind::Null:
    return true;
  case Value::Kind::Bool:
    return *a.asBool() == *b.asBool();
  case Value::Kind::Int:
    return *a.asInt64() == *b.asInt64();
  case Value::Kind::UInt:
    return *a.asUInt64() == *b.asUInt64();
  case Value::Kind::Real:
    return std::bit_cast<std::uint64_t>(*a.asReal()) == std::bit_cast<std::uint64_t>(*b.asReal());
  case Value::Kind::String:
    return *a.asString() == *b.asString();
  case Value::Kind::Array: {
    Value::Array const &x = *a.asArray();
    Value::Array const &y = *b.asArray();
    if (x.size() != y.size()) {
      return false;
    }
    for (std::size_t i = 0; i < x.size(); ++i) {
      if (!(x[i] == y[i])) {
        return false;
      }
    }
    return true;
  }
  case Value::Kind::Object: {
    return *a.asObject() == *b.asObject();
  }
  case Value::Kind::Bytes:
    return *a.asBytes() == *b.asBytes();
  }
  return false;
}

} // namespace serialization
