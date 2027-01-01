#include "PikzelEd/Panels/RagdollEditorPanel.h"
#include "Pikzel/Animation/Clip.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Physics/RagdollDefinition.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Scene/AnimationSystem.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/RagdollSystem.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelEd/AssetPreviewScene.h"
#include "PikzelEd/FileChangeControls.h"
#include "PikzelEd/HistoryControls.h"
#include "PikzelEd/PhysicsDebugLines.h"
#include "PikzelImGui/DuotoneIcons.h"
#include "PikzelImGui/AssetDragDrop.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/LogicalPixels.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"
#include "PikzelImGui/Widgets.h"

#include <imgui.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <format>
#include <numbers>
#include <ranges>
#include <utility>

namespace Pikzel {

namespace {

constexpr float DegreesPerRadian = 180.0f / std::numbers::pi_v<float>;

constexpr std::array<const char*, 3> s_ShapeTypes = {"Capsule", "Sphere", "Box"};
constexpr std::array<const char*, 2> s_JointTypes = {"Ball", "Hinge"};

constexpr const char* s_ShowRelaxedPoseTooltip = "Show the pose a limp body is pulled towards, in place of the rest pose. It follows edits to the relaxed rotations as they are made.\n\nThis is the target of the springs, not where the body comes to rest: gravity, friction and the joint limits decide that.";


rtm::quatf
ToQuat(const std::array<float, 4>& value) {
   return rtm::quat_set(value[0], value[1], value[2], value[3]);
}


std::array<float, 4>
ToArray(const rtm::quatf rotation) {
   return {rtm::quat_get_x(rotation), rtm::quat_get_y(rotation), rtm::quat_get_z(rotation), rtm::quat_get_w(rotation)};
}


// Makes a dragged axis a unit vector again, as a definition's axes must be. One dragged to nothing
// goes back to fallback.
void
Normalize(std::array<float, 3>& axis, const std::array<float, 3>& fallback) {
   const float length = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
   if (length < 1e-6f) {
      axis = fallback;
      return;
   }
   for (float& component : axis) {
      component /= length;
   }
}


std::optional<uint32_t>
FindBone(const RagdollDefinition& definition, const std::string_view joint) {
   const auto found = std::ranges::find(definition.bones, joint, &RagdollBone::joint);
   return found == definition.bones.end() ? std::nullopt : std::optional(static_cast<uint32_t>(found - definition.bones.begin()));
}


// How many bones are above the bone, for indenting the bone list.
uint32_t
GetBoneDepth(const RagdollDefinition& definition, uint32_t index) {
   uint32_t depth = 0;
   // Parents come first, so walking up always ends; the bound guards a definition being edited
   // into a cycle before CheckRagdollDefinition reports it.
   while (depth < definition.bones.size()) {
      const std::optional<uint32_t> parent = FindBone(definition, definition.bones[index].parent);
      if (!parent || *parent >= index) {
         break;
      }
      index = *parent;
      ++depth;
   }
   return depth;
}


// The joints of the bones that before has and after does not, as a list to show, or nothing if there
// are none.
std::string
ListMissingBones(const std::span<const RagdollBone> before, const std::span<const RagdollBone> after) {
   std::string list;
   for (const RagdollBone& bone : before) {
      if (!std::ranges::contains(after, bone.joint, &RagdollBone::joint)) {
         list += std::format("{}'{}'", list.empty() ? "" : ", ", bone.joint);
      }
   }
   return list;
}


// Whether ancestor is joint, or above it.
bool
IsAncestorOrSelf(const Skeleton& skeleton, const uint16_t ancestor, const uint16_t joint) {
   const std::span<const uint16_t> parents = skeleton.GetParents();
   for (uint16_t current = joint; current != NoParent; current = parents[current]) {
      if (current == ancestor) {
         return true;
      }
   }
   return false;
}


// A bone's first shape, before it is adjusted: a capsule from the joint to its first child joint,
// in the bind pose, or the default capsule for a joint with no children.
RagdollShape
MakeDefaultShape(const Skeleton& skeleton, const uint16_t joint) {
   RagdollShape shape;
   const std::span<const uint16_t> parents = skeleton.GetParents();
   const auto child = std::ranges::find(parents, joint);
   if (child == parents.end()) {
      return shape;
   }
   const rtm::vector4f offset = skeleton.GetRestPose()[child - parents.begin()].translation;
   const float length = rtm::vector_length3(offset);
   if (length < 1e-4f) {
      return shape;
   }
   const rtm::vector4f axis = rtm::vector_div(offset, rtm::vector_set(length));
   const rtm::vector4f centre = rtm::vector_mul(offset, 0.5f);
   shape.axis = {rtm::vector_get_x(axis), rtm::vector_get_y(axis), rtm::vector_get_z(axis)};
   shape.center = {rtm::vector_get_x(centre), rtm::vector_get_y(centre), rtm::vector_get_z(centre)};
   shape.radius = std::clamp(0.2f * length, 0.02f, 0.15f);
   shape.halfLength = std::max(0.5f * length - shape.radius, 0.01f);
   return shape;
}


// Names an edit from what it changed, for edits no button names: the skeleton, the ragdoll's own
// settings, or the bones, by name when only one changed.
std::string
DescribeEdit(const RagdollSource& before, const RagdollSource& after) {
   if (before.skeleton != after.skeleton) {
      return "Change Skeleton";
   }
   const std::vector<RagdollBone>& beforeBones = before.ragdoll.bones;
   const std::vector<RagdollBone>& afterBones = after.ragdoll.bones;
   if (beforeBones.size() == afterBones.size()) {
      std::optional<size_t> changed;
      for (size_t i = 0; i < afterBones.size(); ++i) {
         if (beforeBones[i] != afterBones[i]) {
            if (changed) {
               return "Edit Bones";
            }
            changed = i;
         }
      }
      if (changed) {
         return std::format("Edit {}", afterBones[*changed].joint);
      }
   } else {
      return "Edit Bones";
   }
   return "Edit Ragdoll Settings";
}

}


RagdollEditorPanel::RagdollEditorPanel(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, AssetManager& assets, AssetDatabase& database, AnimationSystem& animation, const uint32_t framesInFlight, Toasts& toasts, CompileCallback onCompile)
: AssetFileEditorPanel("ragdoll", "Ragdoll Editor", PKZL_ICON_PERSON_SIMPLE, ImGuiWindowFlags_None, database, toasts, std::move(onCompile))
, m_Animation(animation)
, m_Preview(device, imGuiRenderer, assets, framesInFlight)
, m_Rotations(std::make_unique<EditedRotations>(EditedRotations{.relaxed = rtm::quat_identity(), .box = rtm::quat_identity()})) {
   SetOpenByDefault(false);
}


RagdollEditorPanel::~RagdollEditorPanel() = default;


void
RagdollEditorPanel::Open(const AssetId source) {
   if (source != m_Source) {
      LeaveAsset([this, source] {
         m_Source = source;
         Load();
         m_SelectedBone.reset();
         m_MeshesSkeleton.reset();
         m_Message.clear();
      });
   }
   SetOpen(true);
   ImGui::SetWindowFocus(GetTitle().c_str());
}


void
RagdollEditorPanel::Load() {
   m_Saved = {};
   LoadFile([this](const std::string& text) {
      m_Saved = ParseRagdollSource(text);
   });
   m_Edited = m_Saved;
   m_History.Reset(m_Edited);
   m_EditDescription.clear();
}


// An undo step, rather than a new history, as in GraphPanel::ReplaceGraph. The selected bone is found
// again by its joint, since bones added or removed in the file move the others.
std::function<void()>
RagdollEditorPanel::PrepareReload(const std::string& text) {
   return [this, source = ParseRagdollSource(text)] {
      const std::vector<RagdollBone>& bones = m_Edited.ragdoll.bones;
      if (m_SelectedBone) {
         m_SelectedBone = *m_SelectedBone < bones.size() ? FindBone(source.ragdoll, bones[*m_SelectedBone].joint) : std::nullopt;
      }
      m_Saved = source;
      m_Edited = source;
      m_EditDescription.clear();
      m_History.Record("Reload File", m_Edited);
   };
}


void
RagdollEditorPanel::Render(CommandList& commandList, const uint32_t inFlightIndex) {
   m_Preview.Render(commandList, inFlightIndex, {.lines = m_PreviewLines});
}


void
RagdollEditorPanel::InvalidateAssets(const std::span<const AssetId> ids) {
   if (!ids.empty()) {
      m_MeshesSkeleton.reset();
   }
   m_Preview.InvalidateAssets(ids);
   // A skeleton is recompiled with its model, so its own id is enough to tell.
   if (!m_PreviewSkeleton.IsNull() && std::ranges::contains(ids, m_PreviewSkeleton)) {
      m_IsPreviewRebuildRequested = true;
   }
}


void
RagdollEditorPanel::OnImGui(EditorContext& context) {
   DrawUnappliedEditsPopup();
   DrawFileQuestion();
   m_SelectedCharacter = context.scene.IsValid(context.selection.GetActive()) ? context.selection.GetActive() : Entity{};
   m_PreviewLines.clear();
   if (m_Source.IsNull()) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextWrapped("Double-click a ragdoll (.pkragdoll) in the asset browser to edit it here, or start one with New Ragdoll on a skeleton's menu.");
      return;
   }
   if (!m_Error.empty()) {
      const ScopedColor color(ImGuiCol_Text, Theme::Error);
      ImGui::TextWrapped("%s", m_Error.c_str());
      return;
   }

   const SkeletonAsset* skeletonAsset = m_Animation.FindSkeleton(m_Edited.skeleton);
   const Skeleton* skeleton = skeletonAsset == nullptr ? nullptr : &skeletonAsset->skeleton;
   Check(skeleton);
   DrawHeader();
   DrawFileChangeNotice(m_File);
   UpdatePreviewScene();

   // Laid out as the asset viewer is: the properties on the left and the preview on the right in
   // a wide panel, the preview above the properties in a tall one.
   const ImVec2 available = ImGui::GetContentRegionAvail();
   if (available.x > available.y) {
      if (ImGui::BeginTable("Layout", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV, available)) {
         ImGui::TableSetupColumn("Properties", ImGuiTableColumnFlags_WidthStretch, 0.4f);
         ImGui::TableSetupColumn("Preview", ImGuiTableColumnFlags_WidthStretch, 0.6f);
         ImGui::TableNextRow();
         ImGui::TableNextColumn();
         DrawProperties(context, skeleton);
         ImGui::TableNextColumn();
         DrawPreview(skeleton, ImGui::GetContentRegionAvail());
         ImGui::EndTable();
      }
   } else {
      DrawPreview(skeleton, {available.x, std::max(std::min(available.x, available.y * 0.5f), 64_lp)});
      DrawProperties(context, skeleton);
   }

   RecordEdit();
   OnHistoryAction(ReadHistoryShortcuts());

   if (std::exchange(m_IsApplyRequested, false)) {
      Apply();
   }
}


// An edit is recorded once it is over: a value being dragged or typed, or the gizmo being
// dragged, changes the copy every frame, and becomes one step when let go. Buttons that change the
// copy in one go name their step in m_EditDescription; anything else is named from what changed.
void
RagdollEditorPanel::RecordEdit() {
   if (ImGui::IsAnyItemActive() || m_Gizmo.IsUsing() || m_Edited == m_History.GetCurrent()) {
      return;
   }
   std::string description = std::exchange(m_EditDescription, {});
   if (description.empty()) {
      description = DescribeEdit(m_History.GetCurrent(), m_Edited);
   }
   m_History.Record(std::move(description), m_Edited);
}


void
RagdollEditorPanel::Undo() {
   if (m_History.CanUndo() && !ImGui::IsAnyItemActive() && !m_Gizmo.IsUsing()) {
      m_Edited = m_History.Undo();
      ForgetMissingSelection();
   }
}


void
RagdollEditorPanel::Redo() {
   if (m_History.CanRedo() && !ImGui::IsAnyItemActive() && !m_Gizmo.IsUsing()) {
      m_Edited = m_History.Redo();
      ForgetMissingSelection();
   }
}


void
RagdollEditorPanel::OnHistoryAction(const HistoryAction action) {
   if (action == HistoryAction::Undo) {
      Undo();
   } else if (action == HistoryAction::Redo) {
      Redo();
   }
}


// Undoing an Add Bone, say, can leave the selection past the end of the bones.
void
RagdollEditorPanel::ForgetMissingSelection() {
   if (m_SelectedBone && *m_SelectedBone >= m_Edited.ragdoll.bones.size()) {
      m_SelectedBone.reset();
   }
}


void
RagdollEditorPanel::DrawProperties(const EditorContext& context, const Skeleton* skeleton) {
   if (ImGui::BeginChild("Properties")) {
      DrawSettings(skeleton);
      DrawFit();
      DrawRelaxedPose(context);
      DrawBones(skeleton);
   }
   ImGui::EndChild();
}


void
RagdollEditorPanel::UpdatePreviewScene() {
   if (m_PreviewSkeleton == m_Edited.skeleton && !std::exchange(m_IsPreviewRebuildRequested, false)) {
      return;
   }
   m_PreviewSkeleton = m_Edited.skeleton;
   m_PreviewError.clear();
   Scene scene;
   if (!m_PreviewSkeleton.IsNull()) {
      AddPreviewLighting(scene, std::nullopt, true);
      try {
         PlaceAssetInScene(scene, m_Database, m_PreviewSkeleton, AssetType::Skeleton);
      } catch (const std::exception& e) {
         m_PreviewError = std::format("Cannot show the skeleton's model: {}", e.what());
      }
   }
   m_Preview.SetScene(std::move(scene));
}


Entity
RagdollEditorPanel::PosePreview(const Skeleton& skeleton) {
   Scene& scene = m_Preview.GetScene();
   Entity skeletonEntity;
   scene.Each<const SkeletonPose>([&](const Entity entity, const SkeletonPose& pose) {
      if (skeletonEntity.IsNull() && pose.Skeleton == m_Edited.skeleton) {
         skeletonEntity = entity;
      }
   });
   if (skeletonEntity.IsNull()) {
      return skeletonEntity;
   }
   std::vector<rtm::vqvf>& modelPose = scene.Get<SkeletonPose>(skeletonEntity).ModelPose;
   const std::span<const rtm::vqvf> restPose = skeleton.GetModelRestPose();
   modelPose.assign(restPose.begin(), restPose.end());
   // A ragdoll that cannot be bound to the skeleton has no relaxed pose on it. The header says why.
   if (m_IsRelaxedPoseShown && m_Problem.empty() && m_SkeletonProblem.empty() && !m_Edited.ragdoll.bones.empty()) {
      try {
         modelPose = MakeRelaxedPose(m_Edited.ragdoll, BindRagdoll(m_Edited.ragdoll, skeleton), skeleton);
      } catch (const std::exception&) {
         // Edited into something that cannot be bound since it was checked this frame. The next
         // frame's check reports it.
      }
   }
   return skeletonEntity;
}


// The ragdoll is placed on the preview's skeleton, as posed, as the RagdollSystem would place it on
// a character standing in that pose (see PlaceRagdoll), so the shapes sit on the model as they will
// on a character.
void
RagdollEditorPanel::DrawPreview(const Skeleton* skeleton, const ImVec2 size) {
   const std::optional<ScenePreview::View> view = m_Preview.BeginDraw(size);
   if (!view) {
      return;
   }

   // The skeleton in the preview: the entity posing the ragdoll's skeleton in its model.
   std::optional<PlacedRagdoll> placed;
   if (skeleton != nullptr) {
      if (const Entity skeletonEntity = PosePreview(*skeleton); !skeletonEntity.IsNull()) {
         const Scene& scene = m_Preview.GetScene();
         placed = PlaceRagdoll(m_Edited.ragdoll, *skeleton, scene.Get<const SkeletonPose>(skeletonEntity).ModelPose, scene.ComputeWorldTransform(skeletonEntity));
      }
   }

   if (m_SelectedBone && (!placed || *m_SelectedBone >= placed->bones.size())) {
      m_SelectedBone.reset();
   }
   HandleGizmoShortcuts();

   // The gizmo's handles are drawn over the dots, and take the mouse ahead of them, as in the
   // viewport. IsOver reports the last frame, and any gizmo, so it is asked only while the mouse
   // is over the preview.
   const ImVec2 mouse = ImGui::GetMousePos();
   const bool isMouseInside = ImGui::IsWindowHovered() && mouse.x >= view->position.x && mouse.y >= view->position.y && mouse.x < view->position.x + view->size.x && mouse.y < view->position.y + view->size.y;
   const bool isGizmoUnderMouse = m_SelectedBone && ((isMouseInside && TransformGizmo::IsOver()) || m_Gizmo.IsUsing());

   // Each bone's dot, at its shape's middle. The one nearest the mouse, within reach, is hovered.
   std::optional<uint32_t> hoveredBone;
   if (placed) {
      AddRagdollLines(m_Edited.ragdoll, *placed, m_SelectedBone, m_PreviewLines);
      ImDrawList& drawList = *ImGui::GetWindowDrawList();
      const float radius = 4_lp;
      float hoveredDistanceSquared = 8_lp * 8_lp;
      for (uint32_t i = 0; i < placed->bones.size(); ++i) {
         const Transform& bone = placed->bones[i];
         const RagdollShape& shape = m_Edited.ragdoll.bones[i].shape;
         const rtm::vector4f center = rtm::vector_mul(rtm::vector_load3(shape.center.data()), placed->scale);
         const std::optional<ImVec2> point = view->Project(rtm::vector_add(bone.Translation, rtm::quat_mul_vector3(center, bone.Rotation)));
         if (!point) {
            continue;
         }
         const float dx = point->x - mouse.x;
         const float dy = point->y - mouse.y;
         if (isMouseInside && !isGizmoUnderMouse && dx * dx + dy * dy < hoveredDistanceSquared) {
            hoveredDistanceSquared = dx * dx + dy * dy;
            hoveredBone = i;
         }
         drawList.AddCircleFilled(*point, radius, ImGui::GetColorU32(m_SelectedBone == i ? Theme::SelectionOutline : Theme::Text));
         drawList.AddCircle(*point, radius, ImGui::GetColorU32(Theme::Background0), 0, 1_lp);
      }
   }
   if (hoveredBone) {
      ImGui::SetTooltip("%s", m_Edited.ragdoll.bones[*hoveredBone].joint.c_str());
      if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
         m_SelectedBone = hoveredBone;
      }
   }

   // The selected bone's shape, on its joint as placed, scaled as the character is. A drag is
   // one undo step (see RecordEdit).
   if (placed && m_SelectedBone) {
      const Transform& bone = placed->bones[*m_SelectedBone];
      const Transform joint = {.Translation = bone.Translation, .Rotation = bone.Rotation, .Scale = rtm::vector_set(placed->scale)};
      m_Gizmo.SetSnapping(ImGui::GetIO().KeyCtrl);
      if (m_Gizmo.DrawRagdollShape(m_Edited.ragdoll.bones[*m_SelectedBone].shape, joint, view->viewMatrix, view->projection, view->position, view->size, true)) {
         constexpr std::array<const char*, 3> verbs = {"Move", "Rotate", "Resize"};
         m_EditDescription = std::format("{} {} Shape", verbs[static_cast<size_t>(m_Gizmo.GetOperation())], m_Edited.ragdoll.bones[*m_SelectedBone].joint);
      }
   }
   if (!m_PreviewError.empty()) {
      ImGui::SetCursorScreenPos({view->position.x + 8_lp, view->position.y + view->size.y - ImGui::GetTextLineHeightWithSpacing() - 8_lp});
      const ScopedColor color(ImGuiCol_Text, Theme::Error);
      ImGui::TextUnformatted(m_PreviewError.c_str());
   }
   m_Preview.EndDraw(hoveredBone.has_value() || isGizmoUnderMouse, [this] {
      DrawGizmoButtons();
   }, [this] {
      if (Widgets::IconButton("##RelaxedPose", DuotoneIcons::PersonSimpleTaiChi, std::format("Relaxed Pose: {}", s_ShowRelaxedPoseTooltip).c_str(), m_IsRelaxedPoseShown)) {
         m_IsRelaxedPoseShown = !m_IsRelaxedPoseShown;
      }
   });
}


// The gizmo's operation, as the viewport's toolbar shows it.
void
RagdollEditorPanel::DrawGizmoButtons() {
   const auto operationButton = [&](const char* id, const DuotoneIcon& icon, const TransformGizmo::Operation operation, const char* tooltip) {
      if (Widgets::IconButton(id, icon, tooltip, m_Gizmo.GetOperation() == operation)) {
         m_Gizmo.SetOperation(operation);
      }
      ImGui::SameLine(0.0f, 2_lp);
   };
   operationButton("##Move", DuotoneIcons::ArrowsOutCardinal, TransformGizmo::Operation::Translate, "Move the selected bone's shape (W). Hold Ctrl to snap.");
   operationButton("##Rotate", DuotoneIcons::ArrowClockwise, TransformGizmo::Operation::Rotate, "Rotate the selected bone's shape (E). A sphere does not turn. Hold Ctrl to snap.");
   operationButton("##Scale", DuotoneIcons::ArrowsOut, TransformGizmo::Operation::Scale, "Resize the selected bone's shape (R): X and Z set a capsule's radius and Y its length; any axis sets a sphere's radius; each axis sets a box's size along it. Hold Ctrl to snap.");
   const bool isLocal = m_Gizmo.GetSpace() == TransformGizmo::Space::Local;
   const ScopedDisabled disabled(m_Gizmo.GetOperation() == TransformGizmo::Operation::Scale);
   const char* tooltip = isLocal ? "Handles follow the shape's own axes. Click to follow the world's. Scaling always uses the shape's own." : "Handles follow the world's axes. Click to follow the shape's own. Scaling always uses the shape's own.";
   if (Widgets::IconButton("##Space", isLocal ? DuotoneIcons::Cube : DuotoneIcons::Globe, tooltip)) {
      m_Gizmo.SetSpace(isLocal ? TransformGizmo::Space::World : TransformGizmo::Space::Local);
   }
}


// W, E and R choose the operation, as in the viewport, while the mouse is over the panel or it
// has focus, and nothing is being typed.
void
RagdollEditorPanel::HandleGizmoShortcuts() {
   const ImGuiIO& io = ImGui::GetIO();
   const bool isTargeted = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) || ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
   if (!isTargeted || io.WantTextInput || io.KeyCtrl) {
      return;
   }
   if (ImGui::IsKeyPressed(ImGuiKey_W, false)) {
      m_Gizmo.SetOperation(TransformGizmo::Operation::Translate);
   } else if (ImGui::IsKeyPressed(ImGuiKey_E, false)) {
      m_Gizmo.SetOperation(TransformGizmo::Operation::Rotate);
   } else if (ImGui::IsKeyPressed(ImGuiKey_R, false)) {
      m_Gizmo.SetOperation(TransformGizmo::Operation::Scale);
   }
}


void
RagdollEditorPanel::Check(const Skeleton* skeleton) {
   m_Problem.clear();
   m_SkeletonProblem.clear();
   try {
      CheckRagdollDefinition(m_Edited.ragdoll);
   } catch (const std::exception& e) {
      m_Problem = e.what();
      return;
   }
   if (skeleton != nullptr && !m_Edited.ragdoll.bones.empty()) {
      try {
         BindRagdoll(m_Edited.ragdoll, *skeleton);
      } catch (const std::exception& e) {
         m_SkeletonProblem = e.what();
      }
   }
}


void
RagdollEditorPanel::DrawHeader() {
   ImGui::AlignTextToFramePadding();
   ImGui::TextUnformatted(m_Name.c_str());
   ImGui::SameLine();
   OnHistoryAction(DrawHistoryButtons(m_History));
   if (HasUnappliedEdits()) {
      ImGui::SameLine();
      const bool isBeingCompiled = m_Database.IsCompiling(m_Source);
      {
         const ScopedDisabled disabled(isBeingCompiled || !m_Problem.empty());
         if (ImGui::Button(PKZL_ICON_CHECK " Apply")) {
            m_IsApplyRequested = true;
         }
      }
      const char* applyTooltip = "Save the ragdoll to its file, and compile it.";
      if (isBeingCompiled) {
         applyTooltip = "The ragdoll is being compiled. It can be applied once that is done.";
      } else if (!m_Problem.empty()) {
         applyTooltip = "The ragdoll cannot be built as it is. Fix what is reported below first.";
      }
      ImGui::SetItemTooltip("%s", applyTooltip);
      ImGui::SameLine();
      if (ImGui::Button(PKZL_ICON_ARROW_COUNTER_CLOCKWISE " Revert")) {
         m_Edited = m_Saved;
         m_EditDescription = "Revert";
         ForgetMissingSelection();
      }
      ImGui::SetItemTooltip("Go back to the saved ragdoll. Undo brings the edits back.");
      ImGui::SameLine();
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      ImGui::TextUnformatted("Not applied");
   }
   if (!m_Problem.empty()) {
      const ScopedColor color(ImGuiCol_Text, Theme::Error);
      ImGui::TextWrapped("Cannot be built: %s.", m_Problem.c_str());
   } else if (!m_SkeletonProblem.empty()) {
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      ImGui::TextWrapped("Does not suit its skeleton: %s.", m_SkeletonProblem.c_str());
   }
   if (!m_Message.empty()) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextWrapped("%s", m_Message.c_str());
   }
}


void
RagdollEditorPanel::DrawSettings(const Skeleton* skeleton) {
   if (!Widgets::Section("Ragdoll")) {
      return;
   }
   RagdollDefinition& ragdoll = m_Edited.ragdoll;
   if (const PropertyTable table("Ragdoll"); table) {
      const AssetInfo* skeletonInfo = m_Database.FindAsset(m_Edited.skeleton);
      std::string skeletonName = m_Edited.skeleton.IsNull() ? "None" : "Missing";
      if (skeletonInfo != nullptr) {
         skeletonName = skeleton == nullptr ? std::format("{} (loading)", skeletonInfo->name) : skeletonInfo->name;
      }
      Widgets::SetNextRowTooltip("The skeleton the ragdoll is made for, which Fit and New Bone use. The ragdoll names joints, so it suits any skeleton with joints of those names. Drag a skeleton here to change it.");
      Widgets::Text("Skeleton", skeletonName);
      if (ImGui::BeginDragDropTarget()) {
         if (const std::optional<AssetId> dropped = AcceptAssetDrop(m_Database, AssetType::Skeleton)) {
            m_Edited.skeleton = *dropped;
         }
         ImGui::EndDragDropTarget();
      }
      Widgets::SetNextRowTooltip("Falling, once the muscles have faded: the torque every joint resists turning with.\n\nKeep it low, around 0.5 N m. The relaxed spring cannot move a joint until it pulls harder than this, and 5 N m is enough to hold a forearm still in mid-air. To slow the joints, raise Relaxed Damping instead.");
      Widgets::Float("Joint Friction", ragdoll.jointFriction, {.speed = 0.05f, .min = 0.0f, .max = 1000.0f, .format = "%.2f N m"});
      Widgets::SetNextRowTooltip("Falling, once the muscles have faded: how strongly each bone is pulled towards its relaxed rotation, as a spring's frequency in hertz. 0 turns it off.\n\nAround 0.5 to 0.8 Hz draws the limbs in without holding the body up. If it seems to do nothing, Joint Friction is too high for it.");
      Widgets::Float("Relaxed Stiffness", ragdoll.relaxedHertz, {.speed = 0.01f, .min = 0.0f, .max = 10.0f, .format = "%.2f Hz"});
      Widgets::SetNextRowTooltip("Falling, once the muscles have faded: the damping ratio of the relaxed spring. 1 settles without overshooting.");
      Widgets::Float("Relaxed Damping", ragdoll.relaxedDampingRatio, {.speed = 0.01f, .min = 0.0f, .max = 10.0f, .format = "%.2f"});
      Widgets::SetNextRowTooltip("Falling, once the muscles have faded: the friction a joint reaches at its limit, rising from Joint Friction over the Soft Limit Angle, so joints slow as they near their limits rather than stopping dead. A joint moving away from its limit is not slowed.");
      Widgets::Float("Limit Friction", ragdoll.limitFriction, {.speed = 0.05f, .min = 0.0f, .max = 1000.0f, .format = "%.2f N m"});
      Widgets::SetNextRowTooltip("Falling, once the muscles have faded: how far from a limit the friction starts to rise. 0 leaves only the hard limits.");
      Widgets::Angle("Soft Limit Angle", ragdoll.softLimitAngle, 0.0f, 90.0f);
      Widgets::SetNextRowTooltip("Powered, and Falling until the muscles have faded: how strongly the muscles pull each bone towards the animation at full strength, as a spring's frequency in hertz.\n\nAround 30 Hz follows the animation within a couple of degrees. The strengths on the character's Ragdoll component, and each bone's Muscle Strength, multiply it.");
      Widgets::Float("Muscle Stiffness", ragdoll.muscleHertz, {.speed = 0.1f, .min = 0.0f, .max = 120.0f, .format = "%.1f Hz"});
      Widgets::SetNextRowTooltip("Powered, and Falling until the muscles have faded: the damping ratio of the muscles. 1 returns to the animation without overshooting. Lower lets limbs wobble after a hit.");
      Widgets::Float("Muscle Damping", ragdoll.muscleDampingRatio, {.speed = 0.01f, .min = 0.0f, .max = 10.0f, .format = "%.2f"});
   }
}


void
RagdollEditorPanel::LoadMeshes() {
   if (m_MeshesSkeleton == m_Edited.skeleton) {
      return;
   }
   m_MeshesSkeleton = m_Edited.skeleton;
   m_Meshes = FindSkinnedMeshes(m_Database, m_Edited.skeleton);
   m_IsMeshChosen.assign(m_Meshes.size(), true);
}


void
RagdollEditorPanel::DrawFit() {
   if (!Widgets::Section("Fit", false)) {
      return;
   }
   LoadMeshes();
   if (m_Meshes.empty()) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextWrapped("No meshes are skinned to the ragdoll's skeleton.");
   } else {
      ImGui::TextUnformatted("Meshes");
      ImGui::SetItemTooltip("The meshes skinned to the ragdoll's skeleton. Each bone's shape is fitted around the ticked meshes' vertices that bone moves.");
   }
   for (size_t i = 0; i < m_Meshes.size(); ++i) {
      const ScopedId id(static_cast<int>(i));
      bool isChosen = m_IsMeshChosen[i];
      if (ImGui::Checkbox(m_Meshes[i].name.c_str(), &isChosen)) {
         m_IsMeshChosen[i] = isChosen;
      }
   }
   std::vector<AssetId> chosen;
   for (size_t i = 0; i < m_Meshes.size(); ++i) {
      if (m_IsMeshChosen[i]) {
         chosen.push_back(m_Meshes[i].id);
      }
   }
   {
      const ScopedDisabled disabled(m_Edited.skeleton.IsNull());
      // The ### suffix keeps the button's ID stable while its label changes, and distinct from the
      // "Fit" section header.
      const bool isSkeletonOnly = chosen.empty();
      if (ImGui::Button(isSkeletonOnly ? "Fit to Skeleton###FitButton" : "Fit to Meshes###FitButton")) {
         try {
            RagdollDefinition fitted = FitRagdollToMeshes(m_Database, m_Edited.skeleton, chosen, m_Edited.ragdoll.bones);
            KeepRelaxedPose(m_Edited.ragdoll, fitted);
            const std::string leftOut = ListMissingBones(m_Edited.ragdoll.bones, fitted.bones);
            m_Edited.ragdoll.bones = std::move(fitted.bones);
            m_EditDescription = "Fit";
            m_SelectedBone.reset();
            m_Message = isSkeletonOnly ? std::format("Fitted to the skeleton. The ragdoll has {} bones.", m_Edited.ragdoll.bones.size()) : std::format("Fitted to {} {}. The ragdoll has {} bones.", chosen.size(), chosen.size() == 1 ? "mesh" : "meshes", m_Edited.ragdoll.bones.size());
            if (!leftOut.empty()) {
               m_Message += std::format(" Left out {}: the skeleton has no such joints below its hips.", leftOut);
            }
         } catch (const std::exception& e) {
            m_Message = std::format("Cannot fit the ragdoll: {}", e.what());
         }
      }
      ImGui::SetItemTooltip(isSkeletonOnly ? "Fit the body, neck, arms and legs again to the skeleton alone. Tick a mesh to fit around its vertices instead.\n\nReplaced: those bones' shapes, sized from each bone's length, and their densities and limits.\n\nKept: the ragdoll's own settings, each bone's Self Colliding and Muscle Strength, and the relaxed pose, brought within the new limits. Bones you added, such as hands and feet, are kept as they are; the bone above stops where they start, and gives up their weight.\n\nUndo (Ctrl+Z) undoes it." : "Fit the body, neck, arms and legs again to the ticked meshes.\n\nReplaced: those bones' shapes, fitted around the vertices each bone moves, and their densities and limits.\n\nKept: the ragdoll's own settings, each bone's Self Colliding and Muscle Strength, and the relaxed pose, brought within the new limits. Bones you added, such as hands and feet, are kept as they are; the bone above stops where they start, and gives up their weight.\n\nUndo (Ctrl+Z) undoes it.");
   }
}


void
RagdollEditorPanel::DrawRelaxedPose(const EditorContext& context) {
   if (!Widgets::Section("Relaxed Pose", false)) {
      return;
   }
   if (const PropertyTable table("RelaxedPose"); table) {
      Widgets::SetNextRowTooltip(s_ShowRelaxedPoseTooltip);
      Widgets::Checkbox("Show in Preview", m_IsRelaxedPoseShown);
      Widgets::SetNextRowTooltip("A clip with the pose to relax into: one whose skeleton has joints of the ragdoll's names. Drag a clip here, or choose one.");
      Widgets::Row("Clip");
      {
         const ScopedId id("Clip");
         const AssetInfo* clipInfo = m_Database.FindAsset(m_Clip);
         if (ImGui::BeginCombo("##Clip", clipInfo == nullptr ? "None" : clipInfo->name.c_str(), ImGuiComboFlags_HeightLarge)) {
            for (const AssetSource& source : m_Database.GetSources()) {
               for (const AssetInfo& asset : source.assets) {
                  if (asset.type != AssetType::Clip) {
                     continue;
                  }
                  const ScopedId assetId(&asset);
                  const std::string label = std::format("{} ({})", asset.name, Filesystem::ToUtf8(source.path.filename()));
                  if (ImGui::Selectable(label.c_str(), asset.id == m_Clip)) {
                     m_Clip = asset.id;
                  }
               }
            }
            ImGui::EndCombo();
         }
         if (ImGui::BeginDragDropTarget()) {
            if (const std::optional<AssetId> dropped = AcceptAssetDrop(m_Database, AssetType::Clip)) {
               m_Clip = *dropped;
            }
            ImGui::EndDragDropTarget();
         }
      }
      const ClipAsset* clip = m_Animation.FindClip(m_Clip);
      const float duration = clip == nullptr ? 0.0f : clip->clip.GetDuration();
      m_ClipTime = std::clamp(m_ClipTime, 0.0f, duration);
      Widgets::Float("Time", m_ClipTime, {.speed = 0.01f, .min = 0.0f, .max = std::max(duration, 0.001f), .format = "%.2f s"});
   }

   const bool hasBones = m_Edited.ragdoll.bones.size() > 1;
   const ClipAsset* clip = m_Animation.FindClip(m_Clip);
   const SkeletonAsset* clipSkeleton = clip == nullptr ? nullptr : m_Animation.FindSkeleton(clip->skeleton);
   const auto report = [&](const uint32_t missing, const std::string_view from) {
      m_Message = missing == 0 ? std::format("Set the relaxed pose from {}.", from) : std::format("Set the relaxed pose from {}, but its skeleton has no joints for {} bones, which were left as they were.", from, missing);
   };
   {
      const ScopedDisabled disabled(!hasBones || clipSkeleton == nullptr);
      if (ImGui::Button("From Clip")) {
         const Skeleton& skeleton = clipSkeleton->skeleton;
         std::vector<rtm::vqvf> local(skeleton.GetJointCount());
         std::vector<rtm::vqvf> model(skeleton.GetJointCount());
         SampleClip(clip->clip, skeleton, m_ClipTime, local);
         LocalToModel(skeleton, local, model);
         report(SetRelaxedPose(skeleton, model), std::format("'{}' at {:.2f} s", clip->name, m_ClipTime));
         m_EditDescription = "Set Relaxed Pose";
      }
   }
   ImGui::SetItemTooltip("Set every bone's relaxed rotation from the clip's pose at the time above.");

   // The selected character's pose, as the scene has it now: whatever its animation left it in.
   const Entity skeletonEntity = m_SelectedCharacter.IsNull() ? Entity{} : FindAnimatedSkeleton(context.scene, m_SelectedCharacter);
   const SkeletonPose* pose = skeletonEntity.IsNull() ? nullptr : &context.scene.Get<const SkeletonPose>(skeletonEntity);
   const SkeletonAsset* poseSkeleton = pose == nullptr || pose->ModelPose.empty() ? nullptr : m_Animation.FindSkeleton(pose->PoseSkeleton);
   const bool hasPose = poseSkeleton != nullptr && poseSkeleton->skeleton.GetJointCount() == pose->ModelPose.size();
   ImGui::SameLine();
   {
      const ScopedDisabled disabled(!hasBones || !hasPose);
      if (ImGui::Button("From Selected Character")) {
         report(SetRelaxedPose(poseSkeleton->skeleton, pose->ModelPose), "the selected character's pose");
         m_EditDescription = "Set Relaxed Pose";
      }
   }
   ImGui::SetItemTooltip("Set every bone's relaxed rotation from the selected character's pose, as it stands in the scene now.");
   ImGui::SameLine();
   {
      const ScopedDisabled disabled(!hasBones);
      if (ImGui::Button("Bind Pose")) {
         for (RagdollBone& bone : m_Edited.ragdoll.bones) {
            bone.relaxedRotation = {0.0f, 0.0f, 0.0f, 1.0f};
         }
         m_Message = "Set the relaxed pose to the bind pose.";
         m_EditDescription = "Set Relaxed Pose";
      }
   }
   ImGui::SetItemTooltip("Relax every bone towards its rotation in the skeleton's bind pose.");
}


// A bone's relaxed rotation is a change from the bind pose, in the bone's frame (see
// RagdollBone::relaxedRotation): the bone's rotation relative to its parent bone is B * R, where B
// is that rotation in the bind pose. So for a pose in which it is P, R = B^-1 * P. Both B and P
// are taken from the same skeleton, the pose's: the joints are matched by name, so a clip made for
// another skeleton with the same joint names gives the same relaxed pose, as long as the two
// skeletons' bind poses agree.
uint32_t
RagdollEditorPanel::SetRelaxedPose(const Skeleton& skeleton, const std::span<const rtm::vqvf> modelPose) {
   const std::span<const rtm::vqvf> rest = skeleton.GetModelRestPose();
   uint32_t missing = 0;
   for (RagdollBone& bone : m_Edited.ragdoll.bones) {
      if (bone.parent.empty()) {
         continue;
      }
      const std::optional<uint16_t> joint = skeleton.FindJoint(bone.joint);
      const std::optional<uint16_t> parent = skeleton.FindJoint(bone.parent);
      if (!joint || !parent) {
         ++missing;
         continue;
      }
      // rtm::quat_mul applies its first argument first: quat_mul(child, conjugate(parent)) is the
      // child's rotation relative to its parent, and quat_mul(P, conjugate(B)) is B^-1 * P.
      const rtm::quatf bind = rtm::quat_mul(rest[*joint].rotation, rtm::quat_conjugate(rest[*parent].rotation));
      const rtm::quatf posed = rtm::quat_mul(modelPose[*joint].rotation, rtm::quat_conjugate(modelPose[*parent].rotation));
      rtm::quatf relaxed = rtm::quat_normalize(rtm::quat_mul(posed, rtm::quat_conjugate(bind)));
      // Either sign is the same rotation; a positive w reads better in the file.
      if (rtm::quat_get_w(relaxed) < 0.0f) {
         relaxed = rtm::quat_neg(relaxed);
      }
      bone.relaxedRotation = ToArray(relaxed);
   }
   return missing;
}


void
RagdollEditorPanel::DrawBones(const Skeleton* skeleton) {
   if (!Widgets::Section("Bones")) {
      return;
   }
   std::vector<RagdollBone>& bones = m_Edited.ragdoll.bones;
   if (m_SelectedBone && *m_SelectedBone >= bones.size()) {
      m_SelectedBone.reset();
   }

   // The bones as a tree, each indented under its parent.
   const float rowHeight = ImGui::GetFrameHeightWithSpacing();
   const float listHeight = std::clamp(static_cast<float>(bones.size()) * rowHeight, 2.0f * rowHeight, 12.0f * rowHeight);
   if (ImGui::BeginChild("BoneList", ImVec2(0.0f, listHeight), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeY)) {
      if (bones.empty()) {
         ImGui::TextDisabled("No bones. Fit the ragdoll, or add bones below.");
      }
      for (uint32_t i = 0; i < bones.size(); ++i) {
         const ScopedId id(static_cast<int>(i));
         ImGui::SetCursorPosX(ImGui::GetCursorPosX() + static_cast<float>(GetBoneDepth(m_Edited.ragdoll, i)) * ImGui::GetStyle().IndentSpacing);
         const char* type = bones[i].parent.empty() ? "root" : s_JointTypes[static_cast<size_t>(bones[i].constraint.type)];
         const std::string label = std::format("{}  ({}, {})", bones[i].joint, s_ShapeTypes[static_cast<size_t>(bones[i].shape.type)], type);
         if (ImGui::Selectable(label.c_str(), m_SelectedBone == i)) {
            m_SelectedBone = i;
         }
      }
   }
   ImGui::EndChild();

   // Adding a bone for a joint, and removing the selected one.
   if (skeleton != nullptr) {
      if (m_JointsSkeleton != m_Edited.skeleton) {
         m_JointsSkeleton = m_Edited.skeleton;
         m_Joints = MakeJointList(*skeleton);
         m_NewBoneJoint.clear();
      }
      if (const PropertyTable table("NewBone"); table) {
         Widgets::Row("New Bone");
         const ScopedId id("NewBone");
         JointCombo(m_NewBoneJoint, m_Joints, m_JointSearch, "");
      }
      const std::optional<std::string> problem = m_NewBoneJoint.empty() ? std::optional<std::string>("Choose a joint to add a bone for.") : FindAddBoneProblem(*skeleton, m_NewBoneJoint);
      {
         const ScopedDisabled disabled(problem.has_value());
         if (ImGui::Button("Add Bone")) {
            m_EditDescription = std::format("Add Bone {}", m_NewBoneJoint);
            AddBone(*skeleton, m_NewBoneJoint);
            m_NewBoneJoint.clear();
         }
      }
      ImGui::SetItemTooltip("%s", problem ? problem->c_str() : "Add a bone for the joint, hanging from the nearest bone above it, and taking over the bones below it that hung from that bone.");
      ImGui::SameLine();
   }
   const bool isRoot = m_SelectedBone && bones[*m_SelectedBone].parent.empty();
   const auto childCount = m_SelectedBone ? std::ranges::count(bones, bones[*m_SelectedBone].joint, &RagdollBone::parent) : 0;
   {
      const ScopedDisabled disabled(!m_SelectedBone || (isRoot && childCount > 1));
      if (ImGui::Button("Remove Bone")) {
         m_EditDescription = std::format("Remove Bone {}", bones[*m_SelectedBone].joint);
         RemoveBone(*m_SelectedBone);
      }
   }
   ImGui::SetItemTooltip("%s", isRoot && childCount > 1 ? "The root has more than one child, so none of them could take its place." : "Remove the selected bone. Its children hang from its parent instead.");

   if (m_SelectedBone) {
      ImGui::Spacing();
      DrawBone(skeleton, *m_SelectedBone);
   }
}


void
RagdollEditorPanel::DrawBone(const Skeleton* skeleton, const uint32_t index) {
   RagdollBone& bone = m_Edited.ragdoll.bones[index];
   const bool isRoot = bone.parent.empty();
   const ScopedId boneId(static_cast<int>(index));
   if (const PropertyTable table("Bone"); table) {
      Widgets::Text("Joint", bone.joint);
      if (skeleton != nullptr && !skeleton->FindJoint(bone.joint)) {
         ImGui::SetItemTooltip("The ragdoll's skeleton has no joint of this name.");
      }
      Widgets::Text("Parent", isRoot ? "None (the root)" : bone.parent);
   }

   RagdollShape& shape = bone.shape;
   if (const PropertyTable table("Shape"); table) {
      int type = static_cast<int>(shape.type);
      if (Widgets::Combo("Shape", type, s_ShapeTypes)) {
         shape.type = static_cast<RagdollShapeType>(type);
      }
      Widgets::SetNextRowTooltip("In the joint's frame: its position and rotation in the bind pose, in metres before the character's scale.");
      Widgets::Vec3("Center", shape.center, 0.0f, {.speed = 0.002f, .format = "%.3f m"});
      switch (shape.type) {
         case RagdollShapeType::Capsule:
            if (Widgets::Vec3("Axis", shape.axis, 0.0f, {.speed = 0.01f})) {
               Normalize(shape.axis, {0.0f, 1.0f, 0.0f});
            }
            Widgets::Float("Radius", shape.radius, {.speed = 0.001f, .min = 0.001f, .max = 10.0f, .format = "%.3f m"});
            Widgets::SetNextRowTooltip("How far the capsule's segment runs either side of its center, not counting the rounded ends.");
            Widgets::Float("Half Length", shape.halfLength, {.speed = 0.001f, .min = 0.001f, .max = 10.0f, .format = "%.3f m"});
            break;
         case RagdollShapeType::Sphere:
            Widgets::Float("Radius", shape.radius, {.speed = 0.001f, .min = 0.001f, .max = 10.0f, .format = "%.3f m"});
            break;
         case RagdollShapeType::Box: {
            Widgets::Vec3("Half Extents", shape.halfExtents, 0.1f, {.speed = 0.001f, .min = 0.001f, .max = 10.0f, .format = "%.3f m"});
            Widgets::Row("Rotation");
            const ScopedId id("Rotation");
            m_Rotations->box = ToQuat(shape.rotation);
            if (m_BoxRotationEditor.EditValue(m_Rotations->box)) {
               shape.rotation = ToArray(rtm::quat_normalize(m_Rotations->box));
            }
            break;
         }
      }
      Widgets::SetNextRowTooltip("The body's mass is its shape's volume times this. Water, and so roughly a body, is 1000.");
      Widgets::Float("Density", shape.density, {.speed = 5.0f, .min = 1.0f, .max = 100000.0f, .format = "%.0f kg/m3"});
      Widgets::SetNextRowTooltip("Collide with the ragdoll's other bones, apart from those this one is joined to. For a forearm or hand, which would otherwise pass through the trunk.");
      Widgets::Checkbox("Self Colliding", bone.isSelfColliding);
   }
   if (isRoot) {
      return;
   }

   RagdollJoint& joint = bone.constraint;
   constexpr float maxConeDegrees = MaxRagdollConeAngle * DegreesPerRadian;
   constexpr float maxAngleDegrees = MaxRagdollJointAngle * DegreesPerRadian;
   if (const PropertyTable table("Joint"); table) {
      int type = static_cast<int>(joint.type);
      Widgets::SetNextRowTooltip("Ball: swings within a cone about the axis and twists about it (hips, spine, shoulders, neck). Hinge: turns about the axis (knees, elbows).");
      if (Widgets::Combo("Joint", type, s_JointTypes)) {
         joint.type = static_cast<RagdollJointType>(type);
      }
      Widgets::SetNextRowTooltip(joint.type == RagdollJointType::Ball ? "The twist axis, in the joint's frame; it turns with the bone." : "The axle, in the joint's frame. A positive angle turns right-handed about it.");
      if (Widgets::Vec3("Axis", joint.axis, 0.0f, {.speed = 0.01f})) {
         Normalize(joint.axis, {0.0f, 1.0f, 0.0f});
      }
      switch (joint.type) {
         case RagdollJointType::Ball: {
            Widgets::SetNextRowTooltip("How far the axis may swing from the center of the cone, in any direction.");
            Widgets::Angle("Cone Angle", joint.coneAngle, 0.0f, maxConeDegrees);
            bool isConeAimed = joint.coneAxis.has_value();
            Widgets::SetNextRowTooltip("Center the cone on a direction of its own, rather than on the axis's direction in the bind pose: for a shoulder or hip, which swings further than one cone allows from the limb's bind direction.");
            if (Widgets::Checkbox("Aim Cone", isConeAimed)) {
               joint.coneAxis = isConeAimed ? std::optional(joint.axis) : std::nullopt;
            }
            if (joint.coneAxis) {
               Widgets::SetNextRowTooltip("The center of the cone, in the joint's frame as it is in the bind pose. The axis must be within the cone, so that the bind pose is.");
               if (Widgets::Vec3("Cone Axis", *joint.coneAxis, 0.0f, {.speed = 0.01f})) {
                  Normalize(*joint.coneAxis, joint.axis);
               }
            }
            Widgets::Angle("Lower Twist", joint.lowerTwistAngle, -maxAngleDegrees, maxAngleDegrees);
            Widgets::Angle("Upper Twist", joint.upperTwistAngle, -maxAngleDegrees, maxAngleDegrees);
            break;
         }
         case RagdollJointType::Hinge:
            Widgets::Angle("Lower Angle", joint.lowerAngle, -maxAngleDegrees, maxAngleDegrees);
            Widgets::Angle("Upper Angle", joint.upperAngle, -maxAngleDegrees, maxAngleDegrees);
            break;
      }
      Widgets::SetNextRowTooltip("The rotation the bone relaxes towards while the ragdoll is limp, as a change from the bind pose, in the joint's frame. A hinge takes only the turn about its axle.");
      Widgets::Row("Relaxed Rotation");
      {
         const ScopedId id("RelaxedRotation");
         m_Rotations->relaxed = ToQuat(bone.relaxedRotation);
         if (m_RelaxedRotationEditor.EditValue(m_Rotations->relaxed)) {
            bone.relaxedRotation = ToArray(rtm::quat_normalize(m_Rotations->relaxed));
         }
      }
      Widgets::SetNextRowTooltip("Powered, and Falling until the muscles have faded: how strong this bone's muscles are, as a multiple of the ragdoll's Muscle Stiffness. 1 is the same.\n\nLower it for a loose neck, or arms that swing more under a hit. Raise it for a stiff spine.");
      Widgets::Float("Muscle Strength", bone.muscleStrength, {.speed = 0.01f, .min = 0.0f, .max = 4.0f, .format = "%.2f"});
   }
}


std::optional<std::string>
RagdollEditorPanel::FindAddBoneProblem(const Skeleton& skeleton, const std::string& joint) const {
   const std::vector<RagdollBone>& bones = m_Edited.ragdoll.bones;
   const std::optional<uint16_t> jointIndex = skeleton.FindJoint(joint);
   if (!jointIndex) {
      return std::format("The skeleton has no joint '{}'.", joint);
   }
   if (FindBone(m_Edited.ragdoll, joint)) {
      return std::format("'{}' already has a bone.", joint);
   }
   if (bones.empty()) {
      return std::nullopt;
   }
   const std::span<const uint16_t> parents = skeleton.GetParents();
   for (uint16_t ancestor = parents[*jointIndex]; ancestor != NoParent; ancestor = parents[ancestor]) {
      if (FindBone(m_Edited.ragdoll, skeleton.GetJointNames()[ancestor])) {
         return std::nullopt;
      }
   }
   // With no bone above it, it can only become the new root, above the old one.
   const std::optional<uint16_t> root = skeleton.FindJoint(bones.front().joint);
   if (!root || !IsAncestorOrSelf(skeleton, *jointIndex, *root)) {
      return std::format("'{}' is neither below a bone's joint nor above the root bone's joint '{}'.", joint, bones.front().joint);
   }
   return std::nullopt;
}


void
RagdollEditorPanel::AddBone(const Skeleton& skeleton, const std::string& joint) {
   std::vector<RagdollBone>& bones = m_Edited.ragdoll.bones;
   const uint16_t jointIndex = *skeleton.FindJoint(joint);
   RagdollBone bone{.joint = joint, .shape = MakeDefaultShape(skeleton, jointIndex)};

   std::optional<uint32_t> parent;
   const std::span<const uint16_t> parents = skeleton.GetParents();
   for (uint16_t ancestor = parents[jointIndex]; ancestor != NoParent && !parent; ancestor = parents[ancestor]) {
      parent = FindBone(m_Edited.ragdoll, skeleton.GetJointNames()[ancestor]);
   }
   if (bones.empty() || !parent) {
      // The first bone, or a new root above the old one (see FindAddBoneProblem).
      if (!bones.empty()) {
         bones.front().parent = joint;
      }
      bones.insert(bones.begin(), std::move(bone));
      m_SelectedBone = 0;
      return;
   }
   // The bones that hung from the parent but are below the new joint hang from the new bone
   // instead. They all come after the parent, so inserting the new bone right after it keeps
   // parents before children.
   bone.parent = bones[*parent].joint;
   for (RagdollBone& other : bones) {
      const std::optional<uint16_t> otherJoint = skeleton.FindJoint(other.joint);
      if (other.parent == bone.parent && otherJoint && IsAncestorOrSelf(skeleton, jointIndex, *otherJoint)) {
         other.parent = joint;
      }
   }
   bones.insert(bones.begin() + *parent + 1, std::move(bone));
   m_SelectedBone = *parent + 1;
}


void
RagdollEditorPanel::RemoveBone(const uint32_t index) {
   std::vector<RagdollBone>& bones = m_Edited.ragdoll.bones;
   const std::string joint = bones[index].joint;
   const std::string parent = bones[index].parent;
   // Children hang from the removed bone's parent, which comes before them. A root's only child
   // becomes the root, and is already next: every other bone is below it.
   for (RagdollBone& other : bones) {
      if (other.parent == joint) {
         other.parent = parent;
      }
   }
   bones.erase(bones.begin() + index);
   m_SelectedBone.reset();
}


bool
RagdollEditorPanel::HasEdits() const {
   return m_Edited != m_Saved;
}


// The ragdoll is checked again here, as m_Problem is only up to date while the panel is in view.
std::string
RagdollEditorPanel::WriteEdits() const {
   CheckRagdollDefinition(m_Edited.ragdoll);
   return WriteRagdollSource(m_Edited);
}


void
RagdollEditorPanel::MarkApplied() {
   m_Saved = m_Edited;
}

}
