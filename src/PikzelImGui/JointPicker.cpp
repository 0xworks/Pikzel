#include "PikzelImGui/JointPicker.h"
#include "Pikzel/Animation/Skeleton.h"
#include "PikzelImGui/LogicalPixels.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cstddef>

namespace Pikzel {

namespace {

bool ContainsCaseless(const std::string_view text, const std::string_view search) {
   const auto match = std::ranges::search(text, search, [](const char a, const char b) {
      return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
   });
   return search.empty() || !match.empty();
}

}


std::vector<JointListEntry> MakeJointList(const Skeleton& skeleton) {
   std::vector<JointListEntry> joints;
   joints.reserve(skeleton.GetJointCount());
   for (uint32_t joint = 0; joint < skeleton.GetJointCount(); ++joint) {
      // Parents come before their children, so a parent's depth is already known.
      const uint16_t parent = skeleton.GetParents()[joint];
      joints.push_back({.name = skeleton.GetJointNames()[joint], .depth = parent == NoParent ? 0 : joints[parent].depth + 1});
   }
   return joints;
}


std::optional<std::string> DrawJointList(const std::span<const JointListEntry> joints, std::string& search, const std::string& current) {
   if (ImGui::IsWindowAppearing()) {
      search.clear();
      ImGui::SetKeyboardFocusHere();
   }
   ImGui::SetNextItemWidth(-FLT_MIN);
   const bool isEntered = ImGui::InputTextWithHint("##Search", "Search joints", &search, ImGuiInputTextFlags_EnterReturnsTrue);

   std::optional<std::string> chosen;
   const JointListEntry* first = nullptr;
   const float rowHeight = ImGui::GetTextLineHeightWithSpacing();
   const float height = std::min(static_cast<float>(joints.size() + 1) * rowHeight + ImGui::GetStyle().WindowPadding.y * 2.0f, 320.0_lp);
   if (ImGui::BeginChild("Joints", ImVec2(240.0_lp, height))) {
      if (search.empty() && ImGui::Selectable("None", current.empty())) {
         chosen = std::string();
      }
      const float indent = ImGui::GetStyle().IndentSpacing * 0.5f;
      for (std::size_t i = 0; i < joints.size(); ++i) {
         const JointListEntry& joint = joints[i];
         if (!search.empty() && !ContainsCaseless(joint.name, search)) {
            continue;
         }
         if (first == nullptr) {
            first = &joint;
         }
         const ScopedId jointId(static_cast<int>(i));
         if (search.empty()) {
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent * static_cast<float>(joint.depth));
         }
         const bool isCurrent = joint.name == current;
         if (ImGui::Selectable(joint.name.c_str(), isCurrent)) {
            chosen = joint.name;
         }
         if (isCurrent && ImGui::IsWindowAppearing()) {
            ImGui::SetScrollHereY();
         }
      }
   }
   ImGui::EndChild();
   if (isEntered && first != nullptr) {
      chosen = first->name;
   }
   return chosen;
}


EditResult JointCombo(std::string& joint, const std::span<const JointListEntry> joints, std::string& search, const std::string_view unknownTooltip) {
   ImGui::SetNextItemWidth(-FLT_MIN);
   const bool isKnown = joint.empty() || std::ranges::contains(joints, joint, &JointListEntry::name);
   EditResult result;
   bool isOpen = false;
   {
      const ScopedColor color(ImGuiCol_Text, isKnown ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : Theme::Warning);
      isOpen = ImGui::BeginCombo("##Joint", joint.empty() ? "None" : joint.c_str(), ImGuiComboFlags_HeightLargest);
   }
   if (!isKnown && !isOpen && !unknownTooltip.empty()) {
      ImGui::SetItemTooltip("%.*s", static_cast<int>(unknownTooltip.size()), unknownTooltip.data());
   }
   if (isOpen) {
      if (const std::optional<std::string> chosen = DrawJointList(joints, search, joint)) {
         joint = *chosen;
         result = {.isChanged = true, .isStarted = true, .isFinished = true};
         ImGui::CloseCurrentPopup();
      }
      ImGui::EndCombo();
   }
   return result;
}

}
