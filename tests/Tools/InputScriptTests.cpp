#include "PikzelRun/InputScript.h"
#include "Pikzel/Input/InputState.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_exception.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstddef>
#include <stdexcept>
#include <string>

namespace pk = Pikzel;

using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::MessageMatches;


TEST_CASE("An input script holds controls for the frames it gives", "[tools][input]") {
   pk::InputScript script;
   script.AddLines("# Frames  Control\n\n1-3 key W  # forward\r\n2 mouseButton Left\n1 gamepadButton South\n0-2 gamepadAxis LeftY -0.5");
   script.AddKeyHold("Space:0-1");
   pk::InputState input;

   input.Update(script.NextFrame());
   CHECK(input.IsKeyPressed(pk::Key::Space));
   CHECK_FALSE(input.IsKeyDown(pk::Key::W));
   CHECK(input.IsGamepadConnected(0));
   CHECK(input.GetGamepadAxis(0, pk::GamepadAxis::LeftY) == -0.5f);
   CHECK_FALSE(input.IsGamepadButtonDown(0, pk::GamepadButton::South));

   input.Update(script.NextFrame());
   CHECK(input.IsKeyReleased(pk::Key::Space));
   CHECK(input.IsKeyPressed(pk::Key::W));
   CHECK(input.IsGamepadButtonDown(0, pk::GamepadButton::South));

   input.Update(script.NextFrame());
   CHECK(input.IsKeyDown(pk::Key::W));
   CHECK_FALSE(input.IsKeyPressed(pk::Key::W));
   CHECK(input.IsMouseButtonPressed(pk::MouseButton::Left));
   CHECK(input.GetGamepadAxis(0, pk::GamepadAxis::LeftY) == 0.0f);

   input.Update(script.NextFrame());
   CHECK(input.IsKeyReleased(pk::Key::W));
   CHECK(input.IsMouseButtonReleased(pk::MouseButton::Left));
}


TEST_CASE("A key let go of and pressed again with no frame between is pressed twice", "[tools][input]") {
   pk::InputScript script;
   script.AddLines("0 key Space\n1 key Space");
   pk::InputState input;
   input.Update(script.NextFrame());
   input.Update(script.NextFrame());
   CHECK(input.IsKeyPressed(pk::Key::Space));
}


TEST_CASE("An input script moves the mouse", "[tools][input]") {
   pk::InputScript script;
   script.AddLines("0 cursor 100 50\n1-3 mouseAxis MoveX 4\n1 mouseAxis MoveY 3\n2 mouseAxis ScrollY -1");
   CHECK(script.HasCursor());
   pk::InputState input;

   input.Update(script.NextFrame());
   CHECK(input.GetCursorPosition().x == 100.0);
   CHECK(input.GetCursorPosition().y == 50.0);

   input.Update(script.NextFrame());
   CHECK(input.GetCursorDelta().x == 4.0);
   // The cursor's Y is down, and the axis's up.
   CHECK(input.GetCursorDelta().y == -3.0);

   input.Update(script.NextFrame());
   CHECK(input.GetCursorPosition().x == 108.0);
   CHECK(input.GetVerticalScroll() == -1.0);

   // It stays where it was left.
   input.Update(script.NextFrame());
   CHECK(input.GetCursorDelta().x == 0.0);
   CHECK(input.GetVerticalScroll() == 0.0);
}


TEST_CASE("A line of an input script that cannot be read is an error that says which", "[tools][input]") {
   pk::InputScript script;
   const auto check = [&](const std::string& line, const std::string& message) {
      CAPTURE(line);
      CHECK_THROWS_MATCHES(script.AddLines("0 key W\n" + line), std::runtime_error, MessageMatches(ContainsSubstring("line 2") && ContainsSubstring(message)));
   };
   check("10 key Spcae", "'Spcae' is not the name of a key");
   check("10 button A", "'button' is not a kind of control");
   check("10-10 key A", "holds no frames");
   check("-5 key A", "not a valid frame");
   check("ten key A", "not a valid frame");
   check("10 mouseAxis MoveX", "not a valid amount");
   check("10 gamepadAxis LeftX 2", "outside an axis's range");
   check("10 key A B", "unexpected 'B'");
   check("10", "not a kind of control");
   CHECK_THROWS_AS(script.AddKeyHold("W"), std::runtime_error);
}
