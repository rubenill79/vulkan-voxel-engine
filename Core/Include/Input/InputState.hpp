#pragma once

#include <bitset>
#include <span>
#include <vector>

#include <glm/vec2.hpp>

#include "Events/EventBus.hpp"
#include "Events/Subscription.hpp"
#include "Input/Events.hpp"
#include "Input/Key.hpp"

namespace input {

/**
 * @brief What the keyboard and the mouse are doing, as the events of the window left it (ADR 012, section A). Pure: it reads no window, so a
 * test builds one and feeds it events, and so does a scripted run.
 *
 * **A frame** is what happens between two `beginFrame()` calls. The viewer calls `beginFrame()` and then `EventBus::dispatch()`, so the
 * events the window published since the last frame are applied to a state whose edges are clear; then the game asks.
 * - `down(key)` is the level: the key is held now.
 * - `pressed(key)` and `released(key)` are the **edges** of the frame. A press and a release inside one frame show **both**, and `down` is
 *   false: polling the key's state at the frame would have lost the tap altogether. A key released and pressed again in a frame shows both
 *   and is down.
 * - Auto-repeat is not an edge. A press of a key that is already down, and a release of one that is not, are ignored (a release that comes
 *   after focus was lost, say), so the edges are always real.
 * - When the window loses the focus every key and button is let go of, each with its release edge, so that nothing stays stuck and an action
 *   in progress ends.
 * - The cursor's movement over a frame is the sum of the moves. The first move after the window gains focus, or after the cursor is captured
 *   or given back, has no movement of its own: the cursor jumped, the hand did not.
 *
 * **The UI's say.** `setUiCapture` is how the debug UI says that it is using the keyboard or the mouse this frame (text being typed, the
 * pointer over a panel). Raw queries ignore it; `blocksKeyboard()` and `blocksMouse()` are what the game's action queries ask, and they are
 * false while the cursor is captured, since a captured cursor belongs to the game.
 *
 * One thread (the frame's). Not copyable or movable: the subscriptions of `connect` hold its address.
 */
class InputState {
public:
  InputState() = default;
  InputState(InputState const &) = delete;
  InputState &operator=(InputState const &) = delete;

  /** @brief Listen for the input events on a bus, until this object or the bus goes. Once only. */
  void connect(events::EventBus &bus);

  /** @brief Open a frame: clear the edges, the cursor's movement, the wheel and the typed text; remember where the modifiers stood. */
  void beginFrame();

  void apply(KeyEvent const &event);
  void apply(MouseButtonEvent const &event);
  void apply(CursorMoved const &event);
  void apply(Scrolled const &event);
  void apply(TextInput const &event);
  void apply(FocusChanged const &event);
  void apply(CursorCaptureChanged const &event);

  bool down(Key key) const noexcept { return key < Key::Count && down_.test(index(key)); }
  bool pressed(Key key) const noexcept { return key < Key::Count && pressed_.test(index(key)); }
  bool released(Key key) const noexcept { return key < Key::Count && released_.test(index(key)); }

  bool down(MouseButton button) const noexcept { return button < MouseButton::Count && mouseDown_.test(index(button)); }
  bool pressed(MouseButton button) const noexcept { return button < MouseButton::Count && mousePressed_.test(index(button)); }
  bool released(MouseButton button) const noexcept { return button < MouseButton::Count && mouseReleased_.test(index(button)); }

  /** @brief The modifiers held now, worked out from the modifier keys that are down. */
  Modifiers modifiers() const noexcept { return modifiers_; }
  /** @brief The modifiers held when the frame began: what a release is judged by, since the modifier may have gone before the key did. */
  Modifiers modifiersAtFrameStart() const noexcept { return modifiersAtFrameStart_; }

  /** @brief The last place the cursor was seen, and whether it has been seen at all (a scripted run never moves it). */
  glm::dvec2 cursor() const noexcept { return cursor_; }
  bool hasCursor() const noexcept { return hasCursor_; }
  /** @brief How far the cursor moved this frame. */
  glm::dvec2 cursorDelta() const noexcept { return cursorDelta_; }
  /** @brief How far the wheel turned this frame. */
  glm::dvec2 scroll() const noexcept { return scroll_; }
  /** @brief The characters typed this frame, in order. */
  std::span<char32_t const> text() const noexcept { return text_; }

  bool focused() const noexcept { return focused_; }
  bool cursorCaptured() const noexcept { return cursorCaptured_; }

  /** @brief The debug UI's request for the keyboard and for the mouse; call it each frame, after the UI has seen the frame's events. */
  void setUiCapture(bool wantsKeyboard, bool wantsMouse) noexcept {
    uiWantsKeyboard_ = wantsKeyboard;
    uiWantsMouse_ = wantsMouse;
  }
  bool uiWantsKeyboard() const noexcept { return uiWantsKeyboard_; }
  bool uiWantsMouse() const noexcept { return uiWantsMouse_; }
  /** @brief Whether the game must leave the keyboard alone this frame: the UI wants it and the cursor is not captured. */
  bool blocksKeyboard() const noexcept { return uiWantsKeyboard_ && !cursorCaptured_; }
  /** @brief The same for the mouse buttons, the cursor and the wheel. */
  bool blocksMouse() const noexcept { return uiWantsMouse_ && !cursorCaptured_; }

private:
  static constexpr std::size_t index(Key key) noexcept { return static_cast<std::size_t>(key); }
  static constexpr std::size_t index(MouseButton button) noexcept { return static_cast<std::size_t>(button); }

  void releaseEverything();
  void recomputeModifiers() noexcept;

  std::bitset<keyCount> down_;
  std::bitset<keyCount> pressed_;
  std::bitset<keyCount> released_;
  std::bitset<mouseButtonCount> mouseDown_;
  std::bitset<mouseButtonCount> mousePressed_;
  std::bitset<mouseButtonCount> mouseReleased_;
  Modifiers modifiers_ = Modifiers::None;
  Modifiers modifiersAtFrameStart_ = Modifiers::None;

  glm::dvec2 cursor_{0.0};
  glm::dvec2 cursorDelta_{0.0};
  glm::dvec2 scroll_{0.0};
  bool hasCursor_ = false;
  /** False after something that moves the cursor without the hand: the next move only says where it is. */
  bool cursorKnown_ = false;
  std::vector<char32_t> text_;

  bool focused_ = true;
  bool cursorCaptured_ = false;
  bool uiWantsKeyboard_ = false;
  bool uiWantsMouse_ = false;

  std::vector<events::Subscription> subscriptions_;
};

} // namespace input
