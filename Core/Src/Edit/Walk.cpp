#include "Edit/Walk.hpp"

#include <cstring>
#include <format>
#include <span>

#include "Serialization/Reference.hpp"

namespace edit {

using namespace serialization;

namespace {

/** What a field says about the rows under it. */
struct Context {
  bool readOnly = false;
  bool hasRange = false;
  double rangeMin = 0;
  double rangeMax = 0;
  std::string_view unit;
};

/** An enum's stored number: it is as wide as its underlying type says, signed or not. */
std::int64_t enumRaw(TypeDesc const &type, void const *data) noexcept {
  return type.isSigned ? readInteger(type, data) : static_cast<std::int64_t>(readUnsigned(type, data));
}

bool isNumber(TypeDesc const &type) noexcept { return type.kind == Kind::Float || type.kind == Kind::Int || type.kind == Kind::UInt; }

struct Walker {
  Visitor &visitor;
  WalkOptions options;
  Path path;

  template <class Body> void group(Row const &row, Body &&body) {
    if (row.depth >= options.maxDepth) {
      visitor.leaf(row); // too deep to go on: shown as a row that has contents
      return;
    }
    if (!visitor.beginGroup(row)) {
      return;
    }
    body();
    visitor.endGroup(row);
  }

  std::pair<std::size_t, std::size_t> windowOf(Row const &row, std::size_t count) {
    auto [first, last] = visitor.window(row, count);
    last = std::min(last, count);
    first = std::min(first, last);
    return {first, last};
  }

  void visit(TypeDesc const &type, void const *data, std::string_view label, std::string_view tooltip, Context const &context, bool color,
             std::size_t depth) {
    Row row;
    row.path = &path;
    row.label = label;
    row.type = &type;
    row.data = data;
    row.readOnly = context.readOnly;
    row.hasRange = context.hasRange;
    row.rangeMin = context.rangeMin;
    row.rangeMax = context.rangeMax;
    row.unit = context.unit;
    row.tooltipKey = tooltip;
    row.depth = depth;
    switch (type.kind) {
    case Kind::Bool:
      row.widget = Widget::Bool;
      visitor.leaf(row);
      return;
    case Kind::Int:
      row.widget = Widget::Integer;
      visitor.leaf(row);
      return;
    case Kind::UInt:
      row.widget = Widget::Unsigned;
      visitor.leaf(row);
      return;
    case Kind::Float:
      row.widget = Widget::Real;
      visitor.leaf(row);
      return;
    case Kind::String:
      row.widget = Widget::Text;
      visitor.leaf(row);
      return;
    case Kind::Enum:
      row.widget = Widget::Choice;
      visitor.leaf(row);
      return;
    case Kind::Entity:
      row.widget = Widget::Entity;
      visitor.leaf(row);
      return;
    case Kind::Asset:
      row.widget = Widget::Asset;
      visitor.leaf(row);
      return;
    case Kind::Blob:
      row.widget = Widget::Blob;
      row.count = type.blob->size(data);
      visitor.leaf(row);
      return;
    case Kind::FixedArray: {
      TypeDesc const &element = type.element();
      row.count = type.count;
      if (isNumber(element) && type.count >= 2 && type.count <= 4) {
        row.widget = color && element.kind == Kind::Float && type.count >= 3 ? Widget::Color : Widget::Vector;
        visitor.leaf(row);
        return;
      }
      row.widget = Widget::Array;
      group(row, [&] {
        for (std::size_t i = 0; i < type.count; ++i) {
          path.push_back(PathStep::at(i));
          std::string const elementLabel = std::format("[{}]", i);
          visit(element, static_cast<char const *>(data) + i * element.size, elementLabel, {}, context, color, depth + 1);
          path.pop_back();
        }
      });
      return;
    }
    case Kind::Struct: {
      StructDesc const &structure = type.structure();
      row.widget = Widget::Struct;
      for (FieldDesc const &field : structure.fields) {
        row.count += (field.flags & FieldHidden) == 0 ? 1 : 0;
      }
      group(row, [&] {
        for (FieldDesc const &field : structure.fields) {
          if ((field.flags & FieldHidden) != 0) {
            continue;
          }
          Context inner;
          inner.readOnly = context.readOnly || (field.flags & FieldReadOnly) != 0;
          inner.hasRange = field.hasRange;
          inner.rangeMin = field.rangeMin;
          inner.rangeMax = field.rangeMax;
          inner.unit = field.unitName;
          path.push_back(PathStep::name(std::string(field.name)));
          visit(field.type(), static_cast<char const *>(data) + field.offset, field.name, field.tooltipKey, inner, (field.flags & FieldColor) != 0, depth + 1);
          path.pop_back();
        }
      });
      return;
    }
    case Kind::Sequence: {
      std::size_t const count = type.sequence->size(data);
      row.widget = Widget::Sequence;
      row.count = count;
      TypeDesc const &element = type.element();
      group(row, [&] {
        auto const [first, last] = windowOf(row, count);
        for (std::size_t i = first; i < last; ++i) {
          path.push_back(PathStep::at(i));
          std::string const elementLabel = std::format("[{}]", i);
          visit(element, type.sequence->at(data, i), elementLabel, {}, context, color, depth + 1);
          path.pop_back();
        }
        if (last - first < count) {
          visitor.truncated(row, first, last);
        }
      });
      return;
    }
    case Kind::Map: {
      std::size_t const count = type.map->size(data);
      row.widget = Widget::Map;
      row.count = count;
      group(row, [&] {
        auto const [first, last] = windowOf(row, count);
        struct Visit {
          Walker *self;
          TypeDesc const *element;
          Context const *context;
          bool color;
          std::size_t first, last, index, depth;
        } state{this, &type.element(), &context, color, first, last, 0, depth + 1};
        type.map->forEach(data, &state, [](void *raw, std::string const &key, void const *value) {
          Visit &v = *static_cast<Visit *>(raw);
          if (v.index >= v.first && v.index < v.last) {
            v.self->path.push_back(PathStep::name(key));
            v.self->visit(*v.element, value, key, {}, *v.context, v.color, v.depth);
            v.self->path.pop_back();
          }
          ++v.index;
        });
        if (last - first < count) {
          visitor.truncated(row, first, last);
        }
      });
      return;
    }
    case Kind::Optional: {
      row.widget = Widget::Optional;
      row.present = type.optional->has(data);
      row.count = row.present ? 1 : 0;
      group(row, [&] {
        if (row.present) {
          // The optional is looked through: what it holds is at the optional's own path.
          visit(type.element(), type.optional->get(data), "value", {}, context, color, depth + 1);
        }
      });
      return;
    }
    }
  }
};

class DumpVisitor final : public Visitor {
public:
  std::string text;

  void leaf(Row const &row) override { line(row); }
  bool beginGroup(Row const &row) override {
    line(row);
    return true;
  }
  void endGroup(Row const &) override {}
  void truncated(Row const &row, std::size_t first, std::size_t last) override {
    text.append((row.depth + 1) * 2, ' ');
    text += std::format("... {} of {} shown ([{}, {}))\n", last - first, row.count, first, last);
  }

private:
  static std::string quote(std::string_view text_) {
    std::string result = "\"";
    for (char c : text_) {
      switch (c) {
      case '"': result += "\\\""; break;
      case '\\': result += "\\\\"; break;
      case '\n': result += "\\n"; break;
      case '\t': result += "\\t"; break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          result += std::format("\\x{:02x}", static_cast<unsigned>(static_cast<unsigned char>(c)));
        } else {
          result += c;
        }
      }
    }
    result += '"';
    return result;
  }

  static std::string number(TypeDesc const &type, void const *data) {
    return type.bytes == 4 ? std::format("{}", static_cast<float>(readReal(type, data))) : std::format("{}", readReal(type, data));
  }

  static std::string valueText(Row const &row) {
    TypeDesc const &type = *row.type;
    switch (row.widget) {
    case Widget::Bool:
      return *static_cast<bool const *>(row.data) ? "true" : "false";
    case Widget::Integer:
      return std::format("{}", readInteger(type, row.data));
    case Widget::Unsigned:
      return std::format("{}", readUnsigned(type, row.data));
    case Widget::Real:
      return number(type, row.data);
    case Widget::Text:
      return quote(*static_cast<std::string const *>(row.data));
    case Widget::Choice: {
      std::string_view const name = enumName(type, row.data);
      return name.empty() ? std::format("?{}", enumRaw(type, row.data)) : std::string(name);
    }
    case Widget::Vector:
    case Widget::Color: {
      TypeDesc const &element = type.element();
      std::string result = "[";
      for (std::size_t i = 0; i < type.count; ++i) {
        void const *component = static_cast<char const *>(row.data) + i * element.size;
        if (i != 0) {
          result += ", ";
        }
        if (element.kind == Kind::Float) {
          result += number(element, component);
        } else if (element.kind == Kind::Int) {
          result += std::format("{}", readInteger(element, component));
        } else {
          result += std::format("{}", readUnsigned(element, component));
        }
      }
      return result + "]";
    }
    case Widget::Entity: {
      std::uint64_t const bits = readEntityBits(row.data);
      return isNullEntity(bits) ? std::string("null") : std::format("#{}.{}", bits & 0xFFFFFFFFull, bits >> 32);
    }
    case Widget::Asset: {
      std::string const &path = *static_cast<std::string const *>(row.data);
      return path.empty() ? std::string("null") : quote(path);
    }
    case Widget::Blob:
      return std::format("{} bytes", row.count);
    case Widget::Struct:
      return std::string(type.structure().name);
    case Widget::Sequence:
    case Widget::Array:
      return std::format("[{}]", row.count);
    case Widget::Map:
      return std::format("{{{}}}", row.count);
    case Widget::Optional:
      return row.present ? "some" : "none";
    }
    return {};
  }

  void line(Row const &row) {
    text.append(row.depth * 2, ' ');
    text += row.label.empty() ? std::string_view("$") : row.label;
    text += ' ';
    text += widgetName(row.widget);
    text += ' ';
    text += valueText(row);
    if (row.readOnly) {
      text += " readonly";
    }
    if (row.hasRange) {
      text += std::format(" range=[{}, {}]", row.rangeMin, row.rangeMax);
    }
    if (!row.unit.empty()) {
      text += std::format(" unit={}", row.unit);
    }
    if (!row.tooltipKey.empty()) {
      text += std::format(" tip={}", row.tooltipKey);
    }
    text += '\n';
  }
};

} // namespace

std::string_view widgetName(Widget widget) noexcept {
  switch (widget) {
  case Widget::Bool: return "bool";
  case Widget::Integer: return "integer";
  case Widget::Unsigned: return "unsigned";
  case Widget::Real: return "real";
  case Widget::Text: return "text";
  case Widget::Choice: return "choice";
  case Widget::Vector: return "vector";
  case Widget::Color: return "color";
  case Widget::Entity: return "entity";
  case Widget::Asset: return "asset";
  case Widget::Blob: return "blob";
  case Widget::Struct: return "struct";
  case Widget::Sequence: return "sequence";
  case Widget::Array: return "array";
  case Widget::Map: return "map";
  case Widget::Optional: return "optional";
  }
  return "?";
}

void walk(TypeDesc const &type, void const *object, Visitor &visitor, WalkOptions const &options) {
  Walker walker{visitor, options, {}};
  walker.visit(type, object, {}, {}, Context{}, false, 0);
}

std::int64_t readInteger(TypeDesc const &type, void const *data) noexcept {
  switch (type.bytes) {
  case 1: { std::int8_t v; std::memcpy(&v, data, 1); return v; }
  case 2: { std::int16_t v; std::memcpy(&v, data, 2); return v; }
  case 4: { std::int32_t v; std::memcpy(&v, data, 4); return v; }
  default: { std::int64_t v; std::memcpy(&v, data, 8); return v; }
  }
}

std::uint64_t readUnsigned(TypeDesc const &type, void const *data) noexcept {
  switch (type.bytes) {
  case 1: { std::uint8_t v; std::memcpy(&v, data, 1); return v; }
  case 2: { std::uint16_t v; std::memcpy(&v, data, 2); return v; }
  case 4: { std::uint32_t v; std::memcpy(&v, data, 4); return v; }
  default: { std::uint64_t v; std::memcpy(&v, data, 8); return v; }
  }
}

double readReal(TypeDesc const &type, void const *data) noexcept {
  if (type.bytes == 4) {
    float v;
    std::memcpy(&v, data, 4);
    return static_cast<double>(v);
  }
  double v;
  std::memcpy(&v, data, 8);
  return v;
}

std::string_view enumName(TypeDesc const &type, void const *data) noexcept {
  std::int64_t const raw = enumRaw(type, data);
  for (EnumValue const &value : type.enumeration().values) {
    if (value.value == raw) {
      return value.name;
    }
  }
  return {};
}

double readComponent(TypeDesc const &arrayType, void const *data, std::size_t index) noexcept {
  TypeDesc const &element = arrayType.element();
  void const *component = static_cast<char const *>(data) + index * element.size;
  switch (element.kind) {
  case Kind::Float: return readReal(element, component);
  case Kind::Int: return static_cast<double>(readInteger(element, component));
  default: return static_cast<double>(readUnsigned(element, component));
  }
}

std::uint64_t readEntityBits(void const *data) noexcept {
  std::uint64_t bits;
  std::memcpy(&bits, data, sizeof bits);
  return bits;
}

Value defaultValue(TypeDesc const &type) {
  switch (type.kind) {
  case Kind::Bool:
    return Value::boolean(false);
  case Kind::Int:
  case Kind::UInt:
    return Value::integer(0);
  case Kind::Float:
    return Value::real(0.0);
  case Kind::String:
    return Value::string({});
  case Kind::Enum: {
    std::span<EnumValue const> const values = type.enumeration().values;
    return values.empty() ? Value::integer(0) : Value::string(std::string(values.front().name));
  }
  case Kind::Struct:
  case Kind::Map:
    return Value::object();
  case Kind::Sequence:
    return Value::array();
  case Kind::FixedArray: {
    Value::Array elements;
    elements.reserve(type.count);
    for (std::uint32_t i = 0; i < type.count; ++i) {
      elements.push_back(defaultValue(type.element()));
    }
    return Value::array(std::move(elements));
  }
  case Kind::Blob:
    return Value::bytes({});
  case Kind::Optional:
  case Kind::Entity:
  case Kind::Asset:
    return Value();
  }
  return Value();
}

std::string dumpRows(TypeDesc const &type, void const *object, WalkOptions const &options) {
  DumpVisitor visitor;
  walk(type, object, visitor, options);
  return std::move(visitor.text);
}

} // namespace edit
