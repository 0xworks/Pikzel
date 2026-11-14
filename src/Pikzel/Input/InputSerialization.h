#pragma once

#include "Pikzel/Core/FieldSerialization.h"
#include "Pikzel/Input/InputMap.h"

#include <span>
#include <vector>

// Input actions as JSON, for the project settings file (see Asset/ProjectSettings.h):
//
//    [
//       {
//          "name": "Move",
//          "type": "Axis2D",
//          "deadZone": 0.2,
//          "bindings": [
//             {"key": "W", "component": "Y"},
//             {"key": "S", "component": "Y", "scale": -1},
//             {"key": "D", "component": "X"},
//             {"key": "A", "component": "X", "scale": -1},
//             {"gamepadAxis": "LeftX", "component": "X"},
//             {"gamepadAxis": "LeftY", "component": "Y"}
//          ]
//       },
//       {
//          "name": "Jump",
//          "type": "Button",
//          "bindings": [{"key": "Space"}, {"gamepadButton": "South"}]
//       }
//    ]
//
// Each binding names its control with one of "key", "mouseButton", "mouseAxis",
// "gamepadButton" or "gamepadAxis", using the names in InputCodes.h. "scale" is left out when it
// is 1, "component" is written only for two-dimensional actions, and "deadZone" not for buttons,
// so that a hand-written file need say no more than it means.
//
// Like FieldSerialization.h, this header is internal to the engine library.
namespace Pikzel {

Json WriteInputActions(std::span<const InputAction> actions);

// Throws std::runtime_error, naming the action and what is wrong with it, if json is not a list
// of actions as above.
std::vector<InputAction> ReadInputActions(const Json& json);

}
