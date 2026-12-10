#include "Pikzel/UI/UiInputActions.h"

#include <algorithm>
#include <string>
#include <utility>

namespace Pikzel {

namespace {

std::vector<InputAction>
MakeDefaults() {
   using enum InputAxisComponent;
   InputAction navigate{
      .name = std::string(UiNavigateAction),
      .type = InputActionType::Axis2D,
      .deadZone = 0.2f,
      .bindings = {
         {.source = Key::Up, .scale = 1.0f, .component = Y},
         {.source = Key::Down, .scale = -1.0f, .component = Y},
         {.source = Key::Right, .scale = 1.0f, .component = X},
         {.source = Key::Left, .scale = -1.0f, .component = X},
         {.source = GamepadButton::DPadUp, .scale = 1.0f, .component = Y},
         {.source = GamepadButton::DPadDown, .scale = -1.0f, .component = Y},
         {.source = GamepadButton::DPadRight, .scale = 1.0f, .component = X},
         {.source = GamepadButton::DPadLeft, .scale = -1.0f, .component = X},
         {.source = GamepadAxis::LeftX, .scale = 1.0f, .component = X},
         {.source = GamepadAxis::LeftY, .scale = 1.0f, .component = Y},
      },
   };
   InputAction submit{
      .name = std::string(UiSubmitAction),
      .type = InputActionType::Button,
      .bindings = {
         {.source = Key::Enter},
         {.source = Key::KeypadEnter},
         {.source = GamepadButton::South},
      },
   };
   InputAction cancel{
      .name = std::string(UiCancelAction),
      .type = InputActionType::Button,
      .bindings = {
         {.source = Key::Escape},
         {.source = GamepadButton::East},
      },
   };
   std::vector<InputAction> actions;
   actions.push_back(std::move(navigate));
   actions.push_back(std::move(submit));
   actions.push_back(std::move(cancel));
   return actions;
}

}


std::vector<InputAction>
MakeUiInputActions(const std::span<const InputAction> projectActions) {
   std::vector<InputAction> actions = MakeDefaults();
   for (InputAction& action : actions) {
      const auto project = std::ranges::find(projectActions, action.name, &InputAction::name);
      if (project != projectActions.end()) {
         action = *project;
      }
   }
   return actions;
}

}
