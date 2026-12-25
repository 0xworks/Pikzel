#pragma once

#include "Pikzel/Input/InputCodes.h"

#include <rtm/types.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

// Action mapping: named game actions bound to physical controls.
//
// Game code asks whether "Jump" was pressed, or how far "Move" is pushed, rather than reading
// Key::Space or the left stick. The bindings between the two are data (saved in the project's
// settings, see Asset/ProjectSettings.h), so a game supports a keyboard and a gamepad with the
// same code, and players can later rebind controls without the code changing.
//
// Each action has a type that says what kind of value it produces:
//
//  - Button: on or off, such as "Jump". Any binding pushed at least halfway turns it on, so a
//    gamepad trigger works as a button too.
//  - Axis: a value from -1 to 1, such as "Throttle". Bindings are added together: W at +1 and
//    S at -1 cancel out when both are held.
//  - Axis2D: a vector no longer than 1, such as "Move". Each binding drives the X or the Y
//    component, so W, A, S and D, and a stick's two axes, combine into one direction.
//  - Delta and Delta2D: an amount to change something by this frame, such as "Look", how far to
//    turn the camera. See below.
//
// Axes have a dead zone. Sticks never rest exactly at zero, and without one a character would
// creep. The dead zone is applied to the combined value (to the vector's length, for Axis2D),
// and the range beyond it is stretched back to fill 0 to 1, so that output starts smoothly from
// zero at the edge of the dead zone instead of jumping to it. Applying it to the vector rather
// than to each axis (a "radial" dead zone) keeps the stick's directions true: per-axis dead zones
// snap a stick pushed nearly straight up to exactly straight up.
//
// Taps
// ----
// A key or mouse button can go down and up again within one frame. A control tapped like that
// reads as pushed for the whole of that frame, so its action is pressed and down in it, with the
// value a held key would give, and is released in the next. (InputState, which reports the
// control itself, has a tap pressed and released in one frame, and never down.)
//
// Counting the tap in the value, rather than only in IsPressed, means that it works however a
// game reads the action: a menu moved by an axis moves, and a check of IsDown sees it. The cost
// is that a tap moves a character for a whole frame rather than for the part of it the key was
// down, as a tap across the end of a frame always has.
//
// Delta actions
// -------------
// Turning a camera with the mouse and with a stick are different kinds of input. The mouse
// reports a distance: how far it moved this frame, which is how far the camera should turn,
// however long the frame took. A stick reports a rate: held halfway, the camera should keep
// turning at half speed, so how far it turns this frame depends on the frame's length. Adding
// the two together as an Axis2D would make mouse look depend on the frame rate, and clamp fast
// mouse movements to 1.
//
// Delta actions combine them properly. Mouse movement and wheel bindings (MouseAxis) are
// amounts, added as they are: their scale is the sensitivity, such as radians per screen unit.
// Every other binding is a rate: those are combined as for an Axis (or Axis2D), dead zone and
// all, then multiplied by the frame's length, so their scale is a speed, such as radians per
// second. The action's value is the sum of the two, not limited to 1: it is the amount to apply
// this frame.
//
// See docs/Input.md for a worked example.
namespace Pikzel {

enum class InputActionType : uint8_t {
   Button,
   Axis,
   Axis2D,
   Delta,
   Delta2D
};

// Whether bindings of actions of this type drive an X or a Y component.
bool IsTwoDimensional(InputActionType type);

// A physical control a binding reads. Keys and buttons read 0 or 1; gamepad axes read their
// value (see GamepadAxis for the ranges); mouse axes read the frame's movement or scrolling
// (see MouseAxis).
using InputSource = std::variant<Key, MouseButton, MouseAxis, GamepadButton, GamepadAxis>;

// Which component of a two-dimensional action a binding drives.
enum class InputAxisComponent : uint8_t {
   X,
   Y
};

struct InputBinding {
   InputSource source = Key::Space;
   // Multiplies the control's value. -1 makes S push a "MoveY" axis backwards. In a Delta
   // action it is a sensitivity for mouse axes and a speed for everything else (see above).
   float scale = 1.0f;
   // Used only by Axis2D and Delta2D actions.
   InputAxisComponent component = InputAxisComponent::X;
};

struct InputAction {
   std::string name;
   InputActionType type = InputActionType::Button;
   // Not used by Button actions. Values whose magnitude is below this read as zero. In Delta
   // actions it applies to the rate bindings only: mouse movement has no rest position to
   // wander from.
   float deadZone = 0.2f;
   std::vector<InputBinding> bindings;
};

class InputState;

// A set of actions, and their values as of the last Update.
//
// One InputMap serves one player. Local multiplayer gives each player a map of their own,
// reading their own gamepad (see Update).
class InputMap {
public:
   InputMap() = default;
   // Throws std::invalid_argument if an action has no name, or two actions share one.
   explicit InputMap(std::vector<InputAction> actions);

   // Reads every action's bindings from state. deltaTime is the frame's length in seconds,
   // which Delta actions multiply their rates by. Gamepad bindings read gamepad number gamepad;
   // keyboard and mouse bindings read the keyboard and mouse, which every map shares. Call it once
   // for each frame state is given, or a tap is pressed again by each further call.
   void Update(const InputState& state, float deltaTime, uint32_t gamepad = 0);

   // Updates as above, but after a gap in the input (see InputState::Resume): an action held now
   // is down, but was not pressed. The map remembers whether each action was down last update, so
   // without this, a key held since before the gap would press its action.
   void Resume(const InputState& state, float deltaTime, uint32_t gamepad = 0);

   // Every query below works for any action type. A Button reads as an axis of 0 or 1, and an
   // axis is "down" while it is pushed at least halfway. GetAxis of a two-dimensional action is
   // its X. A Delta action is "down" while its amount this frame is at least 0.5, which is
   // seldom useful.
   //
   // IsPressed is true in the frame an action goes down, and IsReleased in the first frame it is
   // no longer down. An action let go of and pressed again within one frame is pressed again
   // without being released.
   //
   // Asking about an action the map does not have reads as nothing (not down, zero), and logs a
   // warning the first time each name is asked about. Bindings are data, so a missing action is
   // more likely a project that has not defined it yet than a mistake in the code.
   bool IsDown(std::string_view action) const;
   bool IsPressed(std::string_view action) const;
   bool IsReleased(std::string_view action) const;
   float GetAxis(std::string_view action) const;
   rtm::float2f GetAxis2D(std::string_view action) const;

   std::span<const InputAction> GetActions() const;
   // The value of the action at index in GetActions(), for tools that show every action.
   rtm::float2f GetValue(size_t index) const;

private:
   struct ActionState {
      rtm::float2f value = {0.0f, 0.0f};
      // Down at any point during the frame, and the same for the frame before.
      bool isDown = false;
      bool wasDown = false;
      bool isPressed = false;
      // Down at the end of the frame, which it is not after a tap.
      bool isDownAtEnd = false;
   };

   // Transparent hashing, so that lookups by string_view need not build a std::string.
   struct NameHash {
      using is_transparent = void;
      size_t operator()(std::string_view name) const;
   };

   const ActionState* Find(std::string_view action) const;

   std::vector<InputAction> m_Actions;
   // Parallel to m_Actions.
   std::vector<ActionState> m_States;
   std::unordered_map<std::string, size_t, NameHash, std::equal_to<>> m_Indices;
   // The unknown names already warned about. Queries are const, and the warning is a side effect
   // that does not change what they return.
   mutable std::unordered_set<std::string, NameHash, std::equal_to<>> m_ReportedUnknownActions;
};

// What a single control reads in state, before scaling. A key or mouse button reads 1 if it was
// down at any point during the frame (see "Taps" above). Gamepad controls read gamepad number
// gamepad. Exposed for the editor, which shows what each binding reads.
float ReadInputSource(const InputState& state, const InputSource& source, uint32_t gamepad);

std::string_view GetName(InputActionType type);
std::string_view GetName(InputAxisComponent component);
std::optional<InputActionType> ParseInputActionType(std::string_view name);
std::optional<InputAxisComponent> ParseInputAxisComponent(std::string_view name);

}
