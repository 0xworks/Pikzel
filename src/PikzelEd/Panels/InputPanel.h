#pragma once

#include "PikzelEd/Panels/Panel.h"

namespace Pikzel {

class GameInput;

// Shows what the game's input is doing while it plays: whether the game has the input or the
// editor does, every input action with its current value and bindings (a binding that is being
// pushed is highlighted), and the keys, buttons and gamepads the game can see.
//
// It is read-only. Actions are defined in the project's settings file (see
// Asset/ProjectSettings.h); a panel to edit them, and to rebind them by pressing the control, is
// a later addition.
class InputPanel final : public Panel {
public:
   explicit InputPanel(const GameInput& input);

protected:
   void OnImGui(EditorContext& context) override;

private:
   void DrawActions();
   void DrawDevices();

   const GameInput& m_Input;
};

}
