#include "Pikzel/Input/InputSerialization.h"

#include <format>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_set>
#include <variant>

namespace Pikzel {

namespace {

// The JSON key each kind of control is saved under, in the order of InputSource's alternatives.
constexpr std::string_view s_KeyField = "key";
constexpr std::string_view s_MouseButtonField = "mouseButton";
constexpr std::string_view s_MouseAxisField = "mouseAxis";
constexpr std::string_view s_GamepadButtonField = "gamepadButton";
constexpr std::string_view s_GamepadAxisField = "gamepadAxis";


// The value of a field that must be present, or an error naming it. nlohmann's own at() would
// throw too, but without saying which action the field was missing from.
const Json&
RequireField(const Json& object, const std::string_view field, const std::string_view what) {
   const auto it = object.find(field);
   if (it == object.end()) {
      throw std::runtime_error(std::format("{} has no \"{}\"", what, field));
   }
   return *it;
}


Json
WriteBinding(const InputBinding& binding, const InputActionType type) {
   Json json = Json::object();
   std::visit(
      [&json]<typename Code>(const Code code) {
         if constexpr (std::is_same_v<Code, Key>) {
            json[s_KeyField] = GetName(code);
         } else if constexpr (std::is_same_v<Code, MouseButton>) {
            json[s_MouseButtonField] = GetName(code);
         } else if constexpr (std::is_same_v<Code, MouseAxis>) {
            json[s_MouseAxisField] = GetName(code);
         } else if constexpr (std::is_same_v<Code, GamepadButton>) {
            json[s_GamepadButtonField] = GetName(code);
         } else {
            json[s_GamepadAxisField] = GetName(code);
         }
      },
      binding.source
   );
   if (IsTwoDimensional(type)) {
      json["component"] = GetName(binding.component);
   }
   if (binding.scale != 1.0f) {
      json["scale"] = binding.scale;
   }
   return json;
}


// Parses the name in json's field with parse, or throws naming the field and the name.
template<typename Code>
Code
ParseCode(const Json& value, const std::string_view field, std::optional<Code> (*parse)(std::string_view), const std::string_view what) {
   const std::string& name = ReadString(value, std::format("{}.{}", what, field));
   const std::optional<Code> code = parse(name);
   if (!code) {
      throw std::runtime_error(std::format("{}.{} '{}' is not one the engine knows", what, field, name));
   }
   return *code;
}


InputBinding
ReadBinding(const Json& json, const InputActionType type, const std::string_view what) {
   RequireObject(json, what);
   InputBinding binding;

   int sourceCount = 0;
   if (const auto it = json.find(s_KeyField); it != json.end()) {
      binding.source = ParseCode<Key>(*it, s_KeyField, ParseKey, what);
      ++sourceCount;
   }
   if (const auto it = json.find(s_MouseButtonField); it != json.end()) {
      binding.source = ParseCode<MouseButton>(*it, s_MouseButtonField, ParseMouseButton, what);
      ++sourceCount;
   }
   if (const auto it = json.find(s_MouseAxisField); it != json.end()) {
      binding.source = ParseCode<MouseAxis>(*it, s_MouseAxisField, ParseMouseAxis, what);
      ++sourceCount;
   }
   if (const auto it = json.find(s_GamepadButtonField); it != json.end()) {
      binding.source = ParseCode<GamepadButton>(*it, s_GamepadButtonField, ParseGamepadButton, what);
      ++sourceCount;
   }
   if (const auto it = json.find(s_GamepadAxisField); it != json.end()) {
      binding.source = ParseCode<GamepadAxis>(*it, s_GamepadAxisField, ParseGamepadAxis, what);
      ++sourceCount;
   }
   if (sourceCount != 1) {
      throw std::runtime_error(std::format("{} must name exactly one of \"key\", \"mouseButton\", \"mouseAxis\", \"gamepadButton\" or \"gamepadAxis\"", what));
   }

   if (const auto it = json.find("scale"); it != json.end()) {
      binding.scale = ReadFloat(*it, std::format("{}.scale", what));
   }
   if (IsTwoDimensional(type)) {
      binding.component = ParseCode<InputAxisComponent>(RequireField(json, "component", what), "component", ParseInputAxisComponent, what);
   }
   return binding;
}

}


Json
WriteInputActions(const std::span<const InputAction> actions) {
   Json json = Json::array();
   for (const InputAction& action : actions) {
      Json actionJson = {
         {"name", action.name},
         {"type", GetName(action.type)},
      };
      if (action.type != InputActionType::Button) {
         actionJson["deadZone"] = action.deadZone;
      }
      Json bindings = Json::array();
      for (const InputBinding& binding : action.bindings) {
         bindings.push_back(WriteBinding(binding, action.type));
      }
      actionJson["bindings"] = std::move(bindings);
      json.push_back(std::move(actionJson));
   }
   return json;
}


std::vector<InputAction>
ReadInputActions(const Json& json) {
   if (!json.is_array()) {
      throw std::runtime_error("the input actions must be a list");
   }
   std::vector<InputAction> actions;
   actions.reserve(json.size());
   std::unordered_set<std::string> names;
   for (size_t i = 0; i < json.size(); ++i) {
      const Json& actionJson = json[i];
      const std::string position = std::format("input action {}", i + 1);
      RequireObject(actionJson, position);

      InputAction action;
      action.name = ReadString(RequireField(actionJson, "name", position), std::format("{}'s name", position));
      if (action.name.empty()) {
         throw std::runtime_error(std::format("{} has no name", position));
      }
      // Messages from here on name the action, which is easier to find in the file than its
      // position.
      const std::string what = std::format("input action '{}'", action.name);
      if (!names.insert(action.name).second) {
         throw std::runtime_error(std::format("there are two input actions named '{}'", action.name));
      }
      action.type = ParseCode<InputActionType>(RequireField(actionJson, "type", what), "type", ParseInputActionType, what);
      if (const auto it = actionJson.find("deadZone"); it != actionJson.end()) {
         action.deadZone = ReadFloat(*it, std::format("{}.deadZone", what));
      }
      if (const auto it = actionJson.find("bindings"); it != actionJson.end()) {
         if (!it->is_array()) {
            throw std::runtime_error(std::format("{}.bindings must be a list", what));
         }
         for (size_t j = 0; j < it->size(); ++j) {
            action.bindings.push_back(ReadBinding((*it)[j], action.type, std::format("{} binding {}", what, j + 1)));
         }
      }
      actions.push_back(std::move(action));
   }
   return actions;
}

}
