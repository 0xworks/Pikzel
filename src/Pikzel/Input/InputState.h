#pragma once

#include "Pikzel/Input/InputCodes.h"

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// The state of the input devices, frame by frame.
//
// Input arrives in two forms. Keys and buttons are reported by the operating system as events
// (pressed, released), while gamepads are polled. The input system turns both into snapshots:
// an InputFrame holds what every device was doing at the end of one frame, and InputState keeps
// the current frame and the one before, so that "pressed this frame" is a comparison between
// the two rather than something each caller has to track.
//
// Where frames come from is not InputState's concern. A program with a window gets one from
// Window::ConsumeInputFrame each frame; a test, a replay or a headless server builds them
// itself. The editor decides frame by frame whether the game gets the window's input or an
// empty frame (see docs/Input.md).
namespace Pikzel {

// The number of gamepads tracked. GLFW supports sixteen joysticks, but four is the usual limit
// for local multiplayer, and keeps InputFrame small enough to copy freely.
inline constexpr size_t MaxGamepads = 4;

// A cursor position in screen coordinates, relative to the top-left corner of the window's
// drawable area. Screen coordinates can differ from pixels on high-DPI displays.
struct CursorPosition {
   double x = 0.0;
   double y = 0.0;
};

// How far the cursor moved between two frames, in screen coordinates, +Y down.
struct CursorDelta {
   double x = 0.0;
   double y = 0.0;
};

struct GamepadState {
   bool isConnected = false;
   std::bitset<GamepadButtonCount> buttons;
   // In the ranges described by GamepadAxis.
   std::array<float, GamepadAxisCount> axes = {};
};

// A snapshot of every input device at the end of one frame.
//
// The "pressed" sets record keys and buttons that went down at any point during the frame. A
// key tapped quickly enough to go down and up again between two frames (easy at low frame
// rates) is in keysPressed but not keysDown, and InputState still reports the press. Without
// them, a snapshot taken only at the end of each frame would miss it.
struct InputFrame {
   std::bitset<KeyCount> keysDown;
   std::bitset<KeyCount> keysPressed;
   std::bitset<MouseButtonCount> mouseButtonsDown;
   std::bitset<MouseButtonCount> mouseButtonsPressed;
   CursorPosition cursorPosition;
   // How far the mouse wheel scrolled during the frame, in notches. Vertical is positive away
   // from the user; horizontal is positive to the right.
   double verticalScroll = 0.0;
   double horizontalScroll = 0.0;
   // The characters typed during the frame, after the keyboard layout and any input method
   // have been applied. For text fields, not for controlling a game.
   std::u32string text;
   std::array<GamepadState, MaxGamepads> gamepads;
};

// The current frame of input and the one before it.
//
// "Down" means held at the end of the current frame. "Pressed" means it went down during the
// current frame, and "released" that it came up during it. A tap within one frame is both
// pressed and released, but not down. A key released and pressed again within one frame is
// reported as pressed only.
class InputState {
public:
   // Makes frame the current frame, and the current frame the previous one.
   void Update(InputFrame frame);

   // Forgets both frames, as if no input had ever been seen. Nothing is down afterwards, and
   // the next Update reports no cursor movement, however far the cursor is from where it was.
   // For when input resumes after a gap, such as the editor handing input back to the game.
   void Reset();

   // Starts again from frame after a gap in the input, such as a game regaining the window's
   // focus, or the editor handing the input back to the game. What is held in frame is down, but
   // nothing is pressed or released, the cursor has not moved and the wheel has not scrolled: a
   // key held since before the gap was not pressed now, and the click that gave the game the focus
   // is not a shot fired in it.
   void Resume(InputFrame frame);

   bool IsKeyDown(Key key) const;
   // Whether it was down at the end of the previous frame.
   bool WasKeyDown(Key key) const;
   bool IsKeyPressed(Key key) const;
   bool IsKeyReleased(Key key) const;

   bool IsMouseButtonDown(MouseButton button) const;
   bool WasMouseButtonDown(MouseButton button) const;
   bool IsMouseButtonPressed(MouseButton button) const;
   bool IsMouseButtonReleased(MouseButton button) const;

   CursorPosition GetCursorPosition() const;
   // Zero on the first frame after construction or Reset, when there is nothing to compare with.
   CursorDelta GetCursorDelta() const;

   double GetVerticalScroll() const;
   double GetHorizontalScroll() const;
   std::u32string_view GetText() const;

   // Gamepads are numbered from 0, in the order they were connected. A disconnected gamepad has
   // nothing down and every axis at zero. Indices of MaxGamepads or more are programmer errors.
   bool IsGamepadConnected(uint32_t gamepad) const;
   bool IsGamepadButtonDown(uint32_t gamepad, GamepadButton button) const;
   bool IsGamepadButtonPressed(uint32_t gamepad, GamepadButton button) const;
   bool IsGamepadButtonReleased(uint32_t gamepad, GamepadButton button) const;
   float GetGamepadAxis(uint32_t gamepad, GamepadAxis axis) const;

   const InputFrame& GetCurrentFrame() const;

private:
   InputFrame m_Current;
   InputFrame m_Previous;
   // Whether each frame came from Update, rather than being empty after construction or Reset.
   // The cursor delta needs both: an empty frame has the cursor at (0, 0), which it never moved
   // from.
   bool m_HasCurrent = false;
   bool m_HasPrevious = false;
};

}
