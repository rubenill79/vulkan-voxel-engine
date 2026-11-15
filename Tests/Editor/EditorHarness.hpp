#pragma once

// What the editor's tests share: a headless ImGui context that is fed the mouse and the keyboard one event at a time, a window that holds an
// inspector and remembers where it drew each item (the inspector's `onItem`), and the document type the tests edit.

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include <imgui.h>

#include <glm/glm.hpp>

#include "Assets/AssetRef.hpp"
#include "Edit/Document.hpp"
#include "Edit/Localizer.hpp"
#include "Inspector/Inspector.hpp"
#include "Serialization/GlmTypes.hpp"
#include "Serialization/Type.hpp"
#include "UI/Context.hpp"

namespace editortest {

enum class Shape : std::uint8_t { Cube, Sphere, Cone };
ENGINE_ENUM(Shape, "editortest.Shape", ENGINE_ENUMERATOR(Cube), ENGINE_ENUMERATOR(Sphere), ENGINE_ENUMERATOR(Cone))

struct Item {
  std::string name = "thing";
  std::int32_t count = 1;
};
ENGINE_TYPE(Item, "editortest.Item", 1, ENGINE_FIELD(name), ENGINE_FIELD(count))

/** A document with a field of each kind the inspector draws, and the notes that change how it is drawn. */
struct Panel {
  bool visible = true;
  float scale = 1.0f;
  std::int32_t count = 3;
  std::string title = "panel";
  assets::AssetRef<Item> model;
  Shape shape = Shape::Cube;
  glm::vec3 tint{1.0f, 0.5f, 0.25f};
  glm::vec3 offset{0.0f, 0.0f, 0.0f};
  std::optional<Item> extra;
  std::vector<Item> items;
  std::map<std::string, std::int32_t> tags;
  std::string locked = "fixed";
  std::int32_t secret = 9;
};
ENGINE_TYPE(Panel, "editortest.Panel", 1, ENGINE_FIELD(visible), ENGINE_FIELD(scale).range(0, 10).unit("m").tooltip("panel.scale"),
            ENGINE_FIELD(count).range(0, 100), ENGINE_FIELD(title), ENGINE_FIELD(model), ENGINE_FIELD(shape), ENGINE_FIELD(tint).color(), ENGINE_FIELD(offset),
            ENGINE_FIELD(extra), ENGINE_FIELD(items), ENGINE_FIELD(tags), ENGINE_FIELD(locked).readOnly(), ENGINE_FIELD(secret).hidden())

struct Rect {
  ImVec2 min;
  ImVec2 max;
  ImVec2 center() const { return ImVec2((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f); }
  /**
   * A point inside the box of a text field, `offset` pixels from the item's left edge, halfway down. (The item's rectangle also holds the label
   * that ImGui writes after the box, so its right edge is not in the box: a click there is a click on the label.)
   */
  ImVec2 left(float offset) const { return ImVec2(min.x + offset, (min.y + max.y) * 0.5f); }
};

/** A headless ImGui context and the means to press things in it: events are processed one at a time, in frames of 1/60 s. */
class Screen {
public:
  explicit Screen(input::InputState *input = nullptr) : input_(input != nullptr ? input : &ownInput_) {
    context_ = ui::Context::create({});
    REQUIRE(context_ != nullptr);
    ImGuiIO &io = ImGui::GetIO();
    // No renderer is attached, so the atlas is never uploaded; saying that a renderer handles textures keeps ImGui from building it.
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.ConfigInputTrickleEventQueue = false;
  }
  virtual ~Screen() = default;

  /** One frame: `begin` (what a program does before the UI's frame starts), then whatever `draw` does between its start and its end. */
  void frame() {
    begin();
    items_.clear();
    context_->newFrame(ImVec2(800, 600), 1.0f / 60.0f, input_);
    draw();
    context_->render();
    ++frames_;
  }
  void frames(int count) {
    for (int i = 0; i < count; ++i) {
      frame();
    }
  }

  void moveTo(ImVec2 point) { ImGui::GetIO().AddMousePosEvent(point.x, point.y); }
  void press() { ImGui::GetIO().AddMouseButtonEvent(0, true); }
  void release() { ImGui::GetIO().AddMouseButtonEvent(0, false); }
  void type(std::string const &text) { ImGui::GetIO().AddInputCharactersUTF8(text.c_str()); }
  void key(ImGuiKey key, bool down) { ImGui::GetIO().AddKeyEvent(key, down); }
  void tap(ImGuiKey which) {
    key(which, true);
    frames(2);
    key(which, false);
    frames(2);
  }

  /** Put the pointer over a point and give ImGui two frames to see it. */
  void hover(ImVec2 point) {
    moveTo(point);
    frames(2);
  }
  void click(ImVec2 point) {
    hover(point);
    press();
    frames(2);
    release();
    frames(2);
  }
  /** Hold the button at `from`, move `steps` times by `step` and let go: a drag. */
  void drag(ImVec2 from, ImVec2 step, int steps) {
    hover(from);
    press();
    frames(2);
    for (int i = 1; i <= steps; ++i) {
      moveTo(ImVec2(from.x + step.x * static_cast<float>(i), from.y + step.y * static_cast<float>(i)));
      frames(1);
    }
    release();
    frames(2);
  }

  int frameCount() const noexcept { return frames_; }

  /** Where the item of this name was drawn in the last frame (the test stops if it was not). */
  Rect item(std::string const &what) const {
    auto const found = items_.find(what);
    REQUIRE_MESSAGE(found != items_.end(), "no item " << what);
    return found->second;
  }
  bool has(std::string const &what) const { return items_.contains(what); }
  std::size_t itemCount() const { return items_.size(); }

protected:
  virtual void begin() {}
  virtual void draw() = 0;
  /** The function to give an inspector or a workspace as `onItem`: it fills the table `item` reads. */
  std::function<void(std::string const &, ImVec2, ImVec2)> recorder() {
    return [this](std::string const &what, ImVec2 min, ImVec2 max) { items_[what] = Rect{min, max}; };
  }

  std::map<std::string, Rect> items_;

  input::InputState ownInput_;
  input::InputState *input_;
  std::unique_ptr<ui::Context> context_;
  int frames_ = 0;
};

/** A window with an inspector in it, and a memory of where every item was drawn in the last frame. */
class InspectorScreen final : public Screen {
public:
  explicit InspectorScreen(edit::Document &document, editor::InspectorOptions options = {}, input::InputState *input = nullptr)
      : Screen(input), document_(document), inspector_(withItems(std::move(options))) {}

  editor::Inspector &inspector() { return inspector_; }
  editor::DrawResult const &last() const { return last_; }

private:
  void draw() override {
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2(600, 560));
    ImGui::Begin("inspector", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings);
    last_ = inspector_.draw(document_);
    ImGui::End();
  }

  editor::InspectorOptions withItems(editor::InspectorOptions options) {
    options.onItem = recorder();
    return options;
  }

  edit::Document &document_;
  editor::Inspector inspector_;
  editor::DrawResult last_;
};

inline std::unique_ptr<edit::Document> makePanel(Panel panel = {}) {
  return edit::Document::make<Panel>("panel.json", std::move(panel), "ui/panel.json", 1);
}

/** A localizer that remembers which keys it was asked for. */
class RecordingLocalizer final : public edit::Localizer {
public:
  std::string text(std::string_view key) const override {
    asked.emplace_back(key);
    return "text of " + std::string(key);
  }
  mutable std::vector<std::string> asked;
};

} // namespace editortest
