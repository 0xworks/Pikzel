#include "PikzelEd/HistoryControls.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/LogicalPixels.h"
#include "PikzelImGui/Scoped.h"

#include <imgui.h>

#include <format>

namespace Pikzel {

HistoryAction
DrawHistoryButtons(const bool canUndo, const std::string_view undoDescription, const bool canRedo, const std::string_view redoDescription) {
   HistoryAction action = HistoryAction::None;
   {
      const ScopedDisabled disabled(!canUndo);
      if (ImGui::Button(PKZL_ICON_ARROW_U_UP_LEFT "##Undo")) {
         action = HistoryAction::Undo;
      }
   }
   ImGui::SetItemTooltip("%s", canUndo ? std::format("Undo {} (Ctrl+Z)", undoDescription).c_str() : "Nothing to undo.");
   ImGui::SameLine(0.0f, 2_lp);
   {
      const ScopedDisabled disabled(!canRedo);
      if (ImGui::Button(PKZL_ICON_ARROW_U_UP_RIGHT "##Redo")) {
         action = HistoryAction::Redo;
      }
   }
   ImGui::SetItemTooltip("%s", canRedo ? std::format("Redo {} (Ctrl+Y)", redoDescription).c_str() : "Nothing to redo.");
   return action;
}


HistoryAction
ReadHistoryShortcuts() {
   if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Z, ImGuiInputFlags_Repeat)) {
      return HistoryAction::Undo;
   }
   if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Y, ImGuiInputFlags_Repeat) || ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z, ImGuiInputFlags_Repeat)) {
      return HistoryAction::Redo;
   }
   return HistoryAction::None;
}

}
