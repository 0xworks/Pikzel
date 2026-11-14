#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

// The physical controls the input system knows about: keyboard keys, mouse buttons, and gamepad
// buttons and axes.
//
// These are the engine's own codes rather than GLFW's, so that game code and saved bindings do
// not depend on the windowing library. Window translates GLFW's codes into these as events
// arrive (see Platform/Window.cpp).
//
// Each enumeration ends with a Count enumerator, so that per-control state can be kept in
// fixed-size arrays indexed by the code.
namespace Pikzel {

// Keys are named after their position on a US keyboard layout, not after the character they
// type. Key::W is the key to the right of Q whatever the keyboard's layout prints on it, so WASD
// movement stays under the same fingers on an AZERTY keyboard. Typed text, which does depend on
// the layout, is reported separately (see InputFrame::text).
// Grouped by row of the keyboard, rather than one per line as clang-format would have it.
// clang-format off
enum class Key : uint8_t {
   A, B, C, D, E, F, G, H, I, J, K, L, M, N, O, P, Q, R, S, T, U, V, W, X, Y, Z,
   Digit0, Digit1, Digit2, Digit3, Digit4, Digit5, Digit6, Digit7, Digit8, Digit9,
   F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12,
   Space, Enter, Escape, Tab, Backspace, Insert, Delete,
   Left, Right, Up, Down, PageUp, PageDown, Home, End,
   LeftShift, RightShift, LeftControl, RightControl, LeftAlt, RightAlt, LeftSuper, RightSuper,
   Grave, Minus, Equal, LeftBracket, RightBracket, Backslash, Semicolon, Apostrophe, Comma, Period, Slash,
   CapsLock, ScrollLock, NumLock, PrintScreen, Pause, Menu,
   Keypad0, Keypad1, Keypad2, Keypad3, Keypad4, Keypad5, Keypad6, Keypad7, Keypad8, Keypad9,
   KeypadDecimal, KeypadDivide, KeypadMultiply, KeypadSubtract, KeypadAdd, KeypadEnter,
   Count
};
// clang-format on

enum class MouseButton : uint8_t {
   Left,
   Right,
   Middle,
   // The side buttons that most mice have, which browsers use for back and forward.
   Back,
   Forward,
   Count
};

// Gamepad buttons, in the layout of an Xbox controller, which is the layout GLFW maps every
// gamepad it recognises to. The four face buttons are named by position rather than by label,
// because labels differ between makers: South is A on an Xbox controller, Cross on a
// PlayStation controller and B on a Nintendo one.
enum class GamepadButton : uint8_t {
   South,
   East,
   West,
   North,
   LeftBumper,
   RightBumper,
   Back,
   Start,
   Guide,
   LeftThumb,
   RightThumb,
   DPadUp,
   DPadRight,
   DPadDown,
   DPadLeft,
   Count
};

// Gamepad axes. Sticks range from -1 to 1, with +X to the right and +Y up (GLFW reports +Y
// down; Window turns it around, so that pushing a stick forward is positive like W on a "move
// forward" axis). Triggers range from 0 at rest to 1 fully pressed (GLFW reports -1 to 1; Window
// rescales them).
enum class GamepadAxis : uint8_t {
   LeftX,
   LeftY,
   RightX,
   RightY,
   LeftTrigger,
   RightTrigger,
   Count
};

// Mouse movement and the mouse wheel, as amounts per frame (see InputMap.h for how actions use
// them). MoveX is the cursor's movement to the right and MoveY its movement up, in screen
// coordinates: +Y is up, as for a gamepad's sticks, so moving the mouse forward looks up, the
// opposite of the cursor's own +Y down. ScrollX and ScrollY are the wheel's notches, positive
// to the right and away from the user.
enum class MouseAxis : uint8_t {
   MoveX,
   MoveY,
   ScrollX,
   ScrollY,
   Count
};

inline constexpr size_t KeyCount = static_cast<size_t>(Key::Count);
inline constexpr size_t MouseButtonCount = static_cast<size_t>(MouseButton::Count);
inline constexpr size_t MouseAxisCount = static_cast<size_t>(MouseAxis::Count);
inline constexpr size_t GamepadButtonCount = static_cast<size_t>(GamepadButton::Count);
inline constexpr size_t GamepadAxisCount = static_cast<size_t>(GamepadAxis::Count);

// Names for each code, as saved in input bindings (see InputSerialization.h) and shown in the
// editor: "W", "Space", "LeftShift", "South", "LeftY". Parsing is case-sensitive and returns
// nothing for a name that is not one of these. Count has no name.
std::string_view GetName(Key key);
std::string_view GetName(MouseButton button);
std::string_view GetName(MouseAxis axis);
std::string_view GetName(GamepadButton button);
std::string_view GetName(GamepadAxis axis);

std::optional<Key> ParseKey(std::string_view name);
std::optional<MouseButton> ParseMouseButton(std::string_view name);
std::optional<MouseAxis> ParseMouseAxis(std::string_view name);
std::optional<GamepadButton> ParseGamepadButton(std::string_view name);
std::optional<GamepadAxis> ParseGamepadAxis(std::string_view name);

}
