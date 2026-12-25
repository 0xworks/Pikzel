#include "Pikzel/Input/InputMap.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Input/InputState.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <stdexcept>
#include <utility>

namespace Pikzel {

namespace {

// How far a binding must be pushed to count as down: halfway, so that an analog control (a
// trigger, or a stick bound to a button) has a clear point at which it switches.
constexpr float s_PressThreshold = 0.5f;


// Which part of the frame a key or button is read over. The three differ only when it went down
// during the frame, which is what tells a tap from a hold.
enum class ReadPeriod {
   // Down at any point during the frame: a tap within it counts.
   Any,
   // Down at the end of the frame.
   End,
   // Down since before the frame, and never let go of during it.
   Whole
};


bool
IsDownOver(const ReadPeriod period, const bool isDown, const bool isPressed) {
   switch (period) {
      case ReadPeriod::Any:
         return isDown || isPressed;
      case ReadPeriod::End:
         return isDown;
      case ReadPeriod::Whole:
         return isDown && !isPressed;
   }
   return false;
}


// Gamepad axes and mouse axes have one value a frame, whatever the period.
float
ReadSource(const InputState& state, const InputSource& source, const uint32_t gamepad, const ReadPeriod period) {
   struct Reader {
      const InputState& state;
      uint32_t gamepad;
      ReadPeriod period;

      float operator()(const Key key) const {
         return IsDownOver(period, state.IsKeyDown(key), state.IsKeyPressed(key)) ? 1.0f : 0.0f;
      }
      float operator()(const MouseButton button) const {
         return IsDownOver(period, state.IsMouseButtonDown(button), state.IsMouseButtonPressed(button)) ? 1.0f : 0.0f;
      }
      float operator()(const MouseAxis axis) const {
         switch (axis) {
            case MouseAxis::MoveX:
               return static_cast<float>(state.GetCursorDelta().x);
            case MouseAxis::MoveY:
               // The cursor's +Y is down; MouseAxis's is up.
               return static_cast<float>(-state.GetCursorDelta().y);
            case MouseAxis::ScrollX:
               return static_cast<float>(state.GetHorizontalScroll());
            case MouseAxis::ScrollY:
               return static_cast<float>(state.GetVerticalScroll());
            case MouseAxis::Count:
               break;
         }
         return 0.0f;
      }
      // Gamepads are polled, so a button is never seen pressed without being down.
      float operator()(const GamepadButton button) const {
         return IsDownOver(period, state.IsGamepadButtonDown(gamepad, button), state.IsGamepadButtonPressed(gamepad, button)) ? 1.0f : 0.0f;
      }
      float operator()(const GamepadAxis axis) const {
         return state.GetGamepadAxis(gamepad, axis);
      }
   };
   return std::visit(Reader{state, gamepad, period}, source);
}


// Whether the control was held at the end of the last frame, let go of during this one and
// pressed again. Only keys and mouse buttons report enough to tell.
bool
IsPressedAgain(const InputState& state, const InputSource& source) {
   if (const Key* key = std::get_if<Key>(&source)) {
      return state.WasKeyDown(*key) && state.IsKeyPressed(*key);
   }
   if (const MouseButton* button = std::get_if<MouseButton>(&source)) {
      return state.WasMouseButtonDown(*button) && state.IsMouseButtonPressed(*button);
   }
   return false;
}


// Removes the dead zone from a magnitude in [0, 1], and stretches what is left to fill [0, 1]
// again: deadZone maps to 0 and 1 stays 1, so the output rises smoothly from the dead zone's
// edge.
float
RemoveDeadZone(const float magnitude, const float deadZone) {
   if (magnitude <= deadZone) {
      return 0.0f;
   }
   if (deadZone >= 1.0f) {
      return 0.0f;
   }
   return (magnitude - deadZone) / (1.0f - deadZone);
}


// Mouse movement and scrolling are amounts per frame; every other control reads a level, which
// Delta actions treat as a rate.
bool
IsAmount(const InputSource& source) {
   return std::holds_alternative<MouseAxis>(source);
}


// The radial dead zone of an Axis2D: limits (x, y) to length 1, then shortens it by the dead
// zone without turning it.
rtm::float2f
ApplyRadialDeadZone(const float x, const float y, const float deadZone) {
   const float length = std::sqrt(x * x + y * y);
   if (length == 0.0f) {
      return {0.0f, 0.0f};
   }
   const float newLength = RemoveDeadZone(std::min(length, 1.0f), deadZone);
   const float factor = newLength / length;
   return {x * factor, y * factor};
}


float
ApplyDeadZone(const float value, const float deadZone) {
   const float clamped = std::clamp(value, -1.0f, 1.0f);
   return std::copysign(RemoveDeadZone(std::abs(clamped), deadZone), clamped);
}


rtm::float2f
EvaluateButton(const InputState& state, const InputAction& action, const uint32_t gamepad, const ReadPeriod period) {
   float value = 0.0f;
   for (const InputBinding& binding : action.bindings) {
      value = std::max(value, ReadSource(state, binding.source, gamepad, period) * binding.scale);
   }
   return {std::clamp(value, 0.0f, 1.0f), 0.0f};
}


rtm::float2f
EvaluateAxis(const InputState& state, const InputAction& action, const uint32_t gamepad, const ReadPeriod period) {
   float value = 0.0f;
   for (const InputBinding& binding : action.bindings) {
      value += ReadSource(state, binding.source, gamepad, period) * binding.scale;
   }
   return {ApplyDeadZone(value, action.deadZone), 0.0f};
}


// The sum of the bindings is limited to length 1, so that W and D together move diagonally at
// the same speed as W alone, rather than about 1.41 times as fast. The dead zone then shortens
// the vector without turning it.
rtm::float2f
EvaluateAxis2D(const InputState& state, const InputAction& action, const uint32_t gamepad, const ReadPeriod period) {
   float x = 0.0f;
   float y = 0.0f;
   for (const InputBinding& binding : action.bindings) {
      const float value = ReadSource(state, binding.source, gamepad, period) * binding.scale;
      (binding.component == InputAxisComponent::X ? x : y) += value;
   }
   return ApplyRadialDeadZone(x, y, action.deadZone);
}


// The amount bindings are added as they are; the rate bindings are added, shortened by the dead
// zone, and multiplied by the frame's length (see "Delta actions" in InputMap.h).
//
// A rate binding's scale is a speed, so the dead zone cannot be judged on the scaled sum: a
// stick at 0.1 with a speed of 3 would sum to 0.3, outside a dead zone of 0.2. It is judged on
// the controls' own values instead (the "level", added with each scale's sign but not its size),
// and the scaled rate is shortened by the same factor. Limiting the level to length 1 also keeps
// two keys held together from turning faster than one.
rtm::float2f
EvaluateDelta(const InputState& state, const InputAction& action, const uint32_t gamepad, const ReadPeriod period, const float deltaTime) {
   const bool isTwoDimensional = action.type == InputActionType::Delta2D;
   rtm::float2f amount = {0.0f, 0.0f};
   rtm::float2f rate = {0.0f, 0.0f};
   rtm::float2f level = {0.0f, 0.0f};
   for (const InputBinding& binding : action.bindings) {
      const float value = ReadSource(state, binding.source, gamepad, period);
      const bool isY = isTwoDimensional && binding.component == InputAxisComponent::Y;
      if (IsAmount(binding.source)) {
         (isY ? amount.y : amount.x) += value * binding.scale;
      } else {
         (isY ? rate.y : rate.x) += value * binding.scale;
         (isY ? level.y : level.x) += std::copysign(value, binding.scale);
      }
   }
   const float levelLength = std::sqrt(level.x * level.x + level.y * level.y);
   const float factor = levelLength > 0.0f ? RemoveDeadZone(std::min(levelLength, 1.0f), action.deadZone) / levelLength : 0.0f;
   return {amount.x + rate.x * factor * deltaTime, amount.y + rate.y * factor * deltaTime};
}


float
GetMagnitude(const rtm::float2f value) {
   return std::sqrt(value.x * value.x + value.y * value.y);
}


rtm::float2f
Evaluate(const InputState& state, const InputAction& action, const uint32_t gamepad, const ReadPeriod period, const float deltaTime) {
   switch (action.type) {
      case InputActionType::Button:
         return EvaluateButton(state, action, gamepad, period);
      case InputActionType::Axis:
         return EvaluateAxis(state, action, gamepad, period);
      case InputActionType::Axis2D:
         return EvaluateAxis2D(state, action, gamepad, period);
      case InputActionType::Delta:
      case InputActionType::Delta2D:
         return EvaluateDelta(state, action, gamepad, period, deltaTime);
   }
   return {0.0f, 0.0f};
}

}


size_t
InputMap::NameHash::operator()(const std::string_view name) const {
   return std::hash<std::string_view>{}(name);
}


InputMap::InputMap(std::vector<InputAction> actions)
: m_Actions(std::move(actions))
, m_States(m_Actions.size()) {
   for (size_t i = 0; i < m_Actions.size(); ++i) {
      const std::string& name = m_Actions[i].name;
      if (name.empty()) {
         throw std::invalid_argument("An input action has no name");
      }
      if (!m_Indices.emplace(name, i).second) {
         throw std::invalid_argument(std::format("There are two input actions named '{}'", name));
      }
   }
}


// An action is pressed when it is down now and has been up since it was last seen down. That is
// so if any of these holds:
//
//  - It read as up last frame.
//  - It ended the last frame up, though a tap made it read as down.
//  - It ended the last frame down, but the control holding it was let go of and pressed again
//    during this one, with nothing else holding the action meanwhile. One control taking over
//    from another is not a press: which came first within the frame is not known.
void
InputMap::Update(const InputState& state, const float deltaTime, const uint32_t gamepad) {
   for (size_t i = 0; i < m_Actions.size(); ++i) {
      const InputAction& action = m_Actions[i];
      ActionState& actionState = m_States[i];
      const auto isDownOver = [&](const ReadPeriod period) {
         return GetMagnitude(Evaluate(state, action, gamepad, period, deltaTime)) >= s_PressThreshold;
      };
      const bool isPressedAgain = std::ranges::any_of(action.bindings, [&](const InputBinding& binding) {
         return IsPressedAgain(state, binding.source);
      });
      const bool wasUp = !actionState.isDown || !actionState.isDownAtEnd || (isPressedAgain && !isDownOver(ReadPeriod::Whole));

      actionState.value = Evaluate(state, action, gamepad, ReadPeriod::Any, deltaTime);
      actionState.wasDown = actionState.isDown;
      actionState.isDown = GetMagnitude(actionState.value) >= s_PressThreshold;
      actionState.isPressed = actionState.isDown && wasUp;
      actionState.isDownAtEnd = isDownOver(ReadPeriod::End);
   }
}


void
InputMap::Resume(const InputState& state, const float deltaTime, const uint32_t gamepad) {
   Update(state, deltaTime, gamepad);
   for (ActionState& actionState : m_States) {
      actionState.wasDown = actionState.isDown;
      actionState.isPressed = false;
   }
}


bool
InputMap::IsDown(const std::string_view action) const {
   const ActionState* state = Find(action);
   return state && state->isDown;
}


bool
InputMap::IsPressed(const std::string_view action) const {
   const ActionState* state = Find(action);
   return state && state->isPressed;
}


bool
InputMap::IsReleased(const std::string_view action) const {
   const ActionState* state = Find(action);
   return state && !state->isDown && state->wasDown;
}


float
InputMap::GetAxis(const std::string_view action) const {
   const ActionState* state = Find(action);
   return state ? state->value.x : 0.0f;
}


rtm::float2f
InputMap::GetAxis2D(const std::string_view action) const {
   const ActionState* state = Find(action);
   return state ? state->value : rtm::float2f{0.0f, 0.0f};
}


std::span<const InputAction>
InputMap::GetActions() const {
   return m_Actions;
}


rtm::float2f
InputMap::GetValue(const size_t index) const {
   return m_States.at(index).value;
}


const InputMap::ActionState*
InputMap::Find(const std::string_view action) const {
   if (const auto it = m_Indices.find(action); it != m_Indices.end()) {
      return &m_States[it->second];
   }
   if (m_ReportedUnknownActions.emplace(action).second) {
      PKZL_CORE_LOG_WARN("There is no input action named '{}'", action);
   }
   return nullptr;
}


float
ReadInputSource(const InputState& state, const InputSource& source, const uint32_t gamepad) {
   return ReadSource(state, source, gamepad, ReadPeriod::Any);
}


std::string_view
GetName(const InputActionType type) {
   switch (type) {
      case InputActionType::Button:
         return "Button";
      case InputActionType::Axis:
         return "Axis";
      case InputActionType::Axis2D:
         return "Axis2D";
      case InputActionType::Delta:
         return "Delta";
      case InputActionType::Delta2D:
         return "Delta2D";
   }
   return {};
}


bool
IsTwoDimensional(const InputActionType type) {
   return type == InputActionType::Axis2D || type == InputActionType::Delta2D;
}


std::string_view
GetName(const InputAxisComponent component) {
   return component == InputAxisComponent::X ? "X" : "Y";
}


std::optional<InputActionType>
ParseInputActionType(const std::string_view name) {
   for (const InputActionType type : {InputActionType::Button, InputActionType::Axis, InputActionType::Axis2D, InputActionType::Delta, InputActionType::Delta2D}) {
      if (GetName(type) == name) {
         return type;
      }
   }
   return std::nullopt;
}


std::optional<InputAxisComponent>
ParseInputAxisComponent(const std::string_view name) {
   if (name == "X") {
      return InputAxisComponent::X;
   }
   if (name == "Y") {
      return InputAxisComponent::Y;
   }
   return std::nullopt;
}

}
