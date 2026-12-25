#include "Pikzel/Asset/ProjectSettings.h"
#include "Pikzel/Input/InputMap.h"
#include "Pikzel/Input/InputState.h"
#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <cstddef>
#include <fstream>
#include <initializer_list>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace pk = Pikzel;
using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_DeltaTime = 1.0f / 60.0f;


pk::InputFrame
Frame(const std::initializer_list<pk::Key> keysDown) {
   pk::InputFrame frame;
   for (const pk::Key key : keysDown) {
      frame.keysDown[static_cast<size_t>(key)] = true;
   }
   return frame;
}


// A frame in which each of keysPressed went down, as the window reports it, and those also in
// keysDown are still down at its end.
pk::InputFrame
PressFrame(const std::initializer_list<pk::Key> keysPressed, const std::initializer_list<pk::Key> keysDown = {}) {
   pk::InputFrame frame = Frame(keysDown);
   for (const pk::Key key : keysPressed) {
      frame.keysPressed[static_cast<size_t>(key)] = true;
   }
   return frame;
}


pk::InputFrame
StickFrame(const float x, const float y) {
   pk::InputFrame frame;
   frame.gamepads[0].isConnected = true;
   frame.gamepads[0].axes[static_cast<size_t>(pk::GamepadAxis::LeftX)] = x;
   frame.gamepads[0].axes[static_cast<size_t>(pk::GamepadAxis::LeftY)] = y;
   return frame;
}


// A typical set of actions: WASD and the left stick to move, Space and the south button to jump.
std::vector<pk::InputAction>
GetActions() {
   using enum pk::InputAxisComponent;
   return {
      {
         .name = "Move",
         .type = pk::InputActionType::Axis2D,
         .deadZone = 0.2f,
         .bindings = {
            {.source = pk::Key::W, .component = Y},
            {.source = pk::Key::S, .scale = -1.0f, .component = Y},
            {.source = pk::Key::D, .component = X},
            {.source = pk::Key::A, .scale = -1.0f, .component = X},
            {.source = pk::GamepadAxis::LeftX, .component = X},
            {.source = pk::GamepadAxis::LeftY, .component = Y},
         },
      },
      {
         .name = "Jump",
         .type = pk::InputActionType::Button,
         .bindings = {{.source = pk::Key::Space}, {.source = pk::GamepadButton::South}, {.source = pk::MouseButton::Right}},
      },
      {
         .name = "Look",
         .type = pk::InputActionType::Delta2D,
         .deadZone = 0.2f,
         .bindings = {
            {.source = pk::MouseAxis::MoveX, .scale = 0.01f, .component = X},
            {.source = pk::MouseAxis::MoveY, .scale = 0.01f, .component = Y},
            {.source = pk::GamepadAxis::RightX, .scale = 3.0f, .component = X},
            {.source = pk::GamepadAxis::RightY, .scale = 3.0f, .component = Y},
         },
      },
      {
         .name = "Zoom",
         .type = pk::InputActionType::Delta,
         .bindings = {{.source = pk::MouseAxis::ScrollY, .scale = 0.5f}},
      },
      {
         .name = "Throttle",
         .type = pk::InputActionType::Axis,
         .deadZone = 0.1f,
         .bindings = {{.source = pk::GamepadAxis::RightTrigger}, {.source = pk::GamepadAxis::LeftTrigger, .scale = -1.0f}},
      },
   };
}


void
Step(pk::InputState& state, pk::InputMap& map, pk::InputFrame frame) {
   state.Update(std::move(frame));
   map.Update(state, s_DeltaTime);
}

}


TEST_CASE("A button action is pressed, held and released with any of its bindings", "[input]") {
   pk::InputState state;
   pk::InputMap map(GetActions());

   Step(state, map, Frame({pk::Key::Space}));
   CHECK(map.IsPressed("Jump"));
   CHECK(map.IsDown("Jump"));
   CHECK(map.GetAxis("Jump") == 1.0f);

   // Changing from the key to the gamepad button while held is not a new press.
   pk::InputFrame gamepadFrame;
   gamepadFrame.gamepads[0].buttons[static_cast<size_t>(pk::GamepadButton::South)] = true;
   Step(state, map, gamepadFrame);
   CHECK(map.IsDown("Jump"));
   CHECK_FALSE(map.IsPressed("Jump"));

   Step(state, map, {});
   CHECK(map.IsReleased("Jump"));
   CHECK_FALSE(map.IsDown("Jump"));
}


TEST_CASE("Opposite keys on an axis cancel out", "[input]") {
   pk::InputState state;
   pk::InputMap map(GetActions());

   Step(state, map, Frame({pk::Key::W}));
   CHECK(map.GetAxis2D("Move").y == 1.0f);

   Step(state, map, Frame({pk::Key::W, pk::Key::S}));
   CHECK(map.GetAxis2D("Move").y == 0.0f);
   CHECK_FALSE(map.IsDown("Move"));
}


TEST_CASE("Diagonal movement is no faster than straight movement", "[input]") {
   pk::InputState state;
   pk::InputMap map(GetActions());

   Step(state, map, Frame({pk::Key::W, pk::Key::D}));
   const rtm::float2f move = map.GetAxis2D("Move");
   CHECK_THAT(std::sqrt(move.x * move.x + move.y * move.y), WithinAbs(1.0, 1e-6));
   CHECK_THAT(move.x, WithinAbs(move.y, 1e-6));
}


TEST_CASE("A stick inside the dead zone reads as zero, and outside it is rescaled without turning", "[input]") {
   pk::InputState state;
   pk::InputMap map(GetActions());

   Step(state, map, StickFrame(0.1f, 0.1f));
   CHECK(map.GetAxis2D("Move").x == 0.0f);
   CHECK(map.GetAxis2D("Move").y == 0.0f);

   // Length 0.6, halfway between the dead zone (0.2) and 1, so 0.5 after rescaling, in the same
   // direction.
   Step(state, map, StickFrame(0.36f, 0.48f));
   const rtm::float2f move = map.GetAxis2D("Move");
   CHECK_THAT(move.x, WithinAbs(0.3, 1e-5));
   CHECK_THAT(move.y, WithinAbs(0.4, 1e-5));
   CHECK(map.IsDown("Move"));

   // A stick pushed nearly straight up keeps its small sideways component, which a per-axis dead
   // zone would have removed.
   Step(state, map, StickFrame(0.15f, 0.98f));
   CHECK(map.GetAxis2D("Move").x > 0.0f);
}


TEST_CASE("A one-dimensional axis adds its bindings and removes its dead zone", "[input]") {
   pk::InputState state;
   pk::InputMap map(GetActions());

   pk::InputFrame frame;
   frame.gamepads[0].axes[static_cast<size_t>(pk::GamepadAxis::RightTrigger)] = 1.0f;
   frame.gamepads[0].axes[static_cast<size_t>(pk::GamepadAxis::LeftTrigger)] = 0.45f;
   Step(state, map, frame);
   // 1 - 0.45 = 0.55, rescaled from [0.1, 1] to [0, 1].
   CHECK_THAT(map.GetAxis("Throttle"), WithinAbs(0.5, 1e-5));

   frame.gamepads[0].axes[static_cast<size_t>(pk::GamepadAxis::RightTrigger)] = 0.0f;
   frame.gamepads[0].axes[static_cast<size_t>(pk::GamepadAxis::LeftTrigger)] = 1.0f;
   Step(state, map, frame);
   CHECK(map.GetAxis("Throttle") == -1.0f);
}


TEST_CASE("Gamepad bindings read the map's own gamepad", "[input]") {
   pk::InputState state;
   pk::InputFrame frame;
   frame.gamepads[1].buttons[static_cast<size_t>(pk::GamepadButton::South)] = true;
   state.Update(frame);

   pk::InputMap playerOne(GetActions());
   pk::InputMap playerTwo(GetActions());
   playerOne.Update(state, s_DeltaTime, 0);
   playerTwo.Update(state, s_DeltaTime, 1);
   CHECK_FALSE(playerOne.IsDown("Jump"));
   CHECK(playerTwo.IsDown("Jump"));
}


TEST_CASE("An action the map does not have reads as nothing", "[input]") {
   pk::InputState state;
   pk::InputMap map(GetActions());
   Step(state, map, Frame({pk::Key::Space}));
   CHECK_FALSE(map.IsDown("Crouch"));
   CHECK(map.GetAxis("Crouch") == 0.0f);
}


TEST_CASE("Actions must have unique names", "[input]") {
   CHECK_THROWS_AS((pk::InputMap({{.name = "Jump"}, {.name = "Jump"}})), std::invalid_argument);
   CHECK_THROWS_AS((pk::InputMap({{.name = ""}})), std::invalid_argument);
}


TEST_CASE("Input actions are saved in the project settings and read back", "[input][project]") {
   const TemporaryDirectory directory("InputActionsRoundTrip");
   pk::SaveProjectSettings(directory.GetPath(), {.inputActions = GetActions()});
   const pk::ProjectSettings settings = pk::LoadProjectSettings(directory.GetPath());

   const std::vector<pk::InputAction> expected = GetActions();
   REQUIRE(settings.inputActions.size() == expected.size());
   for (size_t i = 0; i < expected.size(); ++i) {
      const pk::InputAction& action = settings.inputActions[i];
      CHECK(action.name == expected[i].name);
      CHECK(action.type == expected[i].type);
      if (action.type != pk::InputActionType::Button) {
         CHECK(action.deadZone == expected[i].deadZone);
      }
      REQUIRE(action.bindings.size() == expected[i].bindings.size());
      for (size_t j = 0; j < action.bindings.size(); ++j) {
         CHECK(action.bindings[j].source == expected[i].bindings[j].source);
         CHECK(action.bindings[j].scale == expected[i].bindings[j].scale);
         if (pk::IsTwoDimensional(action.type)) {
            CHECK(action.bindings[j].component == expected[i].bindings[j].component);
         }
      }
   }
}


TEST_CASE("Mistakes in saved input actions are reported", "[input][project]") {
   const TemporaryDirectory directory("InputActionsInvalid");
   const auto write = [&](const std::string_view actions) {
      std::ofstream(directory.GetPath() / pk::ProjectSettingsFileName, std::ios::binary) << R"({"format": "Pikzel Project", "version": 1, "inputActions": )" << actions << "}";
   };

   write(R"([{"name": "Jump", "type": "Button", "bindings": [{"key": "Spacebar"}]}])");
   CHECK_THROWS(pk::LoadProjectSettings(directory.GetPath()));

   write(R"([{"name": "Jump", "type": "Button", "bindings": [{"key": "Space", "gamepadButton": "South"}]}])");
   CHECK_THROWS(pk::LoadProjectSettings(directory.GetPath()));

   write(R"([{"name": "Move", "type": "Axis2D", "bindings": [{"key": "W"}]}])");
   CHECK_THROWS(pk::LoadProjectSettings(directory.GetPath()));

   write(R"([{"name": "Jump", "type": "Button"}, {"name": "Jump", "type": "Button"}])");
   CHECK_THROWS(pk::LoadProjectSettings(directory.GetPath()));

   write(R"([{"name": "Jump", "type": "Button"}, {"name": "", "type": "Button"}])");
   CHECK_THROWS_WITH(pk::LoadProjectSettings(directory.GetPath()), Catch::Matchers::ContainsSubstring("input action 2 has no name"));

   write(R"([{"name": "Jump", "type": "Button", "bindings": [{"key": "Space"}]}])");
   CHECK(pk::LoadProjectSettings(directory.GetPath()).inputActions.size() == 1);
}


TEST_CASE("A mouse button can be bound to a button action", "[input]") {
   pk::InputState state;
   pk::InputMap map(GetActions());
   pk::InputFrame frame;
   frame.mouseButtonsDown[static_cast<size_t>(pk::MouseButton::Right)] = true;
   Step(state, map, frame);
   CHECK(map.IsPressed("Jump"));
}


TEST_CASE("Mouse movement in a delta action is an amount, whatever the frame's length", "[input]") {
   pk::InputState state;
   pk::InputMap map(GetActions());

   pk::InputFrame frame;
   frame.cursorPosition = {100.0, 100.0};
   state.Update(frame);
   // Right 50 and up 20 (the cursor's +Y is down).
   frame.cursorPosition = {150.0, 80.0};
   state.Update(frame);

   map.Update(state, 1.0f / 60.0f);
   CHECK_THAT(map.GetAxis2D("Look").x, WithinAbs(0.5, 1e-5));
   CHECK_THAT(map.GetAxis2D("Look").y, WithinAbs(0.2, 1e-5));

   // Not limited to 1, and not changed by a longer frame.
   map.Update(state, 1.0f / 10.0f);
   CHECK_THAT(map.GetAxis2D("Look").x, WithinAbs(0.5, 1e-5));
}


TEST_CASE("A stick in a delta action is a rate, multiplied by the frame's length", "[input]") {
   pk::InputState state;
   pk::InputMap map(GetActions());

   pk::InputFrame frame;
   frame.gamepads[0].axes[static_cast<size_t>(pk::GamepadAxis::RightX)] = 1.0f;
   state.Update(frame);
   // Fully pushed at 3 per second, for half a second.
   map.Update(state, 0.5f);
   CHECK_THAT(map.GetAxis2D("Look").x, WithinAbs(1.5, 1e-5));

   // Halfway between the dead zone (0.2) and 1 reads as half speed, not 0.6 of it.
   frame.gamepads[0].axes[static_cast<size_t>(pk::GamepadAxis::RightX)] = 0.6f;
   state.Update(frame);
   map.Update(state, 1.0f);
   CHECK_THAT(map.GetAxis2D("Look").x, WithinAbs(1.5, 1e-5));

   // Inside the dead zone, even though its speed would take the scaled value outside it.
   frame.gamepads[0].axes[static_cast<size_t>(pk::GamepadAxis::RightX)] = 0.1f;
   state.Update(frame);
   map.Update(state, 1.0f);
   CHECK(map.GetAxis2D("Look").x == 0.0f);
}


TEST_CASE("The mouse wheel drives a one-dimensional delta", "[input]") {
   pk::InputState state;
   pk::InputMap map(GetActions());
   pk::InputFrame frame;
   frame.verticalScroll = 2.0;
   Step(state, map, frame);
   CHECK(map.GetAxis("Zoom") == 1.0f);
   Step(state, map, {});
   CHECK(map.GetAxis("Zoom") == 0.0f);
}


TEST_CASE("A key tapped within one frame presses its action for that frame", "[input]") {
   pk::InputState state;
   pk::InputMap map(GetActions());

   Step(state, map, PressFrame({pk::Key::Space}));
   REQUIRE_FALSE(state.IsKeyDown(pk::Key::Space));
   CHECK(map.IsPressed("Jump"));
   CHECK(map.IsDown("Jump"));
   CHECK_FALSE(map.IsReleased("Jump"));
   CHECK(map.GetAxis("Jump") == 1.0f);

   Step(state, map, {});
   CHECK(map.IsReleased("Jump"));
   CHECK_FALSE(map.IsDown("Jump"));
   CHECK_FALSE(map.IsPressed("Jump"));
   CHECK(map.GetAxis("Jump") == 0.0f);

   Step(state, map, {});
   CHECK_FALSE(map.IsReleased("Jump"));
   CHECK_FALSE(map.IsDown("Jump"));
}


TEST_CASE("A mouse button tapped within one frame presses its action for that frame", "[input]") {
   pk::InputState state;
   pk::InputMap map(GetActions());

   pk::InputFrame frame;
   frame.mouseButtonsPressed[static_cast<size_t>(pk::MouseButton::Right)] = true;
   Step(state, map, frame);
   CHECK(map.IsPressed("Jump"));
   CHECK(map.IsDown("Jump"));

   Step(state, map, {});
   CHECK(map.IsReleased("Jump"));
   CHECK_FALSE(map.IsDown("Jump"));
}


TEST_CASE("A key that goes down and stays down is pressed only once", "[input]") {
   pk::InputState state;
   pk::InputMap map(GetActions());

   Step(state, map, PressFrame({pk::Key::Space}, {pk::Key::Space}));
   CHECK(map.IsPressed("Jump"));
   Step(state, map, Frame({pk::Key::Space}));
   CHECK_FALSE(map.IsPressed("Jump"));
   CHECK(map.IsDown("Jump"));
   Step(state, map, {});
   CHECK(map.IsReleased("Jump"));
}


TEST_CASE("Letting go of a held key and pressing it again within one frame presses its action again", "[input]") {
   pk::InputState state;
   pk::InputMap map(GetActions());
   Step(state, map, PressFrame({pk::Key::Space, pk::Key::W}, {pk::Key::Space, pk::Key::W}));
   Step(state, map, Frame({pk::Key::Space, pk::Key::W}));
   REQUIRE_FALSE(map.IsPressed("Jump"));
   REQUIRE_FALSE(map.IsPressed("Move"));

   // Pressed again and held: as InputState has it, pressed but not released.
   Step(state, map, PressFrame({pk::Key::Space, pk::Key::W}, {pk::Key::Space, pk::Key::W}));
   CHECK(map.IsPressed("Jump"));
   CHECK(map.IsDown("Jump"));
   CHECK_FALSE(map.IsReleased("Jump"));
   CHECK(map.IsPressed("Move"));
   Step(state, map, Frame({pk::Key::Space, pk::Key::W}));
   CHECK_FALSE(map.IsPressed("Jump"));
   CHECK_FALSE(map.IsPressed("Move"));

   // Pressed again and let go: released on the frame after, as any other tap.
   Step(state, map, PressFrame({pk::Key::Space}));
   CHECK(map.IsPressed("Jump"));
   CHECK_FALSE(map.IsReleased("Jump"));
   Step(state, map, {});
   CHECK_FALSE(map.IsPressed("Jump"));
   CHECK(map.IsReleased("Jump"));
}


TEST_CASE("Presses in consecutive frames are each a press", "[input]") {
   pk::InputState state;
   pk::InputMap map(GetActions());

   Step(state, map, PressFrame({pk::Key::Space}));
   CHECK(map.IsPressed("Jump"));
   Step(state, map, PressFrame({pk::Key::Space}));
   CHECK(map.IsPressed("Jump"));
   // The third stays down.
   Step(state, map, PressFrame({pk::Key::Space}, {pk::Key::Space}));
   CHECK(map.IsPressed("Jump"));
   Step(state, map, Frame({pk::Key::Space}));
   CHECK_FALSE(map.IsPressed("Jump"));
   CHECK(map.IsDown("Jump"));
   Step(state, map, {});
   CHECK(map.IsReleased("Jump"));
}


TEST_CASE("A tap of one binding does not press an action that another holds down", "[input]") {
   pk::InputState state;
   pk::InputMap map(GetActions());

   SECTION("Held by a key") {
      Step(state, map, PressFrame({pk::Key::Space}, {pk::Key::Space}));
      pk::InputFrame frame = Frame({pk::Key::Space});
      frame.mouseButtonsPressed[static_cast<size_t>(pk::MouseButton::Right)] = true;
      Step(state, map, frame);
      CHECK_FALSE(map.IsPressed("Jump"));
      CHECK(map.IsDown("Jump"));

      Step(state, map, Frame({pk::Key::Space}));
      CHECK_FALSE(map.IsPressed("Jump"));
      CHECK_FALSE(map.IsReleased("Jump"));
      CHECK(map.IsDown("Jump"));
   }

   SECTION("Held by a gamepad button, while a held key is pressed again") {
      pk::InputFrame frame = PressFrame({pk::Key::Space}, {pk::Key::Space});
      frame.gamepads[0].buttons[static_cast<size_t>(pk::GamepadButton::South)] = true;
      Step(state, map, frame);
      REQUIRE(map.IsPressed("Jump"));
      Step(state, map, frame);
      CHECK_FALSE(map.IsPressed("Jump"));
      CHECK(map.IsDown("Jump"));
   }

   SECTION("Taking over from a key let go in the same frame") {
      Step(state, map, PressFrame({pk::Key::Space}, {pk::Key::Space}));
      pk::InputFrame frame;
      frame.mouseButtonsDown[static_cast<size_t>(pk::MouseButton::Right)] = true;
      frame.mouseButtonsPressed[static_cast<size_t>(pk::MouseButton::Right)] = true;
      Step(state, map, frame);
      CHECK_FALSE(map.IsPressed("Jump"));
      CHECK_FALSE(map.IsReleased("Jump"));
      CHECK(map.IsDown("Jump"));
   }
}


TEST_CASE("Two bindings tapped in the same frame are one press", "[input]") {
   pk::InputState state;
   pk::InputMap map(GetActions());

   pk::InputFrame frame = PressFrame({pk::Key::Space});
   frame.mouseButtonsPressed[static_cast<size_t>(pk::MouseButton::Right)] = true;
   Step(state, map, frame);
   CHECK(map.IsPressed("Jump"));
   CHECK(map.GetAxis("Jump") == 1.0f);
   Step(state, map, {});
   CHECK(map.IsReleased("Jump"));
}


TEST_CASE("A key tapped within one frame pushes an axis for that frame", "[input]") {
   pk::InputState state;
   std::vector<pk::InputAction> actions = GetActions();
   actions.push_back({.name = "Lean", .type = pk::InputActionType::Axis, .bindings = {{.source = pk::Key::E}, {.source = pk::Key::Q, .scale = -1.0f}}});
   pk::InputMap map(std::move(actions));

   Step(state, map, PressFrame({pk::Key::Q, pk::Key::W, pk::Key::D}));
   CHECK(map.GetAxis("Lean") == -1.0f);
   CHECK(map.IsPressed("Lean"));
   // Limited as if the keys were held: diagonal, and no longer than 1.
   const rtm::float2f move = map.GetAxis2D("Move");
   CHECK_THAT(move.x, WithinAbs(std::sqrt(0.5), 1e-6));
   CHECK_THAT(move.y, WithinAbs(std::sqrt(0.5), 1e-6));
   CHECK(map.IsPressed("Move"));

   Step(state, map, {});
   CHECK(map.GetAxis("Lean") == 0.0f);
   CHECK(map.IsReleased("Lean"));
   CHECK(map.GetAxis2D("Move").x == 0.0f);
   CHECK(map.GetAxis2D("Move").y == 0.0f);
   CHECK(map.IsReleased("Move"));

   // Opposite keys cancel out, as they do when held.
   Step(state, map, PressFrame({pk::Key::E, pk::Key::Q}));
   CHECK(map.GetAxis("Lean") == 0.0f);
   CHECK_FALSE(map.IsPressed("Lean"));
}


TEST_CASE("Tapping the opposite key interrupts a held axis for one frame", "[input]") {
   pk::InputState state;
   pk::InputMap map(GetActions());
   Step(state, map, PressFrame({pk::Key::W}, {pk::Key::W}));
   REQUIRE(map.IsPressed("Move"));

   Step(state, map, PressFrame({pk::Key::S}, {pk::Key::W}));
   CHECK(map.GetAxis2D("Move").y == 0.0f);
   CHECK(map.IsReleased("Move"));

   // Every release is followed by a press before the action is down again.
   Step(state, map, Frame({pk::Key::W}));
   CHECK(map.GetAxis2D("Move").y == 1.0f);
   CHECK(map.IsPressed("Move"));
   Step(state, map, Frame({pk::Key::W}));
   CHECK_FALSE(map.IsPressed("Move"));
   CHECK(map.IsDown("Move"));
}


TEST_CASE("A key tapped within one frame drives a delta for that frame", "[input]") {
   pk::InputState state;
   pk::InputMap map({
      {.name = "Turn", .type = pk::InputActionType::Delta, .bindings = {{.source = pk::Key::Right, .scale = 3.0f}}},
      {.name = "Look", .type = pk::InputActionType::Delta2D, .bindings = {{.source = pk::Key::Up, .scale = 3.0f, .component = pk::InputAxisComponent::Y}}},
   });

   state.Update(PressFrame({pk::Key::Right, pk::Key::Up}));
   map.Update(state, 0.1f);
   CHECK_THAT(map.GetAxis("Turn"), WithinAbs(0.3, 1e-6));
   CHECK_THAT(map.GetAxis2D("Look").y, WithinAbs(0.3, 1e-6));
   CHECK(map.GetAxis2D("Look").x == 0.0f);

   state.Update({});
   map.Update(state, 0.1f);
   CHECK(map.GetAxis("Turn") == 0.0f);
   CHECK(map.GetAxis2D("Look").y == 0.0f);
}


TEST_CASE("A key tapped just before input resumes does not press its action", "[input]") {
   pk::InputState state;
   pk::InputMap map(GetActions());
   Step(state, map, {});

   // Tapped during the gap, or tapped and then held through its end.
   state.Resume(PressFrame({pk::Key::Space, pk::Key::W}, {pk::Key::W}));
   map.Resume(state, s_DeltaTime);
   CHECK_FALSE(map.IsPressed("Jump"));
   CHECK_FALSE(map.IsDown("Jump"));
   CHECK_FALSE(map.IsPressed("Move"));
   CHECK(map.IsDown("Move"));

   Step(state, map, Frame({pk::Key::W}));
   CHECK_FALSE(map.IsReleased("Jump"));
   CHECK_FALSE(map.IsPressed("Move"));
   CHECK(map.IsDown("Move"));

   // The input is taken away, as when the window loses the focus: everything is let go of, once.
   Step(state, map, {});
   CHECK(map.IsReleased("Move"));
   Step(state, map, {});
   CHECK_FALSE(map.IsReleased("Move"));
}
