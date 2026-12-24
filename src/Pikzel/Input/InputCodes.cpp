#include "Pikzel/Input/InputCodes.h"
#include "Pikzel/Core/Assert.h"

#include <array>

namespace Pikzel {

namespace {

// Each table lists every code with its name, in the order of the enumeration, so that a code's
// name is found by indexing. The static_asserts below check the order at compile time: a code
// added to an enumeration but not to its table, or added in the wrong place, fails the build.
template<typename Code>
struct CodeName {
   Code code;
   std::string_view name;
};

constexpr auto s_KeyNames = std::to_array<CodeName<Key>>({
   {Key::A, "A"},
   {Key::B, "B"},
   {Key::C, "C"},
   {Key::D, "D"},
   {Key::E, "E"},
   {Key::F, "F"},
   {Key::G, "G"},
   {Key::H, "H"},
   {Key::I, "I"},
   {Key::J, "J"},
   {Key::K, "K"},
   {Key::L, "L"},
   {Key::M, "M"},
   {Key::N, "N"},
   {Key::O, "O"},
   {Key::P, "P"},
   {Key::Q, "Q"},
   {Key::R, "R"},
   {Key::S, "S"},
   {Key::T, "T"},
   {Key::U, "U"},
   {Key::V, "V"},
   {Key::W, "W"},
   {Key::X, "X"},
   {Key::Y, "Y"},
   {Key::Z, "Z"},
   {Key::Digit0, "Digit0"},
   {Key::Digit1, "Digit1"},
   {Key::Digit2, "Digit2"},
   {Key::Digit3, "Digit3"},
   {Key::Digit4, "Digit4"},
   {Key::Digit5, "Digit5"},
   {Key::Digit6, "Digit6"},
   {Key::Digit7, "Digit7"},
   {Key::Digit8, "Digit8"},
   {Key::Digit9, "Digit9"},
   {Key::F1, "F1"},
   {Key::F2, "F2"},
   {Key::F3, "F3"},
   {Key::F4, "F4"},
   {Key::F5, "F5"},
   {Key::F6, "F6"},
   {Key::F7, "F7"},
   {Key::F8, "F8"},
   {Key::F9, "F9"},
   {Key::F10, "F10"},
   {Key::F11, "F11"},
   {Key::F12, "F12"},
   {Key::Space, "Space"},
   {Key::Enter, "Enter"},
   {Key::Escape, "Escape"},
   {Key::Tab, "Tab"},
   {Key::Backspace, "Backspace"},
   {Key::Insert, "Insert"},
   {Key::Delete, "Delete"},
   {Key::Left, "Left"},
   {Key::Right, "Right"},
   {Key::Up, "Up"},
   {Key::Down, "Down"},
   {Key::PageUp, "PageUp"},
   {Key::PageDown, "PageDown"},
   {Key::Home, "Home"},
   {Key::End, "End"},
   {Key::LeftShift, "LeftShift"},
   {Key::RightShift, "RightShift"},
   {Key::LeftControl, "LeftControl"},
   {Key::RightControl, "RightControl"},
   {Key::LeftAlt, "LeftAlt"},
   {Key::RightAlt, "RightAlt"},
   {Key::LeftSuper, "LeftSuper"},
   {Key::RightSuper, "RightSuper"},
   {Key::Grave, "Grave"},
   {Key::Minus, "Minus"},
   {Key::Equal, "Equal"},
   {Key::LeftBracket, "LeftBracket"},
   {Key::RightBracket, "RightBracket"},
   {Key::Backslash, "Backslash"},
   {Key::Semicolon, "Semicolon"},
   {Key::Apostrophe, "Apostrophe"},
   {Key::Comma, "Comma"},
   {Key::Period, "Period"},
   {Key::Slash, "Slash"},
   {Key::CapsLock, "CapsLock"},
   {Key::ScrollLock, "ScrollLock"},
   {Key::NumLock, "NumLock"},
   {Key::PrintScreen, "PrintScreen"},
   {Key::Pause, "Pause"},
   {Key::Menu, "Menu"},
   {Key::Keypad0, "Keypad0"},
   {Key::Keypad1, "Keypad1"},
   {Key::Keypad2, "Keypad2"},
   {Key::Keypad3, "Keypad3"},
   {Key::Keypad4, "Keypad4"},
   {Key::Keypad5, "Keypad5"},
   {Key::Keypad6, "Keypad6"},
   {Key::Keypad7, "Keypad7"},
   {Key::Keypad8, "Keypad8"},
   {Key::Keypad9, "Keypad9"},
   {Key::KeypadDecimal, "KeypadDecimal"},
   {Key::KeypadDivide, "KeypadDivide"},
   {Key::KeypadMultiply, "KeypadMultiply"},
   {Key::KeypadSubtract, "KeypadSubtract"},
   {Key::KeypadAdd, "KeypadAdd"},
   {Key::KeypadEnter, "KeypadEnter"},
});

constexpr auto s_MouseButtonNames = std::to_array<CodeName<MouseButton>>({
   {MouseButton::Left, "Left"},
   {MouseButton::Right, "Right"},
   {MouseButton::Middle, "Middle"},
   {MouseButton::Back, "Back"},
   {MouseButton::Forward, "Forward"},
});

constexpr auto s_MouseAxisNames = std::to_array<CodeName<MouseAxis>>({
   {MouseAxis::MoveX, "MoveX"},
   {MouseAxis::MoveY, "MoveY"},
   {MouseAxis::ScrollX, "ScrollX"},
   {MouseAxis::ScrollY, "ScrollY"},
});

constexpr auto s_GamepadButtonNames = std::to_array<CodeName<GamepadButton>>({
   {GamepadButton::South, "South"},
   {GamepadButton::East, "East"},
   {GamepadButton::West, "West"},
   {GamepadButton::North, "North"},
   {GamepadButton::LeftBumper, "LeftBumper"},
   {GamepadButton::RightBumper, "RightBumper"},
   {GamepadButton::Back, "Back"},
   {GamepadButton::Start, "Start"},
   {GamepadButton::Guide, "Guide"},
   {GamepadButton::LeftThumb, "LeftThumb"},
   {GamepadButton::RightThumb, "RightThumb"},
   {GamepadButton::DPadUp, "DPadUp"},
   {GamepadButton::DPadRight, "DPadRight"},
   {GamepadButton::DPadDown, "DPadDown"},
   {GamepadButton::DPadLeft, "DPadLeft"},
});

constexpr auto s_GamepadAxisNames = std::to_array<CodeName<GamepadAxis>>({
   {GamepadAxis::LeftX, "LeftX"},
   {GamepadAxis::LeftY, "LeftY"},
   {GamepadAxis::RightX, "RightX"},
   {GamepadAxis::RightY, "RightY"},
   {GamepadAxis::LeftTrigger, "LeftTrigger"},
   {GamepadAxis::RightTrigger, "RightTrigger"},
});


template<typename Code, size_t Size>
consteval bool
IsInEnumerationOrder(const std::array<CodeName<Code>, Size>& table) {
   if (Size != static_cast<size_t>(Code::Count)) {
      return false;
   }
   for (size_t i = 0; i < Size; ++i) {
      if (static_cast<size_t>(table[i].code) != i) {
         return false;
      }
   }
   return true;
}

static_assert(IsInEnumerationOrder(s_KeyNames));
static_assert(IsInEnumerationOrder(s_MouseButtonNames));
static_assert(IsInEnumerationOrder(s_MouseAxisNames));
static_assert(IsInEnumerationOrder(s_GamepadButtonNames));
static_assert(IsInEnumerationOrder(s_GamepadAxisNames));


template<typename Code, size_t Size>
std::string_view
GetNameFrom(const std::array<CodeName<Code>, Size>& table, const Code code) {
   const auto index = static_cast<size_t>(code);
   PKZL_CORE_ASSERT(index < Size, "Count and out-of-range codes have no name");
   return table[index].name;
}


// A linear search: names are parsed when bindings are loaded, not every frame, and the longest
// table has around a hundred entries.
template<typename Code, size_t Size>
std::optional<Code>
ParseFrom(const std::array<CodeName<Code>, Size>& table, const std::string_view name) {
   for (const auto& entry : table) {
      if (entry.name == name) {
         return entry.code;
      }
   }
   return std::nullopt;
}

}


std::string_view
GetName(const Key key) {
   return GetNameFrom(s_KeyNames, key);
}


std::string_view
GetName(const MouseButton button) {
   return GetNameFrom(s_MouseButtonNames, button);
}


std::string_view
GetName(const MouseAxis axis) {
   return GetNameFrom(s_MouseAxisNames, axis);
}


std::string_view
GetName(const GamepadButton button) {
   return GetNameFrom(s_GamepadButtonNames, button);
}


std::string_view
GetName(const GamepadAxis axis) {
   return GetNameFrom(s_GamepadAxisNames, axis);
}


std::optional<Key>
ParseKey(const std::string_view name) {
   return ParseFrom(s_KeyNames, name);
}


std::optional<MouseButton>
ParseMouseButton(const std::string_view name) {
   return ParseFrom(s_MouseButtonNames, name);
}


std::optional<MouseAxis>
ParseMouseAxis(const std::string_view name) {
   return ParseFrom(s_MouseAxisNames, name);
}


std::optional<GamepadButton>
ParseGamepadButton(const std::string_view name) {
   return ParseFrom(s_GamepadButtonNames, name);
}


std::optional<GamepadAxis>
ParseGamepadAxis(const std::string_view name) {
   return ParseFrom(s_GamepadAxisNames, name);
}

}
