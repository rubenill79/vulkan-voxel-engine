#include <memory>

#include <doctest/doctest.h>

#include "Assert/Assert.hpp"
#include "Events/EventBus.hpp"
#include "Input/InputState.hpp"

namespace {

using input::ButtonAction;
using input::CursorCaptureChanged;
using input::CursorMoved;
using input::FocusChanged;
using input::InputState;
using input::Key;
using input::KeyEvent;
using input::Modifiers;
using input::MouseButton;
using input::MouseButtonEvent;
using input::Scrolled;
using input::TextInput;

void press(InputState &state, Key key) { state.apply(KeyEvent{key, ButtonAction::Press, Modifiers::None}); }
void release(InputState &state, Key key) { state.apply(KeyEvent{key, ButtonAction::Release, Modifiers::None}); }
void repeat(InputState &state, Key key) { state.apply(KeyEvent{key, ButtonAction::Repeat, Modifiers::None}); }
void press(InputState &state, MouseButton button) {
  state.apply(MouseButtonEvent{button, ButtonAction::Press, Modifiers::None});
}
void release(InputState &state, MouseButton button) {
  state.apply(MouseButtonEvent{button, ButtonAction::Release, Modifiers::None});
}
void moveTo(InputState &state, double x, double y) { state.apply(CursorMoved{{x, y}}); }

int failures = 0;
void countFailure(assertion::Failure const &) { ++failures; }

} // namespace

TEST_CASE("input state: a key's level and its edges") {
  InputState state;
  CHECK_FALSE(state.down(Key::W));
  CHECK_FALSE(state.pressed(Key::W));
  CHECK_FALSE(state.released(Key::W));

  state.beginFrame();
  press(state, Key::W);
  CHECK(state.down(Key::W));
  CHECK(state.pressed(Key::W));
  CHECK_FALSE(state.released(Key::W));
  CHECK_FALSE(state.down(Key::S));

  state.beginFrame();
  CHECK(state.down(Key::W));
  CHECK_FALSE(state.pressed(Key::W));

  state.beginFrame();
  release(state, Key::W);
  CHECK_FALSE(state.down(Key::W));
  CHECK(state.released(Key::W));
  CHECK_FALSE(state.pressed(Key::W));

  state.beginFrame();
  CHECK_FALSE(state.released(Key::W));
}

TEST_CASE("input state: a tap inside one frame shows both edges, which polling would have lost") {
  InputState state;
  state.beginFrame();
  press(state, Key::Space);
  release(state, Key::Space);
  CHECK(state.pressed(Key::Space));
  CHECK(state.released(Key::Space));
  CHECK_FALSE(state.down(Key::Space));

  state.beginFrame();
  CHECK_FALSE(state.pressed(Key::Space));
  CHECK_FALSE(state.released(Key::Space));
}

TEST_CASE("input state: a key let go of and pressed again in a frame shows both edges and is down") {
  InputState state;
  state.beginFrame();
  press(state, Key::E);
  state.beginFrame();
  release(state, Key::E);
  press(state, Key::E);
  CHECK(state.released(Key::E));
  CHECK(state.pressed(Key::E));
  CHECK(state.down(Key::E));
}

TEST_CASE("input state: repeats, a press of a key already down and a release of one that is up are not edges") {
  InputState state;
  state.beginFrame();
  release(state, Key::Q);
  CHECK_FALSE(state.released(Key::Q));
  CHECK_FALSE(state.down(Key::Q));

  press(state, Key::Q);
  state.beginFrame();
  repeat(state, Key::Q);
  press(state, Key::Q);
  CHECK(state.down(Key::Q));
  CHECK_FALSE(state.pressed(Key::Q));
  CHECK_FALSE(state.released(Key::Q));

  // A repeat of a key that is not down does not put it down.
  state.beginFrame();
  repeat(state, Key::R);
  CHECK_FALSE(state.down(Key::R));
  CHECK_FALSE(state.pressed(Key::R));
}

TEST_CASE("input state: a key that is none, or no key, is ignored and asks nothing") {
  InputState state;
  state.beginFrame();
  press(state, Key::None);
  press(state, Key::Count);
  press(state, static_cast<Key>(9999));
  CHECK_FALSE(state.down(Key::None));
  CHECK_FALSE(state.down(Key::Count));
  CHECK_FALSE(state.pressed(Key::Count));
  CHECK_FALSE(state.released(Key::Count));
  CHECK_FALSE(state.down(static_cast<Key>(9999)));
  CHECK_FALSE(state.pressed(static_cast<Key>(9999)));
  CHECK_FALSE(state.released(static_cast<Key>(9999)));
  press(state, MouseButton::Count);
  CHECK_FALSE(state.down(MouseButton::Count));
  CHECK_FALSE(state.pressed(MouseButton::Count));
  CHECK_FALSE(state.released(MouseButton::Count));
}

TEST_CASE("input state: mouse buttons follow the same rules as keys") {
  InputState state;
  state.beginFrame();
  press(state, MouseButton::Left);
  press(state, MouseButton::Right);
  release(state, MouseButton::Right);
  CHECK(state.down(MouseButton::Left));
  CHECK(state.pressed(MouseButton::Left));
  CHECK_FALSE(state.down(MouseButton::Right));
  CHECK(state.pressed(MouseButton::Right));
  CHECK(state.released(MouseButton::Right));
  CHECK_FALSE(state.down(MouseButton::Middle));

  state.beginFrame();
  state.apply(MouseButtonEvent{MouseButton::Left, ButtonAction::Repeat, Modifiers::None});
  press(state, MouseButton::Left);
  CHECK(state.down(MouseButton::Left));
  CHECK_FALSE(state.pressed(MouseButton::Left));
  release(state, MouseButton::Left);
  release(state, MouseButton::Left);
  CHECK(state.released(MouseButton::Left));
  CHECK_FALSE(state.down(MouseButton::Left));

  // The edges are for one frame, a release as much as a press.
  state.beginFrame();
  CHECK_FALSE(state.released(MouseButton::Left));
  CHECK_FALSE(state.pressed(MouseButton::Left));

  // A repeat of a button that is up does not put it down: a mouse button has no auto-repeat, and a stray one is not a press.
  state.apply(MouseButtonEvent{MouseButton::Middle, ButtonAction::Repeat, Modifiers::None});
  CHECK_FALSE(state.down(MouseButton::Middle));
  CHECK_FALSE(state.pressed(MouseButton::Middle));
}

TEST_CASE("input state: modifiers are worked out from the modifier keys that are down") {
  InputState state;
  state.beginFrame();
  CHECK(state.modifiers() == Modifiers::None);
  press(state, Key::LeftShift);
  CHECK(state.modifiers() == Modifiers::Shift);
  press(state, Key::RightShift);
  press(state, Key::LeftControl);
  CHECK(state.modifiers() == (Modifiers::Shift | Modifiers::Control));
  release(state, Key::LeftShift);
  CHECK(state.modifiers() == (Modifiers::Shift | Modifiers::Control));
  release(state, Key::RightShift);
  CHECK(state.modifiers() == Modifiers::Control);
  press(state, Key::RightAlt);
  press(state, Key::LeftSuper);
  CHECK(state.modifiers() == (Modifiers::Control | Modifiers::Alt | Modifiers::Super));
  // The right-hand keys count as much as the left-hand ones, each on its own.
  InputState right;
  right.beginFrame();
  press(right, Key::RightControl);
  CHECK(right.modifiers() == Modifiers::Control);
  press(right, Key::RightSuper);
  CHECK(right.modifiers() == (Modifiers::Control | Modifiers::Super));
  release(right, Key::RightControl);
  CHECK(right.modifiers() == Modifiers::Super);
  release(right, Key::RightSuper);
  CHECK(right.modifiers() == Modifiers::None);
  // The window's idea of the modifiers on an event is not what the state believes.
  state.apply(KeyEvent{Key::W, ButtonAction::Press, Modifiers::Shift});
  CHECK(state.modifiers() == (Modifiers::Control | Modifiers::Alt | Modifiers::Super));
}

TEST_CASE("input state: the modifiers at the start of the frame are kept for the releases of the frame") {
  InputState state;
  state.beginFrame();
  press(state, Key::LeftControl);
  CHECK(state.modifiersAtFrameStart() == Modifiers::None);
  state.beginFrame();
  CHECK(state.modifiersAtFrameStart() == Modifiers::Control);
  release(state, Key::LeftControl);
  CHECK(state.modifiers() == Modifiers::None);
  CHECK(state.modifiersAtFrameStart() == Modifiers::Control);
  state.beginFrame();
  CHECK(state.modifiersAtFrameStart() == Modifiers::None);
}

TEST_CASE("input state: losing the focus lets go of everything, with the release edges") {
  InputState state;
  state.beginFrame();
  press(state, Key::W);
  press(state, Key::LeftShift);
  press(state, MouseButton::Left);
  state.beginFrame();
  state.apply(FocusChanged{false});
  CHECK_FALSE(state.focused());
  CHECK_FALSE(state.down(Key::W));
  CHECK_FALSE(state.down(Key::LeftShift));
  CHECK_FALSE(state.down(MouseButton::Left));
  CHECK(state.released(Key::W));
  CHECK(state.released(Key::LeftShift));
  CHECK(state.released(MouseButton::Left));
  CHECK(state.modifiers() == Modifiers::None);
  CHECK(state.modifiersAtFrameStart() == Modifiers::Shift);

  // The releases the window sends after that are for keys that are already up.
  state.beginFrame();
  release(state, Key::W);
  CHECK_FALSE(state.released(Key::W));

  // A tap of the same frame stays both.
  state.beginFrame();
  press(state, Key::A);
  release(state, Key::A);
  CHECK(state.pressed(Key::A));
  state.apply(FocusChanged{true});
  CHECK(state.focused());
  CHECK(state.pressed(Key::A));
  CHECK(state.released(Key::A));
}

TEST_CASE("input state: a focus event that changes nothing changes nothing") {
  InputState state;
  state.beginFrame();
  press(state, Key::W);
  state.apply(FocusChanged{true});
  CHECK(state.down(Key::W));
  CHECK_FALSE(state.released(Key::W));
  moveTo(state, 1.0, 1.0);
  state.apply(FocusChanged{true});
  moveTo(state, 4.0, 5.0);
  CHECK(state.cursorDelta() == glm::dvec2(3.0, 4.0));
}

TEST_CASE("input state: the cursor's movement is the sum of the moves, and the first position is not a movement") {
  InputState state;
  CHECK_FALSE(state.hasCursor());
  state.beginFrame();
  moveTo(state, 100.0, 50.0);
  CHECK(state.hasCursor());
  CHECK(state.cursor() == glm::dvec2(100.0, 50.0));
  CHECK(state.cursorDelta() == glm::dvec2(0.0));

  state.beginFrame();
  moveTo(state, 103.0, 48.0);
  moveTo(state, 110.0, 40.0);
  CHECK(state.cursor() == glm::dvec2(110.0, 40.0));
  CHECK(state.cursorDelta() == glm::dvec2(10.0, -10.0));

  state.beginFrame();
  CHECK(state.cursor() == glm::dvec2(110.0, 40.0));
  CHECK(state.cursorDelta() == glm::dvec2(0.0));
}

TEST_CASE("input state: the cursor jumping because of focus or capture is not a movement of the hand") {
  InputState state;
  state.beginFrame();
  moveTo(state, 10.0, 10.0);
  state.apply(FocusChanged{false});
  state.apply(FocusChanged{true});
  moveTo(state, 500.0, 500.0);
  CHECK(state.cursorDelta() == glm::dvec2(0.0));
  moveTo(state, 501.0, 502.0);
  CHECK(state.cursorDelta() == glm::dvec2(1.0, 2.0));

  state.beginFrame();
  state.apply(CursorCaptureChanged{true});
  CHECK(state.cursorCaptured());
  moveTo(state, 0.0, 0.0);
  CHECK(state.cursorDelta() == glm::dvec2(0.0));
  moveTo(state, 5.0, -3.0);
  CHECK(state.cursorDelta() == glm::dvec2(5.0, -3.0));

  state.beginFrame();
  state.apply(CursorCaptureChanged{false});
  CHECK_FALSE(state.cursorCaptured());
  moveTo(state, 300.0, 300.0);
  CHECK(state.cursorDelta() == glm::dvec2(0.0));
}

TEST_CASE("input state: the wheel and the typed text are for one frame") {
  InputState state;
  state.beginFrame();
  state.apply(Scrolled{{0.0, 1.0}});
  state.apply(Scrolled{{0.5, 2.0}});
  state.apply(TextInput{U'h'});
  state.apply(TextInput{U'é'});
  state.apply(TextInput{U'\U0001F600'});
  CHECK(state.scroll() == glm::dvec2(0.5, 3.0));
  REQUIRE(state.text().size() == 3);
  CHECK(state.text()[0] == U'h');
  CHECK(state.text()[1] == U'é');
  CHECK(state.text()[2] == U'\U0001F600');

  state.beginFrame();
  CHECK(state.scroll() == glm::dvec2(0.0));
  CHECK(state.text().empty());
}

TEST_CASE("input state: the UI's say blocks the game, and a captured cursor lifts it") {
  InputState state;
  CHECK_FALSE(state.blocksKeyboard());
  CHECK_FALSE(state.blocksMouse());
  state.setUiCapture(true, false);
  CHECK(state.uiWantsKeyboard());
  CHECK_FALSE(state.uiWantsMouse());
  CHECK(state.blocksKeyboard());
  CHECK_FALSE(state.blocksMouse());
  state.setUiCapture(false, true);
  CHECK_FALSE(state.blocksKeyboard());
  CHECK(state.blocksMouse());
  state.setUiCapture(true, true);
  CHECK(state.blocksKeyboard());
  CHECK(state.blocksMouse());

  state.apply(CursorCaptureChanged{true});
  CHECK(state.uiWantsKeyboard());
  CHECK(state.uiWantsMouse());
  CHECK_FALSE(state.blocksKeyboard());
  CHECK_FALSE(state.blocksMouse());
  state.apply(CursorCaptureChanged{false});
  CHECK(state.blocksKeyboard());

  // The raw queries never look at it.
  state.beginFrame();
  press(state, Key::W);
  CHECK(state.down(Key::W));
}

TEST_CASE("input state: connected to a bus it hears the events at dispatch, in order, and stops when it goes") {
  events::EventBus bus;
  auto state = std::make_unique<InputState>();
  state->connect(bus);

  state->beginFrame();
  bus.publish(KeyEvent{Key::W, ButtonAction::Press, Modifiers::None});
  bus.publish(CursorMoved{{2.0, 3.0}});
  bus.publish(Scrolled{{0.0, 1.0}});
  bus.publish(TextInput{U'x'});
  bus.publish(MouseButtonEvent{MouseButton::Left, ButtonAction::Press, Modifiers::None});
  bus.publish(KeyEvent{Key::W, ButtonAction::Release, Modifiers::None});
  CHECK_FALSE(state->pressed(Key::W));
  bus.dispatch();
  CHECK(state->pressed(Key::W));
  CHECK(state->released(Key::W));
  CHECK_FALSE(state->down(Key::W));
  CHECK(state->cursor() == glm::dvec2(2.0, 3.0));
  CHECK(state->scroll() == glm::dvec2(0.0, 1.0));
  REQUIRE(state->text().size() == 1);
  CHECK(state->down(MouseButton::Left));

  bus.publish(FocusChanged{false});
  bus.publish(CursorCaptureChanged{true});
  bus.dispatch();
  CHECK_FALSE(state->focused());
  CHECK(state->cursorCaptured());
  CHECK_FALSE(state->down(MouseButton::Left));

  state.reset();
  bus.publish(KeyEvent{Key::W, ButtonAction::Press, Modifiers::None});
  bus.dispatch();
}

TEST_CASE("input state: connecting twice is a mistake") {
  events::EventBus bus;
  InputState state;
  state.connect(bus);
  failures = 0;
  {
    assertion::ScopedHandler handler{&countFailure};
    state.connect(bus);
  }
  CHECK(failures == 1);
  // The refused connection added nothing: a wheel turn is counted once, not twice.
  state.beginFrame();
  bus.publish(Scrolled{{0.0, 1.0}});
  bus.dispatch();
  CHECK(state.scroll() == glm::dvec2(0.0, 1.0));
}

TEST_CASE("input state: a capture event that changes nothing does not make the next position a jump") {
  InputState state;
  state.beginFrame();
  moveTo(state, 10.0, 10.0);
  moveTo(state, 12.0, 13.0);
  CHECK(state.cursorDelta() == glm::dvec2(2.0, 3.0));
  // Already not captured: giving the cursor back again moves nothing, so the hand's next move is still the hand's.
  state.apply(CursorCaptureChanged{false});
  moveTo(state, 13.0, 15.0);
  CHECK(state.cursorDelta() == glm::dvec2(3.0, 5.0));

  state.apply(CursorCaptureChanged{true});
  moveTo(state, 100.0, 100.0);
  moveTo(state, 101.0, 100.0);
  CHECK(state.cursorDelta() == glm::dvec2(4.0, 5.0));
  // Captured twice is captured once.
  state.apply(CursorCaptureChanged{true});
  moveTo(state, 103.0, 100.0);
  CHECK(state.cursorDelta() == glm::dvec2(6.0, 5.0));
}
