#pragma once

#include "Pikzel/Input/InputMap.h"

#include <span>
#include <string_view>
#include <vector>

// The input actions the UI reads (see "Interaction model" in docs/RuntimeUI.md): navigating between
// widgets, submitting (clicking the focused one) and cancelling. The pointer is the mouse, read
// directly.
//
// They are actions rather than fixed keys so that players can rebind them like any other. Every
// project has them without listing them: the UI's actions are these defaults, except that one the
// project's settings define under the same name replaces the default. A project that never
// mentions them gets arrow keys, Enter, Escape, the D-pad, the left stick and the face buttons.
// Not Space: most games jump with it, and a player pressing it out of habit should not click a
// menu button by accident. A project that wants it defines its own "UI Submit".
namespace Pikzel {

// An Axis2D, +y up like a stick.
inline constexpr std::string_view UiNavigateAction = "UI Navigate";
inline constexpr std::string_view UiSubmitAction = "UI Submit";
inline constexpr std::string_view UiCancelAction = "UI Cancel";

// The defaults, with any of the project's actions of the same names in their place.
std::vector<InputAction> MakeUiInputActions(std::span<const InputAction> projectActions);

}
