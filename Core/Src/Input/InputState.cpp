#include "Input/InputState.hpp"

#include "Assert/Assert.hpp"

namespace input {

void InputState::connect(events::EventBus &bus) {
  ENGINE_CHECK(subscriptions_.empty(), "an InputState is connected to one bus, once");
  if (!subscriptions_.empty()) {
    return;
  }
  subscriptions_.push_back(bus.subscribe<KeyEvent>([this](KeyEvent const &event) { apply(event); }));
  subscriptions_.push_back(bus.subscribe<MouseButtonEvent>([this](MouseButtonEvent const &event) { apply(event); }));
  subscriptions_.push_back(bus.subscribe<CursorMoved>([this](CursorMoved const &event) { apply(event); }));
  subscriptions_.push_back(bus.subscribe<Scrolled>([this](Scrolled const &event) { apply(event); }));
  subscriptions_.push_back(bus.subscribe<TextInput>([this](TextInput const &event) { apply(event); }));
  subscriptions_.push_back(bus.subscribe<FocusChanged>([this](FocusChanged const &event) { apply(event); }));
  subscriptions_.push_back(bus.subscribe<CursorCaptureChanged>([this](CursorCaptureChanged const &event) { apply(event); }));
}

void InputState::beginFrame() {
  pressed_.reset();
  released_.reset();
  mousePressed_.reset();
  mouseReleased_.reset();
  cursorDelta_ = glm::dvec2(0.0);
  scroll_ = glm::dvec2(0.0);
  text_.clear();
  modifiersAtFrameStart_ = modifiers_;
}

void InputState::recomputeModifiers() noexcept {
  Modifiers held = Modifiers::None;
  for (Key const key : {Key::LeftShift, Key::RightShift, Key::LeftControl, Key::RightControl, Key::LeftAlt, Key::RightAlt,
                        Key::LeftSuper, Key::RightSuper}) {
    if (down_.test(index(key))) {
      held |= modifierOf(key);
    }
  }
  modifiers_ = held;
}

void InputState::apply(KeyEvent const &event) {
  if (event.key == Key::None || event.key >= Key::Count) {
    return;
  }
  std::size_t const i = index(event.key);
  switch (event.action) {
  case ButtonAction::Press:
    if (!down_.test(i)) {
      down_.set(i);
      pressed_.set(i);
      recomputeModifiers();
    }
    break;
  case ButtonAction::Release:
    if (down_.test(i)) {
      down_.reset(i);
      released_.set(i);
      recomputeModifiers();
    }
    break;
  case ButtonAction::Repeat:
    break;
  }
}

void InputState::apply(MouseButtonEvent const &event) {
  if (event.button >= MouseButton::Count) {
    return;
  }
  std::size_t const i = index(event.button);
  switch (event.action) {
  case ButtonAction::Press:
    if (!mouseDown_.test(i)) {
      mouseDown_.set(i);
      mousePressed_.set(i);
    }
    break;
  case ButtonAction::Release:
    if (mouseDown_.test(i)) {
      mouseDown_.reset(i);
      mouseReleased_.set(i);
    }
    break;
  case ButtonAction::Repeat:
    break;
  }
}

void InputState::apply(CursorMoved const &event) {
  if (cursorKnown_) {
    cursorDelta_ += event.position - cursor_;
  }
  cursor_ = event.position;
  hasCursor_ = true;
  cursorKnown_ = true;
}

void InputState::apply(Scrolled const &event) { scroll_ += event.offset; }

void InputState::apply(TextInput const &event) { text_.push_back(event.codepoint); }

void InputState::releaseEverything() {
  released_ |= down_;
  mouseReleased_ |= mouseDown_;
  down_.reset();
  mouseDown_.reset();
  // A key that was pressed and then let go of in the same frame stays both, as for any other tap.
  recomputeModifiers();
}

void InputState::apply(FocusChanged const &event) {
  if (event.focused == focused_) {
    return;
  }
  focused_ = event.focused;
  if (!focused_) {
    releaseEverything();
  }
  // The cursor moved while another window had it: the next move says where it is, and is not a movement of the hand.
  cursorKnown_ = false;
}

void InputState::apply(CursorCaptureChanged const &event) {
  if (event.captured == cursorCaptured_) {
    return;
  }
  cursorCaptured_ = event.captured;
  // Capturing re-centres the cursor and giving it back puts it where it was: either way the next position is a jump.
  cursorKnown_ = false;
}

} // namespace input
