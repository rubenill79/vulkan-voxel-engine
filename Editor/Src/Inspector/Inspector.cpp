#include "Inspector/Inspector.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
#include <type_traits>
#include <utility>
#include <vector>

#include <imgui.h>

#include "Serialization/Access.hpp"
#include "Serialization/Reference.hpp"

namespace editor {

using namespace serialization;
using edit::Row;
using edit::Widget;

namespace {

/** What the document is told to do once the walk is over. */
struct Command {
  enum class Kind : std::uint8_t { Set, SetGesture, SequenceAdd, SequenceRemove, SequenceMove, MapAdd, MapRemove };

  Kind kind = Kind::Set;
  Path path;
  /** Set: the new value. SequenceAdd and MapAdd: the new element. */
  Value value;
  /** SequenceRemove and SequenceMove: the element; SequenceMove: where it goes is `target`. */
  std::size_t index = 0;
  std::size_t target = 0;
  /** MapAdd and MapRemove. */
  std::string key;
};

/** The path as a person reads it in a menu: `objects[3].scale`, not `$.objects[3].scale`. */
std::string labelOf(Path const &path) {
  std::string text = formatPath(path);
  if (text.size() == 1) {
    return "document";
  }
  text.erase(0, text.starts_with("$.") ? 2 : 1);
  return text;
}

template <class T> constexpr ImGuiDataType dataTypeOf() {
  if constexpr (std::is_same_v<T, float>) {
    return ImGuiDataType_Float;
  } else if constexpr (std::is_same_v<T, double>) {
    return ImGuiDataType_Double;
  } else if constexpr (std::is_signed_v<T>) {
    return sizeof(T) == 1 ? ImGuiDataType_S8 : sizeof(T) == 2 ? ImGuiDataType_S16 : sizeof(T) == 4 ? ImGuiDataType_S32 : ImGuiDataType_S64;
  } else {
    return sizeof(T) == 1 ? ImGuiDataType_U8 : sizeof(T) == 2 ? ImGuiDataType_U16 : sizeof(T) == 4 ? ImGuiDataType_U32 : ImGuiDataType_U64;
  }
}

template <class T> Value componentValue(T value) {
  if constexpr (std::is_floating_point_v<T>) {
    return Value::real(static_cast<double>(value));
  } else if constexpr (std::is_signed_v<T>) {
    return Value::integer(static_cast<std::int64_t>(value));
  } else {
    return Value::unsignedInteger(static_cast<std::uint64_t>(value));
  }
}

/** A double brought into the range of an integer type (rounded towards the inside of the range it came from). */
template <class T> T clampedTo(double value) {
  if (!(value > static_cast<double>(std::numeric_limits<T>::min()))) {
    return std::numeric_limits<T>::min();
  }
  if (!(value < static_cast<double>(std::numeric_limits<T>::max()))) {
    return std::numeric_limits<T>::max();
  }
  return static_cast<T>(value);
}

/** The text a unit adds after a number: `" m"`, with the percent signs of a format string doubled. */
void appendUnit(std::string &format, std::string_view unit) {
  if (unit.empty()) {
    return;
  }
  format += ' ';
  for (char c : unit) {
    format += c;
    if (c == '%') {
      format += '%';
    }
  }
}

/**
 * One drag for `count` components of the number type `T` (one for a scalar, 2 to 4 for a vector), read from the object's memory into a copy: the
 * copy is what the widget moves, and a change comes out as the `Value` of the place (a number, or an array of them). The object is never written.
 */
template <class T> bool dragComponents(char const *label, Row const &row, std::size_t count, std::string &format, Value &out) {
  std::array<T, 4> values{};
  std::memcpy(values.data(), row.data, count * sizeof(T));

  T low = std::numeric_limits<T>::lowest();
  T high = std::numeric_limits<T>::max();
  bool bounded = !std::is_floating_point_v<T>;
  if (row.hasRange && row.rangeMin <= row.rangeMax) {
    if constexpr (std::is_floating_point_v<T>) {
      low = static_cast<T>(row.rangeMin);
      high = static_cast<T>(row.rangeMax);
    } else {
      low = clampedTo<T>(std::ceil(row.rangeMin));
      high = clampedTo<T>(std::floor(row.rangeMax));
    }
    bounded = low <= high;
    if (!bounded) {
      low = std::numeric_limits<T>::lowest();
      high = std::numeric_limits<T>::max();
    }
  }

  float speed = 1.0f;
  ImGuiSliderFlags flags = ImGuiSliderFlags_AlwaysClamp;
  format.clear();
  if constexpr (std::is_floating_point_v<T>) {
    double const span = row.hasRange ? row.rangeMax - row.rangeMin : 0.0;
    double const magnitude = std::abs(static_cast<double>(values[0]));
    speed = static_cast<float>(row.hasRange && span > 0 ? span / 200.0 : std::max(0.01, magnitude * 0.005));
    format = std::is_same_v<T, float> ? "%.6g" : "%.10g";
    flags |= ImGuiSliderFlags_NoRoundToFormat;
  } else {
    double const span = row.hasRange ? row.rangeMax - row.rangeMin : 0.0;
    speed = static_cast<float>(std::max(1.0, span / 200.0));
    if constexpr (sizeof(T) == 8) {
      format = std::is_signed_v<T> ? "%lld" : "%llu";
    } else {
      format = std::is_signed_v<T> ? "%d" : "%u";
    }
  }
  appendUnit(format, row.unit);

  bool const bounds = bounded || row.hasRange;
  bool const changed = count == 1 ? ImGui::DragScalar(label, dataTypeOf<T>(), values.data(), speed, bounds ? &low : nullptr, bounds ? &high : nullptr, format.c_str(), flags)
                                  : ImGui::DragScalarN(label, dataTypeOf<T>(), values.data(), static_cast<int>(count), speed, bounds ? &low : nullptr, bounds ? &high : nullptr,
                                                       format.c_str(), flags);
  if (!changed) {
    return false;
  }
  if constexpr (std::is_floating_point_v<T>) {
    for (std::size_t i = 0; i < count; ++i) {
      if (!std::isfinite(values[i])) {
        return false; // JSON has no NaN or infinity: the drag is not offered to the document
      }
    }
  }
  if (count == 1) {
    out = componentValue(values[0]);
  } else {
    Value::Array parts;
    parts.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
      parts.push_back(componentValue(values[i]));
    }
    out = Value::array(std::move(parts));
  }
  return true;
}

bool dragNumbers(char const *label, Row const &row, TypeDesc const &element, std::size_t count, std::string &format, Value &out) {
  switch (element.kind) {
  case Kind::Float:
    return element.bytes == 4 ? dragComponents<float>(label, row, count, format, out) : dragComponents<double>(label, row, count, format, out);
  case Kind::Int:
    switch (element.bytes) {
    case 1: return dragComponents<std::int8_t>(label, row, count, format, out);
    case 2: return dragComponents<std::int16_t>(label, row, count, format, out);
    case 4: return dragComponents<std::int32_t>(label, row, count, format, out);
    default: return dragComponents<std::int64_t>(label, row, count, format, out);
    }
  default:
    switch (element.bytes) {
    case 1: return dragComponents<std::uint8_t>(label, row, count, format, out);
    case 2: return dragComponents<std::uint16_t>(label, row, count, format, out);
    case 4: return dragComponents<std::uint32_t>(label, row, count, format, out);
    default: return dragComponents<std::uint64_t>(label, row, count, format, out);
    }
  }
}

/** ImGui's way of editing a `std::string` (what `imgui_stdlib` does): the box asks for room and the string grows. */
int growString(ImGuiInputTextCallbackData *data) {
  if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
    auto *text = static_cast<std::string *>(data->UserData);
    text->resize(static_cast<std::size_t>(data->BufTextLen));
    data->Buf = text->data();
  }
  return 0;
}

bool inputText(char const *label, std::string &text) {
  return ImGui::InputText(label, text.data(), text.capacity() + 1, ImGuiInputTextFlags_CallbackResize, growString, &text);
}

} // namespace

/** The walker's visitor that draws. It collects commands and never writes to the document. */
class Inspector::Drawer final : public edit::Visitor {
public:
  explicit Drawer(Inspector &owner) : owner_(owner) {
    localizer_ = owner.options_.localizer != nullptr ? owner.options_.localizer : &owner.identity_;
    rowsPerPage_ = std::max<std::size_t>(1, owner.options_.rowsPerPage);
  }

  std::vector<Command> commands;
  std::size_t rows = 0;

  void leaf(Row const &row) override {
    ++rows;
    useLabel(row);
    ImGui::PushID(label_.c_str());
    char const *const label = label_.c_str();
    if (row.readOnly) {
      ImGui::BeginDisabled();
    }
    switch (row.widget) {
    case Widget::Bool: {
      bool value = *static_cast<bool const *>(row.data);
      if (ImGui::Checkbox(label, &value)) {
        set(row, Value::boolean(value), false);
      }
      break;
    }
    case Widget::Integer:
    case Widget::Unsigned:
    case Widget::Real: {
      Value value;
      if (dragNumbers(label, row, *row.type, 1, format_, value)) {
        set(row, std::move(value), true);
      }
      break;
    }
    case Widget::Vector: {
      Value value;
      if (dragNumbers(label, row, row.type->element(), row.count, format_, value)) {
        set(row, std::move(value), true);
      }
      break;
    }
    case Widget::Color:
      color(row);
      break;
    case Widget::Choice:
      choice(row);
      break;
    case Widget::Text:
      text(row, false);
      break;
    case Widget::Asset:
      text(row, true);
      break;
    case Widget::Entity: {
      std::uint64_t const bits = edit::readEntityBits(row.data);
      if (isNullEntity(bits)) {
        ImGui::LabelText(label, "null");
      } else {
        ImGui::LabelText(label, "#%u.%u", static_cast<unsigned>(bits & 0xFFFFFFFFull), static_cast<unsigned>(bits >> 32));
      }
      break;
    }
    case Widget::Blob:
      ImGui::LabelText(label, "%zu bytes", row.count);
      break;
    case Widget::Struct:
    case Widget::Sequence:
    case Widget::Array:
    case Widget::Map:
    case Widget::Optional:
      ImGui::LabelText(label, "(too deep to show)"); // the walker gives a group as a leaf when it has gone as far as it may
      break;
    }
    if (row.readOnly) {
      ImGui::EndDisabled();
    }
    report(row, "");
    tooltip(row);
    if (unknownAsset_) {
      unknownAsset_ = false;
      ImGui::SameLine();
      ImGui::TextDisabled("(unknown asset)");
      report(row, "unknown");
    }
    elementControls(row);
    ImGui::PopID();
  }

  bool beginGroup(Row const &row) override {
    ++rows;
    if (row.depth == 0 && row.widget != Widget::Optional) {
      parents_.push_back(parentOf(row)); // the document's own value: no node of its own
      return true;
    }
    useLabel(row);
    char const *const label = label_.c_str();
    ImGui::PushID(label);
    if (row.widget == Widget::Optional) {
      bool present = row.present;
      if (row.readOnly) {
        ImGui::BeginDisabled();
      }
      if (ImGui::Checkbox(label, &present)) {
        set(row, present ? edit::defaultValue(row.type->element()) : Value(), false);
      }
      if (row.readOnly) {
        ImGui::EndDisabled();
      }
      report(row, "has");
      tooltip(row);
      elementControls(row);
      if (!row.present) {
        ImGui::PopID();
        return false;
      }
      ImGui::TreePush(label);
      parents_.push_back(parentOf(row));
      return true;
    }

    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_None;
    if (row.depth <= 1 || (!parents_.empty() && parents_.back().widget == Widget::Optional)) {
      flags |= ImGuiTreeNodeFlags_DefaultOpen; // the top of the document, and what an optional holds (it is open to see it)
    }
    // The node's hit area runs a little past its label, and the buttons of an element start before that: let them take the pointer.
    ImGui::SetNextItemAllowOverlap();
    bool open = false;
    switch (row.widget) {
    case Widget::Sequence:
    case Widget::Array:
      open = ImGui::TreeNodeEx(label, flags, "%s  [%zu]", label, row.count);
      break;
    case Widget::Map:
      open = ImGui::TreeNodeEx(label, flags, "%s  {%zu}", label, row.count);
      break;
    default:
      open = ImGui::TreeNodeEx(label, flags, "%s", label);
      break;
    }
    report(row, "");
    tooltip(row);
    elementControls(row);
    if (!open) {
      ImGui::PopID();
      return false;
    }
    parents_.push_back(parentOf(row));
    return true;
  }

  void endGroup(Row const &row) override {
    parents_.pop_back();
    if (row.depth != 0 || row.widget == Widget::Optional) {
      ImGui::TreePop();
      ImGui::PopID();
    }
  }

  /**
   * Before the entries of a sequence or a map: the button that adds one (or the box for the new key) and, when there are more entries than a page,
   * the pager. They come first because a page of a hundred rows would put them out of reach at its end.
   */
  std::pair<std::size_t, std::size_t> window(Row const &row, std::size_t count) override {
    if (!row.readOnly) {
      if (row.widget == Widget::Sequence) {
        sequenceAdd(row);
      } else if (row.widget == Widget::Map) {
        mapAdd(row);
      }
    }
    if (count <= rowsPerPage_) {
      return {0, count};
    }
    ImGuiID const id = ImGui::GetID("##page");
    auto const found = owner_.pages_.find(id);
    std::size_t const lastPage = (count - 1) / rowsPerPage_;
    std::size_t const page = found == owner_.pages_.end() ? 0 : std::min(found->second, lastPage);
    pager(row, id, page, lastPage);
    return {page * rowsPerPage_, std::min(count, (page + 1) * rowsPerPage_)};
  }

private:
  /** What the rows inside a group need to know about it (the element buttons of a row, and the group's own end). */
  struct Parent {
    Widget widget = Widget::Struct;
    std::size_t count = 0;
    bool readOnly = false;
    Path path;
  };

  Parent parentOf(Row const &row) const {
    Parent parent;
    parent.widget = row.widget;
    parent.count = row.count;
    parent.readOnly = row.readOnly;
    if (row.widget == Widget::Sequence || row.widget == Widget::Map) {
      parent.path = *row.path;
    }
    return parent;
  }

  void useLabel(Row const &row) {
    label_.assign(row.label);
    if (label_.empty()) {
      label_ = row.depth == 0 ? "value" : "(empty)";
    }
  }

  /** Tell the options' `onItem` where the item just drawn is (a script's way to find it). */
  void report(Row const &row, char const *suffix) {
    if (!owner_.options_.onItem) {
      return;
    }
    std::string text = formatPath(*row.path);
    if (*suffix != 0) {
      text += '#';
      text += suffix;
    }
    owner_.options_.onItem(text, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  }

  void setPage(ImGuiID id, std::size_t page) {
    if (page == 0) {
      owner_.pages_.erase(id);
    } else {
      owner_.pages_[id] = page;
    }
  }

  void set(Row const &row, Value value, bool gesture) {
    Command command;
    command.kind = gesture ? Command::Kind::SetGesture : Command::Kind::Set;
    command.path = *row.path;
    command.value = std::move(value);
    commands.push_back(std::move(command));
  }

  void tooltip(Row const &row) {
    if (row.tooltipKey.empty() || !ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) {
      return;
    }
    std::string const text = localizer_->text(row.tooltipKey);
    ImGui::SetTooltip("%s", text.c_str());
  }

  /** After a row that is an element of a sequence or an entry of a map: remove and move, on the row's own line. */
  void elementControls(Row const &row) {
    if (parents_.empty() || parents_.back().readOnly || row.path->empty()) {
      return;
    }
    Parent const &parent = parents_.back();
    PathStep const &step = row.path->back();
    if (parent.widget == Widget::Sequence && step.isIndex) {
      ImGui::SameLine();
      bool const removed = ImGui::SmallButton("x##remove");
      report(row, "remove");
      if (removed) {
        Command command;
        command.kind = Command::Kind::SequenceRemove;
        command.path = parent.path;
        command.index = step.index;
        commands.push_back(std::move(command));
      }
      if (step.index > 0) {
        ImGui::SameLine();
        bool const raised = ImGui::SmallButton("^##up");
        report(row, "up");
        if (raised) {
          Command command;
          command.kind = Command::Kind::SequenceMove;
          command.path = parent.path;
          command.index = step.index;
          command.target = step.index - 1;
          commands.push_back(std::move(command));
        }
      }
      if (step.index + 1 < parent.count) {
        ImGui::SameLine();
        bool const lowered = ImGui::SmallButton("v##down");
        report(row, "down");
        if (lowered) {
          Command command;
          command.kind = Command::Kind::SequenceMove;
          command.path = parent.path;
          command.index = step.index;
          command.target = step.index + 1;
          commands.push_back(std::move(command));
        }
      }
    } else if (parent.widget == Widget::Map && !step.isIndex) {
      ImGui::SameLine();
      bool const removed = ImGui::SmallButton("x##remove");
      report(row, "remove");
      if (removed) {
        Command command;
        command.kind = Command::Kind::MapRemove;
        command.path = parent.path;
        command.key = step.key;
        commands.push_back(std::move(command));
      }
    }
  }

  void sequenceAdd(Row const &row) {
    bool const added = ImGui::SmallButton("+ add##add");
    report(row, "add");
    if (!added) {
      return;
    }
    Command command;
    command.kind = Command::Kind::SequenceAdd;
    command.path = *row.path;
    command.value = edit::defaultValue(row.type->element());
    commands.push_back(std::move(command));
    // The new element is the last one: show the page it is on.
    std::size_t const page = row.count / rowsPerPage_;
    if (page > 0) {
      owner_.pages_[ImGui::GetID("##page")] = page;
    }
  }

  void pager(Row const &row, ImGuiID id, std::size_t page, std::size_t lastPage) {
    ImGui::SameLine();
    ImGui::BeginDisabled(page == 0);
    bool const back = ImGui::SmallButton("<##prev");
    report(row, "prev");
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(page >= lastPage);
    bool const forward = ImGui::SmallButton(">##next");
    report(row, "next");
    ImGui::EndDisabled();
    ImGui::SameLine();
    std::size_t const first = page * rowsPerPage_ + 1;
    ImGui::TextDisabled("%zu to %zu of %zu", first, std::min(row.count, (page + 1) * rowsPerPage_), row.count);
    if (back) {
      setPage(id, page - 1);
    } else if (forward) {
      setPage(id, page + 1);
    }
  }

  void mapAdd(Row const &row) {
    ImGuiID const id = ImGui::GetID("##newkey");
    std::string &key = owner_.newKeys_[id];
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10);
    inputText("##newkey", key);
    report(row, "key");
    ImGui::SameLine();
    bool const taken = key.empty() || row.type->map->find(row.data, key) != nullptr;
    ImGui::BeginDisabled(taken);
    bool const added = ImGui::SmallButton("+ add##add");
    report(row, "add");
    if (added) {
      Command command;
      command.kind = Command::Kind::MapAdd;
      command.path = *row.path;
      command.key = key;
      command.value = edit::defaultValue(row.type->element());
      commands.push_back(std::move(command));
      key.clear();
    }
    ImGui::EndDisabled();
  }

  void color(Row const &row) {
    std::array<float, 4> components{};
    for (std::size_t i = 0; i < row.count; ++i) {
      components[i] = static_cast<float>(edit::readComponent(*row.type, row.data, i));
    }
    ImGuiColorEditFlags const flags = ImGuiColorEditFlags_Float;
    bool const changed = row.count == 3 ? ImGui::ColorEdit3(label_.c_str(), components.data(), flags) : ImGui::ColorEdit4(label_.c_str(), components.data(), flags);
    if (!changed) {
      return;
    }
    Value::Array parts;
    parts.reserve(row.count);
    for (std::size_t i = 0; i < row.count; ++i) {
      if (!std::isfinite(components[i])) {
        return;
      }
      parts.push_back(Value::real(static_cast<double>(components[i])));
    }
    set(row, Value::array(std::move(parts)), true);
  }

  void choice(Row const &row) {
    std::string_view const current = edit::enumName(*row.type, row.data);
    std::string unknown;
    if (current.empty()) {
      unknown = std::format("?{}", row.type->isSigned ? edit::readInteger(*row.type, row.data) : static_cast<std::int64_t>(edit::readUnsigned(*row.type, row.data)));
    }
    std::string const preview = current.empty() ? unknown : std::string(current);
    bool const opened = ImGui::BeginCombo(label_.c_str(), preview.c_str());
    report(row, "");
    if (!opened) {
      return;
    }
    for (EnumValue const &value : row.type->enumeration().values) {
      std::string const name(value.name);
      bool const selected = value.name == current;
      bool const picked = ImGui::Selectable(name.c_str(), selected);
      report(row, name.c_str());
      if (picked && !selected) {
        set(row, Value::string(name), false);
      }
      if (selected) {
        ImGui::SetItemDefaultFocus();
      }
    }
    ImGui::EndCombo();
  }

  /** A text box that commits when it is left after an edit (the value in the document stays the old one while it is typed in). */
  void text(Row const &row, bool asset) {
    ImGuiID const id = ImGui::GetID(label_.c_str());
    auto found = owner_.texts_.find(id);
    std::string local = found != owner_.texts_.end() ? found->second : *static_cast<std::string const *>(row.data);
    if (inputText(label_.c_str(), local)) {
      owner_.texts_[id] = local;
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      auto const typed = owner_.texts_.find(id);
      if (typed != owner_.texts_.end()) {
        set(row, asset && typed->second.empty() ? Value() : Value::string(typed->second), false);
        owner_.texts_.erase(typed);
      }
    } else if (ImGui::IsItemDeactivated()) {
      owner_.texts_.erase(id);
    }
    unknownAsset_ = asset && !local.empty() && owner_.options_.assetKnown && !owner_.options_.assetKnown(local);
  }

  Inspector &owner_;
  edit::Localizer const *localizer_ = nullptr;
  std::size_t rowsPerPage_ = edit::defaultWindowRows;
  std::vector<Parent> parents_;
  /** The asset row that was just drawn is one the database does not know: the leaf says so after its own item has been told of and hovered. */
  bool unknownAsset_ = false;
  std::string label_;
  std::string format_;
};

Inspector::Inspector(InspectorOptions options) : options_(std::move(options)) {}

Inspector::~Inspector() = default;

void Inspector::reset() {
  pages_.clear();
  texts_.clear();
  newKeys_.clear();
}

void Inspector::settle(edit::Document &document) {
  if (document.inGesture() && !ImGui::IsAnyItemActive()) {
    document.endGesture();
  }
}

DrawResult Inspector::draw(edit::Document &document) {
  Drawer drawer(*this);
  edit::walk(document.type(), document.object(), drawer);

  DrawResult result;
  result.rows = drawer.rows;
  for (Command &command : drawer.commands) {
    ++result.edits;
    switch (command.kind) {
    case Command::Kind::Set:
      document.set(command.path, command.value, labelOf(command.path));
      break;
    case Command::Kind::SetGesture:
      if (!document.inGesture()) {
        document.beginGesture(labelOf(command.path));
      }
      document.set(command.path, command.value);
      break;
    case Command::Kind::SequenceAdd: {
      auto current = getValue(document.type(), document.object(), command.path);
      if (current && current->isArray()) {
        current->asArray()->push_back(std::move(command.value));
        document.set(command.path, *current, "add to " + labelOf(command.path));
      }
      break;
    }
    case Command::Kind::SequenceRemove:
    case Command::Kind::SequenceMove: {
      auto current = getValue(document.type(), document.object(), command.path);
      if (!current || !current->isArray()) {
        break;
      }
      Value::Array &elements = *current->asArray();
      if (command.index >= elements.size()) {
        break;
      }
      Path element = command.path;
      element.push_back(PathStep::at(command.index));
      if (command.kind == Command::Kind::SequenceRemove) {
        elements.erase(elements.begin() + static_cast<std::ptrdiff_t>(command.index));
        document.set(command.path, *current, "remove " + labelOf(element));
      } else if (command.target < elements.size()) {
        std::swap(elements[command.index], elements[command.target]);
        document.set(command.path, *current, "move " + labelOf(element));
      }
      break;
    }
    case Command::Kind::MapAdd:
    case Command::Kind::MapRemove: {
      auto current = getValue(document.type(), document.object(), command.path);
      if (!current || !current->isObject()) {
        break;
      }
      Value::Object const &members = *current->asObject();
      Path entry = command.path;
      entry.push_back(PathStep::name(command.key));
      if (command.kind == Command::Kind::MapAdd) {
        if (members.find(command.key) != nullptr) {
          break;
        }
        Value::Object grown = members;
        grown.add(command.key, std::move(command.value));
        document.set(command.path, Value::object(std::move(grown)), "add " + labelOf(entry));
      } else {
        Value::Object kept;
        kept.reserve(members.size());
        for (std::size_t i = 0; i < members.size(); ++i) {
          if (members.key(i) != command.key) {
            kept.add(members.key(i), members.value(i));
          }
        }
        document.set(command.path, Value::object(std::move(kept)), "remove " + labelOf(entry));
      }
      break;
    }
    }
  }
  settle(document);
  return result;
}

} // namespace editor
