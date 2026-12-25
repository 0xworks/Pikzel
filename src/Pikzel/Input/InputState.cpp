#include "Pikzel/Input/InputState.h"
#include "Pikzel/Core/Assert.h"

#include <utility>

namespace Pikzel {

namespace {

size_t
ToIndex(const auto code) {
   return static_cast<size_t>(code);
}


const GamepadState&
GetGamepad(const InputFrame& frame, const uint32_t gamepad) {
   PKZL_CORE_ASSERT(gamepad < MaxGamepads);
   return frame.gamepads[gamepad];
}

}


void
InputState::Update(InputFrame frame) {
   m_Previous = std::exchange(m_Current, std::move(frame));
   m_HasPrevious = m_HasCurrent;
   m_HasCurrent = true;
}


void
InputState::Reset() {
   m_Current = {};
   m_Previous = {};
   m_HasCurrent = false;
   m_HasPrevious = false;
}


// The frame, less what happened during it, becomes both the current and the previous frame.
// Comparing the two finds nothing pressed or released and no movement, while what is held in the
// frame is down.
void
InputState::Resume(InputFrame frame) {
   frame.keysPressed.reset();
   frame.mouseButtonsPressed.reset();
   frame.verticalScroll = 0.0;
   frame.horizontalScroll = 0.0;
   frame.text.clear();
   m_Previous = frame;
   m_Current = std::move(frame);
   m_HasCurrent = true;
   m_HasPrevious = true;
}


bool
InputState::IsKeyDown(const Key key) const {
   return m_Current.keysDown[ToIndex(key)];
}


bool
InputState::WasKeyDown(const Key key) const {
   return m_Previous.keysDown[ToIndex(key)];
}


bool
InputState::IsKeyPressed(const Key key) const {
   const size_t index = ToIndex(key);
   return m_Current.keysPressed[index] || (m_Current.keysDown[index] && !m_Previous.keysDown[index]);
}


// Down last frame, or pressed at some point during this one, and not down now. The second case
// is a tap that went down and up between frames.
bool
InputState::IsKeyReleased(const Key key) const {
   const size_t index = ToIndex(key);
   return (m_Previous.keysDown[index] || m_Current.keysPressed[index]) && !m_Current.keysDown[index];
}


bool
InputState::IsMouseButtonDown(const MouseButton button) const {
   return m_Current.mouseButtonsDown[ToIndex(button)];
}


bool
InputState::WasMouseButtonDown(const MouseButton button) const {
   return m_Previous.mouseButtonsDown[ToIndex(button)];
}


bool
InputState::IsMouseButtonPressed(const MouseButton button) const {
   const size_t index = ToIndex(button);
   return m_Current.mouseButtonsPressed[index] || (m_Current.mouseButtonsDown[index] && !m_Previous.mouseButtonsDown[index]);
}


bool
InputState::IsMouseButtonReleased(const MouseButton button) const {
   const size_t index = ToIndex(button);
   return (m_Previous.mouseButtonsDown[index] || m_Current.mouseButtonsPressed[index]) && !m_Current.mouseButtonsDown[index];
}


CursorPosition
InputState::GetCursorPosition() const {
   return m_Current.cursorPosition;
}


CursorDelta
InputState::GetCursorDelta() const {
   if (!m_HasPrevious) {
      return {};
   }
   return {m_Current.cursorPosition.x - m_Previous.cursorPosition.x, m_Current.cursorPosition.y - m_Previous.cursorPosition.y};
}


double
InputState::GetVerticalScroll() const {
   return m_Current.verticalScroll;
}


double
InputState::GetHorizontalScroll() const {
   return m_Current.horizontalScroll;
}


std::u32string_view
InputState::GetText() const {
   return m_Current.text;
}


bool
InputState::IsGamepadConnected(const uint32_t gamepad) const {
   return GetGamepad(m_Current, gamepad).isConnected;
}


// Gamepads are polled rather than reporting events, so there are no "pressed" sets for them:
// a press shorter than a frame is not seen at all.
bool
InputState::IsGamepadButtonDown(const uint32_t gamepad, const GamepadButton button) const {
   return GetGamepad(m_Current, gamepad).buttons[ToIndex(button)];
}


bool
InputState::IsGamepadButtonPressed(const uint32_t gamepad, const GamepadButton button) const {
   const size_t index = ToIndex(button);
   return GetGamepad(m_Current, gamepad).buttons[index] && !GetGamepad(m_Previous, gamepad).buttons[index];
}


bool
InputState::IsGamepadButtonReleased(const uint32_t gamepad, const GamepadButton button) const {
   const size_t index = ToIndex(button);
   return !GetGamepad(m_Current, gamepad).buttons[index] && GetGamepad(m_Previous, gamepad).buttons[index];
}


float
InputState::GetGamepadAxis(const uint32_t gamepad, const GamepadAxis axis) const {
   return GetGamepad(m_Current, gamepad).axes[ToIndex(axis)];
}


const InputFrame&
InputState::GetCurrentFrame() const {
   return m_Current;
}

}
