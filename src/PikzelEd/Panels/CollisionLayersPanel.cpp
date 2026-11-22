#include "PikzelEd/Panels/CollisionLayersPanel.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cfloat>
#include <format>
#include <string>
#include <utility>

namespace Pikzel {

CollisionLayersPanel::CollisionLayersPanel(ChangeFunction onChange)
: Panel("Collision Layers", PKZL_ICON_STACK)
, m_OnChange(std::move(onChange)) {
   SetOpenByDefault(false);
}


void
CollisionLayersPanel::OnImGui(EditorContext& context) {
   if (!m_IsTyping) {
      m_Editing = context.collisionLayers;
   }
   ImGui::TextWrapped("Which layers collide. Saved to the project's settings as they are changed.");
   ImGui::Spacing();

   bool isChanged = DrawNames(m_Editing);
   ImGui::Spacing();
   ImGui::SeparatorText("Collides With");
   isChanged |= DrawMatrix(m_Editing);

   if (isChanged) {
      m_OnChange(m_Editing);
   }
}


bool
CollisionLayersPanel::DrawNames(CollisionLayers& layers) {
   bool isCommitted = false;
   bool isTyping = false;
   for (uint32_t layer = 0; layer < layers.GetLayerCount(); ++layer) {
      const ScopedId id(static_cast<int>(layer));
      ImGui::AlignTextToFramePadding();
      ImGui::TextDisabled("%2u", layer);
      ImGui::SameLine();
      ImGui::SetNextItemWidth(-FLT_MIN);
      std::string& name = layers.names[layer];
      const std::string before = name;
      Widgets::TextValue("##Name", name);
      isTyping |= ImGui::IsItemActive();
      if (ImGui::IsItemDeactivatedAfterEdit()) {
         // Names must be unique and not empty, or the settings file could not be read back.
         const bool isDuplicate = std::ranges::count(layers.names, name) > 1;
         if (name.empty() || isDuplicate) {
            name = std::format("Layer {}", layer);
            while (std::ranges::count(layers.names, name) > 1) {
               name += "'";
            }
         }
         isCommitted = true;
      }
   }
   m_IsTyping = isTyping;

   const bool canAdd = layers.GetLayerCount() < MaxCollisionLayers;
   ImGui::BeginDisabled(!canAdd);
   if (ImGui::Button(PKZL_ICON_PLUS " Add Layer")) {
      std::string name = std::format("Layer {}", layers.GetLayerCount());
      while (layers.Find(name)) {
         name += "'";
      }
      layers.AddLayer(std::move(name));
      isCommitted = true;
   }
   ImGui::EndDisabled();
   ImGui::SameLine();
   // Only the last layer can be removed: removing one in the middle would renumber those after
   // it, and every collider saved on them would change layer.
   ImGui::BeginDisabled(layers.GetLayerCount() <= 1);
   if (ImGui::Button(PKZL_ICON_MINUS " Remove Last Layer")) {
      layers.RemoveLastLayer();
      isCommitted = true;
   }
   ImGui::EndDisabled();
   if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("Colliders on a removed layer act as if on Default.");
   }
   return isCommitted;
}


bool
CollisionLayersPanel::DrawMatrix(CollisionLayers& layers) {
   bool isChanged = false;
   const uint32_t count = layers.GetLayerCount();
   // One row per layer, with a box for each layer up to and including itself: the lower
   // triangle of the matrix, which says everything as the matrix is symmetric.
   const ImGuiTableFlags flags = ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollX | ImGuiTableFlags_HighlightHoveredColumn;
   if (!ImGui::BeginTable("Matrix", static_cast<int>(count) + 1, flags)) {
      return false;
   }
   ImGui::TableSetupColumn("", ImGuiTableColumnFlags_NoHide);
   for (uint32_t column = 0; column < count; ++column) {
      ImGui::TableSetupColumn(layers.names[column].c_str(), ImGuiTableColumnFlags_AngledHeader);
   }
   ImGui::TableAngledHeadersRow();
   ImGui::TableHeadersRow();
   for (uint32_t row = 0; row < count; ++row) {
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      ImGui::TextUnformatted(layers.names[row].c_str());
      for (uint32_t column = 0; column <= row; ++column) {
         ImGui::TableNextColumn();
         const ScopedId id(static_cast<int>(row * MaxCollisionLayers + column));
         bool isColliding = layers.DoCollide(row, column);
         if (ImGui::Checkbox("##Collides", &isColliding)) {
            layers.SetCollides(row, column, isColliding);
            isChanged = true;
         }
         if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s and %s", layers.names[row].c_str(), layers.names[column].c_str());
         }
      }
   }
   ImGui::EndTable();
   return isChanged;
}

}
