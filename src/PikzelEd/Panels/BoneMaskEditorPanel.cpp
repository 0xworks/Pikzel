#include "PikzelEd/Panels/BoneMaskEditorPanel.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Core/Log.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelEd/FileChangeControls.h"
#include "PikzelEd/HistoryControls.h"
#include "PikzelImGui/AssetDragDrop.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"
#include "PikzelImGui/Widgets.h"

#include <imgui.h>

#include <algorithm>
#include <cstddef>
#include <exception>
#include <format>
#include <map>
#include <optional>
#include <string_view>
#include <utility>

namespace Pikzel {

namespace {

// Names an edit to a mask from what changed: its skeleton, or the weight of one joint, or several.
std::string
DescribeMaskEdit(const BoneMaskSource& before, const BoneMaskSource& after) {
   if (before.skeleton != after.skeleton) {
      return "Change Skeleton";
   }
   std::optional<std::string_view> changed;
   const auto note = [&](const std::string_view joint) {
      if (changed && *changed != joint) {
         changed = std::string_view();
      } else if (!changed) {
         changed = joint;
      }
   };
   for (const auto& [joint, weight] : before.mask.weights) {
      const auto found = after.mask.weights.find(joint);
      if (found == after.mask.weights.end() || found->second != weight) {
         note(joint);
      }
   }
   for (const auto& [joint, weight] : after.mask.weights) {
      if (!before.mask.weights.contains(joint)) {
         note(joint);
      }
   }
   if (changed && !changed->empty()) {
      return std::format("Set {} Weight", *changed);
   }
   return "Set Weights";
}

}


BoneMaskEditorPanel::BoneMaskEditorPanel(AssetDatabase& database, Toasts& toasts, CompileCallback onCompile)
: AssetFileEditorPanel("bone mask", "Bone Mask", PKZL_ICON_CIRCLE_HALF, ImGuiWindowFlags_None, database, toasts, std::move(onCompile)) {
   // Opened by choosing a mask to edit.
   SetOpenByDefault(false);
}


void
BoneMaskEditorPanel::Open(const AssetId source) {
   if (source != m_Source) {
      LeaveAsset([this, source] {
         m_Source = source;
         Load();
      });
   }
   SetOpen(true);
   ImGui::SetWindowFocus(GetTitle().c_str());
}


void
BoneMaskEditorPanel::InvalidateAssets(std::span<const AssetId>) {
   m_AreJointsLoaded = false;
}


void
BoneMaskEditorPanel::Load() {
   m_Saved = {};
   LoadFile([this](const std::string& text) {
      m_Saved = ParseBoneMaskSource(text);
   });
   m_Edited = m_Saved;
   m_History.Reset(m_Edited);
   m_EditDescription.clear();
}


// An undo step, rather than a new history, as in GraphPanel::ReplaceGraph.
std::function<void()>
BoneMaskEditorPanel::PrepareReload(const std::string& text) {
   return [this, source = ParseBoneMaskSource(text)] {
      m_Saved = source;
      m_Edited = source;
      m_EditDescription.clear();
      m_History.Record("Reload File", m_Edited);
   };
}


// Saving changes the mask's file, which the asset browser lists, so Apply only notes that it
// was asked for, and it is done once the panel has been drawn.
void
BoneMaskEditorPanel::OnImGui(EditorContext&) {
   DrawUnappliedEditsPopup();
   DrawFileQuestion();
   if (m_Source.IsNull()) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextWrapped("Double-click a bone mask (.pkmask) in the asset browser to edit it here, or start one with New Bone Mask on a skeleton's menu.");
      return;
   }
   if (!m_Error.empty()) {
      const ScopedColor color(ImGuiCol_Text, Theme::Error);
      ImGui::TextWrapped("%s", m_Error.c_str());
      return;
   }

   DrawHeader();
   DrawFileChangeNotice(m_File);
   if (ImGui::BeginChild("Weights")) {
      DrawWeights();
   }
   ImGui::EndChild();
   RecordEdit();
   OnHistoryAction(ReadHistoryShortcuts());

   if (std::exchange(m_IsApplyRequested, false)) {
      Apply();
   }
}


// As in the ragdoll editor (see RagdollEditorPanel::RecordEdit): once nothing is held, a mask
// that differs from the history's current step becomes a step, so a dragged weight is one step.
void
BoneMaskEditorPanel::RecordEdit() {
   if (ImGui::IsAnyItemActive() || m_Edited == m_History.GetCurrent()) {
      return;
   }
   std::string description = std::exchange(m_EditDescription, {});
   if (description.empty()) {
      description = DescribeMaskEdit(m_History.GetCurrent(), m_Edited);
   }
   m_History.Record(std::move(description), m_Edited);
}


void
BoneMaskEditorPanel::Undo() {
   if (m_History.CanUndo() && !ImGui::IsAnyItemActive()) {
      m_Edited = m_History.Undo();
   }
}


void
BoneMaskEditorPanel::Redo() {
   if (m_History.CanRedo() && !ImGui::IsAnyItemActive()) {
      m_Edited = m_History.Redo();
   }
}


void
BoneMaskEditorPanel::OnHistoryAction(const HistoryAction action) {
   if (action == HistoryAction::Undo) {
      Undo();
   } else if (action == HistoryAction::Redo) {
      Redo();
   }
}


void
BoneMaskEditorPanel::DrawHeader() {
   ImGui::AlignTextToFramePadding();
   ImGui::TextUnformatted(m_Name.c_str());
   ImGui::SameLine();
   OnHistoryAction(DrawHistoryButtons(m_History));
   if (HasUnappliedEdits()) {
      ImGui::SameLine();
      const bool isBeingCompiled = m_Database.IsCompiling(m_Source);
      {
         const ScopedDisabled disabled(isBeingCompiled);
         if (ImGui::Button(PKZL_ICON_CHECK " Apply")) {
            m_IsApplyRequested = true;
         }
      }
      ImGui::SetItemTooltip(isBeingCompiled ? "The mask is being compiled. It can be applied once that is done." : "Save the mask to its file, and compile it.");
      ImGui::SameLine();
      if (ImGui::Button(PKZL_ICON_ARROW_COUNTER_CLOCKWISE " Revert")) {
         m_Edited = m_Saved;
         m_EditDescription = "Revert";
      }
      ImGui::SetItemTooltip("Go back to the saved mask. Undo brings the edits back.");
      ImGui::SameLine();
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      ImGui::TextUnformatted("Not applied");
   }

   if (const PropertyTable table("Mask"); table) {
      const AssetInfo* skeleton = m_Edited.skeleton.IsNull() ? nullptr : m_Database.FindAsset(m_Edited.skeleton);
      Widgets::SetNextRowTooltip("The skeleton whose joints are listed to give weights to. Drag a skeleton here from the asset browser to change it. The mask names its joints, so it works on any skeleton with joints of the same names.");
      Widgets::Text("Skeleton", m_Edited.skeleton.IsNull() ? "None (drag one here)" : skeleton != nullptr ? skeleton->name
                                                                                                          : std::format("Missing {}", m_Edited.skeleton));
      if (ImGui::BeginDragDropTarget()) {
         if (const std::optional<AssetId> dropped = AcceptAssetDrop(m_Database, AssetType::Skeleton)) {
            m_Edited.skeleton = *dropped;
         }
         ImGui::EndDragDropTarget();
      }
   }
}


void
BoneMaskEditorPanel::LoadJoints(const AssetId skeleton) {
   if (m_AreJointsLoaded && m_JointsSkeleton == skeleton) {
      return;
   }
   m_JointsSkeleton = skeleton;
   m_AreJointsLoaded = true;
   m_Joints.clear();
   if (skeleton.IsNull()) {
      return;
   }
   try {
      const SkeletonAsset skeletonAsset = ReadAssetFile<SkeletonAsset>(m_Database.GetCompiledDirectory(), skeleton);
      const Skeleton& joints = skeletonAsset.skeleton;
      for (uint32_t joint = 0; joint < joints.GetJointCount(); ++joint) {
         const uint16_t parent = joints.GetParents()[joint];
         // Parents come before their children, so a parent's depth is already known.
         const bool isRoot = parent == NoParent;
         m_Joints.push_back({.name = joints.GetJointNames()[joint], .depth = isRoot ? 0 : m_Joints[parent].depth + 1, .parent = isRoot ? -1 : static_cast<int32_t>(parent)});
      }
   } catch (const std::exception& e) {
      PKZL_LOG_WARN("Cannot list the joints of skeleton {}: {}", skeleton, e.what());
   }
}


// The skeleton's joints as a tree, each with its weight. A joint with no weight is left out of
// the mask altogether, so the file lists only the joints the mask covers. Most masks cover whole
// branches (an arm, the upper body), so each joint's menu sets its whole branch at once.
void
BoneMaskEditorPanel::DrawWeights() {
   LoadJoints(m_Edited.skeleton);
   std::map<std::string, float, std::less<>>& weights = m_Edited.mask.weights;
   if (m_Joints.empty()) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextWrapped("Choose a skeleton, by dragging one onto Skeleton above from a model in the asset browser, to give its joints weights.");
      return;
   }

   const auto setWeight = [&](const std::string& joint, const float weight) {
      if (weight > 0.0f) {
         weights[joint] = std::min(weight, 1.0f);
      } else {
         weights.erase(joint);
      }
   };
   // Sets a joint's weight, and every joint's below it. Parents come before their children, so
   // one pass from the joint finds every joint whose parent is in the branch.
   const auto setBranch = [&](const std::size_t root, const float weight) {
      std::vector<bool> isInBranch(m_Joints.size(), false);
      for (std::size_t joint = root; joint < m_Joints.size(); ++joint) {
         const int32_t parent = m_Joints[joint].parent;
         isInBranch[joint] = joint == root || (parent >= 0 && isInBranch[static_cast<std::size_t>(parent)]);
         if (isInBranch[joint]) {
            setWeight(m_Joints[joint].name, weight);
         }
      }
   };

   if (ImGui::Button("Clear")) {
      weights.clear();
      m_EditDescription = "Clear Weights";
   }
   ImGui::SetItemTooltip("Give every joint a weight of 0.");
   ImGui::SameLine();
   if (ImGui::Button("All")) {
      for (std::size_t joint = 0; joint < m_Joints.size(); ++joint) {
         if (m_Joints[joint].parent < 0) {
            setBranch(joint, 1.0f);
         }
      }
      m_EditDescription = "Set All Weights";
   }
   ImGui::SetItemTooltip("Give every joint a weight of 1.");
   ImGui::SameLine();
   ImGui::TextDisabled("Right-click a joint to set its whole branch.");

   if (ImGui::BeginTable("MaskWeights", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp)) {
      ImGui::TableSetupColumn("Joint", ImGuiTableColumnFlags_WidthStretch, 0.6f);
      ImGui::TableSetupColumn("Weight", ImGuiTableColumnFlags_WidthStretch, 0.4f);
      for (std::size_t joint = 0; joint < m_Joints.size(); ++joint) {
         const MaskJoint& maskJoint = m_Joints[joint];
         const ScopedId id(static_cast<int>(joint));
         const auto found = weights.find(maskJoint.name);
         float weight = found != weights.end() ? found->second : 0.0f;

         ImGui::TableNextRow();
         ImGui::TableNextColumn();
         ImGui::AlignTextToFramePadding();
         {
            const ScopedColor color(ImGuiCol_Text, weight > 0.0f ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : Theme::TextMuted);
            ImGui::Text("%*s%s", static_cast<int>(maskJoint.depth * 2), "", maskJoint.name.c_str());
         }
         if (ImGui::BeginPopupContextItem("JointMenu")) {
            if (ImGui::MenuItem("Set Branch to 1")) {
               setBranch(joint, 1.0f);
               m_EditDescription = std::format("Set {} Branch", maskJoint.name);
            }
            if (ImGui::MenuItem("Set Branch to 0")) {
               setBranch(joint, 0.0f);
               m_EditDescription = std::format("Set {} Branch", maskJoint.name);
            }
            if (ImGui::MenuItem("Set Branch to This Weight", nullptr, false, weight > 0.0f)) {
               setBranch(joint, weight);
               m_EditDescription = std::format("Set {} Branch", maskJoint.name);
            }
            ImGui::EndPopup();
         }

         ImGui::TableNextColumn();
         ImGui::SetNextItemWidth(-FLT_MIN);
         if (Widgets::FloatValue("##Weight", weight, {.speed = 0.005f, .min = 0.0f, .max = 1.0f, .format = "%.2f"})) {
            setWeight(maskJoint.name, weight);
         }
      }
      ImGui::EndTable();
   }

   const std::size_t unknownCount = std::ranges::count_if(weights, [&](const auto& weight) {
      return !std::ranges::contains(m_Joints, weight.first, &MaskJoint::name);
   });
   if (unknownCount > 0) {
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      ImGui::TextWrapped("%zu weighted joint%s not in this skeleton, kept as they are.", unknownCount, unknownCount == 1 ? " is" : "s are");
   }
}


bool
BoneMaskEditorPanel::HasEdits() const {
   return m_Edited != m_Saved;
}


std::string
BoneMaskEditorPanel::WriteEdits() const {
   return WriteBoneMaskSource(m_Edited);
}


void
BoneMaskEditorPanel::MarkApplied() {
   m_Saved = m_Edited;
}

}
