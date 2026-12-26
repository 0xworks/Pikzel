#pragma once

#include "Pikzel/Input/InputCodes.h"
#include "Pikzel/Input/InputState.h"

#include <string_view>
#include <variant>
#include <vector>

// The input of a run that has no keyboard, mouse or gamepad: what each control does, by frame.
//
// It is text, one line for each thing done:
//
//    # Frames   Control
//    0-120      key W
//    60         key Space
//    30-90      mouseAxis MoveX 4
//    100        mouseButton Left
//    0-200      gamepadAxis LeftY 1
//    210        gamepadButton South
//    0          cursor 640 360
//
// Frames are counted from 0. A range does not include its last frame, so 0-120 is 120 frames, and
// 0-60 followed by 60-120 leaves no gap. One number is that frame alone, which is how a button is
// tapped. Everything after a # is a comment.
//
// The controls have the names a project's input bindings give them in Project.json, so a line can
// be written from the binding it is meant to work:
//
//  - key, mouseButton and gamepadButton are held for the frames given.
//  - mouseAxis moves the mouse (MoveX, MoveY) or turns its wheel (ScrollX, ScrollY) by the amount
//    given, every frame. MoveY is up, as for bindings.
//  - gamepadAxis holds an axis at a value, from -1 to 1. A later line wins over an earlier one.
//  - cursor puts the mouse's cursor at a point of the view, in pixels from its top left, for
//    clicking on the game's UI.
//
// A mouse movement is the difference between two frames' cursors, so there is none on frame 0,
// which has no frame before it.
namespace Pikzel {

class InputScript {
public:
   // Adds the lines of text. Throws std::runtime_error, naming the line, if one cannot be read.
   void AddLines(std::string_view text);

   // Adds one key held down, written "W:0-120".
   void AddKeyHold(std::string_view text);

   // The next frame's input, starting with frame 0's.
   InputFrame NextFrame();

   // Whether the script puts the cursor anywhere, and so means to point at the game's UI.
   bool HasCursor() const;

private:
   struct MouseMovement {
      MouseAxis axis = MouseAxis::MoveX;
      double amount = 0.0;
   };
   struct GamepadAxisValue {
      GamepadAxis axis = GamepadAxis::LeftX;
      float value = 0.0f;
   };
   using Control = std::variant<Key, MouseButton, MouseMovement, GamepadButton, GamepadAxisValue, CursorPosition>;

   // What a control does over the frames [start, end).
   struct Action {
      int start = 0;
      int end = 0;
      Control control;
   };

   static Action ParseLine(std::string_view line);

   std::vector<Action> m_Actions;
   int m_Frame = 0;
   // Kept from frame to frame, as mouse movement is relative.
   CursorPosition m_Cursor;
};

}
