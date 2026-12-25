#include "PikzelEd/Panels/InputPanel.h"
#include "Pikzel/Asset/ProjectSettings.h"
#include "Pikzel/Input/InputCodes.h"
#include "Pikzel/Input/InputMap.h"
#include "Pikzel/Input/InputState.h"
#include "Pikzel/Scene/World.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"
#include "PikzelImGui/Widgets.h"

#include <imgui.h>

#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <type_traits>
#include <variant>

namespace Pikzel {

namespace {

std::string
GetSourceLabel(const InputSource& source) {
   return std::visit(
      []<typename Code>(const Code code) {
         if constexpr (std::is_same_v<Code, Key>) {
            return std::string(GetName(code));
         } else if constexpr (std::is_same_v<Code, MouseButton> || std::is_same_v<Code, MouseAxis>) {
            return std::format("Mouse {}", GetName(code));
         } else {
            return std::format("Pad {}", GetName(code));
         }
      },
      source
   );
}


std::string
GetBindingLabel(const InputBinding& binding, const InputActionType type) {
   std::string label = GetSourceLabel(binding.source);
   if (binding.scale != 1.0f) {
      label += std::format(" x{:g}", binding.scale);
   }
   if (IsTwoDimensional(type)) {
      label += std::format(" ({})", GetName(binding.component));
   }
   return label;
}


std::string
GetValueLabel(const InputActionType type, const rtm::float2f value) {
   switch (type) {
      case InputActionType::Button:
         return value.x >= 0.5f ? "Down" : "Up";
      case InputActionType::Axis:
         return std::format("{:+.2f}", value.x);
      case InputActionType::Axis2D:
         return std::format("{:+.2f}, {:+.2f}", value.x, value.y);
      case InputActionType::Delta:
         return std::format("{:+.4f}", value.x);
      case InputActionType::Delta2D:
         return std::format("{:+.4f}, {:+.4f}", value.x, value.y);
   }
   return {};
}

}


InputPanel::InputPanel(const World& world)
: Panel("Input", PKZL_ICON_GAME_CONTROLLER)
, m_World(world) {
   SetOpenByDefault(false);
}


void
InputPanel::OnImGui(EditorContext& context) {
   if (context.isInputCaptured) {
      ImGui::TextColored(Theme::Accent, "The game has the mouse and keyboard. Press Alt+M to take them back.");
   } else if (context.isPlaying) {
      ImGui::TextColored(Theme::TextMuted, "The editor has the input. Click in the viewport to give it to the game.");
   } else {
      ImGui::TextColored(Theme::TextMuted, "While the scene plays, click in the viewport to give the game the mouse and keyboard.");
   }
   ImGui::Spacing();

   if (Widgets::Section("Actions")) {
      DrawActions();
   }
   if (Widgets::Section("Devices")) {
      DrawDevices();
   }
}


void
InputPanel::DrawActions() {
   const InputMap& map = m_World.GetInputMap();
   if (map.GetActions().empty()) {
      ImGui::TextWrapped("The project has no input actions. They are listed under \"inputActions\" in %s, at the top of the project. See docs/Input.md.", std::string(ProjectSettingsFileName).c_str());
      return;
   }

   constexpr ImGuiTableFlags tableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp;
   if (!ImGui::BeginTable("Actions", 4, tableFlags)) {
      return;
   }
   ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthStretch, 1.0f);
   ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthStretch, 0.6f);
   ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 1.0f);
   ImGui::TableSetupColumn("Bindings", ImGuiTableColumnFlags_WidthStretch, 2.5f);
   ImGui::TableHeadersRow();

   const InputState& state = m_World.GetInput();
   const auto actions = map.GetActions();
   for (size_t i = 0; i < actions.size(); ++i) {
      const InputAction& action = actions[i];
      const rtm::float2f value = map.GetValue(i);
      const bool isActive = value.x != 0.0f || value.y != 0.0f;

      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      ImGui::TextUnformatted(action.name.c_str());
      ImGui::TableNextColumn();
      ImGui::TextColored(Theme::TextMuted, "%s", std::string(Pikzel::GetName(action.type)).c_str());
      ImGui::TableNextColumn();
      ImGui::TextColored(isActive ? Theme::Accent : Theme::Text, "%s", GetValueLabel(action.type, value).c_str());
      ImGui::TableNextColumn();
      // Bindings in a row, wrapping onto further lines when they do not fit.
      for (size_t j = 0; j < action.bindings.size(); ++j) {
         const InputBinding& binding = action.bindings[j];
         const std::string label = GetBindingLabel(binding, action.type);
         const bool isPushed = ReadInputSource(state, binding.source, 0) != 0.0f;
         if (j > 0) {
            const float width = ImGui::CalcTextSize(label.c_str()).x;
            ImGui::SameLine();
            if (ImGui::GetContentRegionAvail().x < width) {
               ImGui::NewLine();
            }
         }
         ImGui::TextColored(isPushed ? Theme::Accent : Theme::TextMuted, "%s", label.c_str());
      }
   }
   ImGui::EndTable();
}


void
InputPanel::DrawDevices() {
   const PropertyTable table("Devices");
   if (!table) {
      return;
   }
   const InputState& state = m_World.GetInput();

   std::string keys;
   for (size_t i = 0; i < KeyCount; ++i) {
      if (state.IsKeyDown(static_cast<Key>(i))) {
         keys += std::format("{}{}", keys.empty() ? "" : " ", Pikzel::GetName(static_cast<Key>(i)));
      }
   }
   for (size_t i = 0; i < MouseButtonCount; ++i) {
      if (state.IsMouseButtonDown(static_cast<MouseButton>(i))) {
         keys += std::format("{}Mouse {}", keys.empty() ? "" : " ", Pikzel::GetName(static_cast<MouseButton>(i)));
      }
   }
   Widgets::Text("Down", keys.empty() ? "Nothing" : keys);

   const CursorPosition cursor = state.GetCursorPosition();
   const CursorDelta delta = state.GetCursorDelta();
   Widgets::Text("Cursor", std::format("{:.0f}, {:.0f} (moved {:+.0f}, {:+.0f})", cursor.x, cursor.y, delta.x, delta.y));

   for (uint32_t gamepad = 0; gamepad < MaxGamepads; ++gamepad) {
      const std::string label = std::format("Gamepad {}", gamepad);
      if (!state.IsGamepadConnected(gamepad)) {
         Widgets::Text(label.c_str(), "Not connected");
         continue;
      }
      std::string buttons;
      for (size_t i = 0; i < GamepadButtonCount; ++i) {
         if (state.IsGamepadButtonDown(gamepad, static_cast<GamepadButton>(i))) {
            buttons += std::format(" {}", Pikzel::GetName(static_cast<GamepadButton>(i)));
         }
      }
      const auto axis = [&](const GamepadAxis a) {
         return state.GetGamepadAxis(gamepad, a);
      };
      Widgets::Text(label.c_str(), std::format("L {:+.2f} {:+.2f}  R {:+.2f} {:+.2f}  LT {:.2f}  RT {:.2f}{}", axis(GamepadAxis::LeftX), axis(GamepadAxis::LeftY), axis(GamepadAxis::RightX), axis(GamepadAxis::RightY), axis(GamepadAxis::LeftTrigger), axis(GamepadAxis::RightTrigger), buttons));
   }
}

}
