#include "PikzelEd/GameInput.h"

#include <utility>

namespace Pikzel {

GameInput::GameInput(std::vector<InputAction> actions)
: m_Map(std::move(actions)) {}


void GameInput::SetActions(std::vector<InputAction> actions) {
   m_Map = InputMap(std::move(actions));
}


void GameInput::Update(InputFrame windowFrame, const bool isRouted, const float deltaTime) {
   if (isRouted && !m_IsRouted) {
      // The frame, less what happened during it, becomes the previous frame. Comparing the frame
      // with it then finds nothing pressed and no movement.
      windowFrame.keysPressed.reset();
      windowFrame.mouseButtonsPressed.reset();
      windowFrame.verticalScroll = 0.0;
      windowFrame.horizontalScroll = 0.0;
      windowFrame.text.clear();
      m_State.Reset();
      m_State.Update(windowFrame);
   }
   m_IsRouted = isRouted;

   if (isRouted) {
      m_State.Update(std::move(windowFrame));
   } else {
      // The cursor stays where the game last saw it, so it does not move while idle.
      InputFrame idle;
      idle.cursorPosition = m_State.GetCursorPosition();
      m_State.Update(std::move(idle));
   }
   m_Map.Update(m_State, deltaTime);
}


const InputState& GameInput::GetState() const {
   return m_State;
}


const InputMap& GameInput::GetMap() const {
   return m_Map;
}


bool GameInput::IsRouted() const {
   return m_IsRouted;
}

}
