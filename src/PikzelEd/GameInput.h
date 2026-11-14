#pragma once

#include "Pikzel/Input/InputMap.h"
#include "Pikzel/Input/InputState.h"

#include <vector>

namespace Pikzel {

// The input the game sees while the editor plays it.
//
// A game built on the engine owns its window, so every frame of the window's input is the
// game's. In the editor the game shares the window with the editor's own interface, and typing
// a name in the properties panel must not also make the character jump. So each frame the
// editor decides whether the game is routed the window's input (it has captured the input, see
// "Play mode" in Editor.h) or an idle frame with nothing pressed, and passes this class the
// result.
//
// Going idle releases whatever was held, so the game sees keys come up rather than stay down
// for ever. Coming back starts from what is held at that moment, with nothing pressed and the
// cursor not moving: the click that gave the viewport the focus is the editor's, not a shot
// fired in the game, and the cursor does not appear to jump by however far it moved while the
// game was not looking. Keys and buttons already held then are down, but were never pressed.
class GameInput {
public:
   explicit GameInput(std::vector<InputAction> actions);

   // Replaces the actions, as when the project's settings change.
   void SetActions(std::vector<InputAction> actions);

   // windowFrame is the window's input for this frame (Window::ConsumeInputFrame). isRouted says
   // whether the game should have it. deltaTime is the frame's length in seconds (see
   // InputMap::Update).
   void Update(InputFrame windowFrame, bool isRouted, float deltaTime);

   const InputState& GetState() const;
   const InputMap& GetMap() const;
   bool IsRouted() const;

private:
   InputState m_State;
   InputMap m_Map;
   bool m_IsRouted = false;
};

}
