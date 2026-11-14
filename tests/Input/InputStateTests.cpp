#include "Pikzel/Input/InputState.h"

#include <catch2/catch_test_macros.hpp>

#include <cstddef>

namespace pk = Pikzel;

namespace {

pk::InputFrame WithKeyDown(const pk::Key key) {
   pk::InputFrame frame;
   frame.keysDown[static_cast<size_t>(key)] = true;
   return frame;
}

}


TEST_CASE("A key is pressed on the frame it goes down, and released on the frame it comes up", "[input]") {
   pk::InputState input;

   input.Update(WithKeyDown(pk::Key::Space));
   CHECK(input.IsKeyDown(pk::Key::Space));
   CHECK(input.IsKeyPressed(pk::Key::Space));
   CHECK_FALSE(input.IsKeyReleased(pk::Key::Space));

   input.Update(WithKeyDown(pk::Key::Space));
   CHECK(input.IsKeyDown(pk::Key::Space));
   CHECK_FALSE(input.IsKeyPressed(pk::Key::Space));

   input.Update({});
   CHECK_FALSE(input.IsKeyDown(pk::Key::Space));
   CHECK(input.IsKeyReleased(pk::Key::Space));

   input.Update({});
   CHECK_FALSE(input.IsKeyReleased(pk::Key::Space));
   CHECK_FALSE(input.IsKeyDown(pk::Key::W));
}


TEST_CASE("A key tapped between two frames is pressed and released, but not down", "[input]") {
   pk::InputState input;
   pk::InputFrame frame;
   frame.keysPressed[static_cast<size_t>(pk::Key::E)] = true;
   input.Update(frame);

   CHECK(input.IsKeyPressed(pk::Key::E));
   CHECK(input.IsKeyReleased(pk::Key::E));
   CHECK_FALSE(input.IsKeyDown(pk::Key::E));

   input.Update({});
   CHECK_FALSE(input.IsKeyPressed(pk::Key::E));
   CHECK_FALSE(input.IsKeyReleased(pk::Key::E));
}


TEST_CASE("Mouse buttons are tracked like keys", "[input]") {
   pk::InputState input;
   pk::InputFrame frame;
   frame.mouseButtonsDown[static_cast<size_t>(pk::MouseButton::Right)] = true;
   input.Update(frame);
   CHECK(input.IsMouseButtonPressed(pk::MouseButton::Right));
   CHECK(input.IsMouseButtonDown(pk::MouseButton::Right));

   input.Update({});
   CHECK(input.IsMouseButtonReleased(pk::MouseButton::Right));
}


TEST_CASE("The cursor delta is zero until there are two frames to compare", "[input]") {
   pk::InputState input;
   pk::InputFrame frame;
   frame.cursorPosition = {100.0, 50.0};
   input.Update(frame);
   CHECK(input.GetCursorDelta().x == 0.0);
   CHECK(input.GetCursorDelta().y == 0.0);

   frame.cursorPosition = {110.0, 45.0};
   input.Update(frame);
   CHECK(input.GetCursorDelta().x == 10.0);
   CHECK(input.GetCursorDelta().y == -5.0);

   input.Reset();
   frame.cursorPosition = {500.0, 500.0};
   input.Update(frame);
   CHECK(input.GetCursorDelta().x == 0.0);
   CHECK(input.GetCursorPosition().x == 500.0);
}


TEST_CASE("Reset releases everything without reporting releases", "[input]") {
   pk::InputState input;
   input.Update(WithKeyDown(pk::Key::A));
   input.Reset();
   CHECK_FALSE(input.IsKeyDown(pk::Key::A));
   CHECK_FALSE(input.IsKeyReleased(pk::Key::A));
}


TEST_CASE("Gamepad buttons are pressed and released by comparing frames", "[input]") {
   pk::InputState input;
   pk::InputFrame frame;
   frame.gamepads[1].isConnected = true;
   frame.gamepads[1].buttons[static_cast<size_t>(pk::GamepadButton::South)] = true;
   frame.gamepads[1].axes[static_cast<size_t>(pk::GamepadAxis::LeftX)] = -0.75f;
   input.Update(frame);

   CHECK(input.IsGamepadConnected(1));
   CHECK_FALSE(input.IsGamepadConnected(0));
   CHECK(input.IsGamepadButtonPressed(1, pk::GamepadButton::South));
   CHECK_FALSE(input.IsGamepadButtonPressed(0, pk::GamepadButton::South));
   CHECK(input.GetGamepadAxis(1, pk::GamepadAxis::LeftX) == -0.75f);

   input.Update(frame);
   CHECK(input.IsGamepadButtonDown(1, pk::GamepadButton::South));
   CHECK_FALSE(input.IsGamepadButtonPressed(1, pk::GamepadButton::South));

   input.Update({});
   CHECK(input.IsGamepadButtonReleased(1, pk::GamepadButton::South));
   CHECK_FALSE(input.IsGamepadConnected(1));
}
