#include "PikzelEd/Panels/ClipViewerPanel.h"
#include "Pikzel/Animation/Curves.h"
#include "Pikzel/Animation/Mirror.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Renderer/Exposure.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/SkyLight.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/ModelInstantiation.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelEd/HistoryControls.h"
#include "PikzelEd/SunLight.h"
#include "PikzelImGui/DuotoneIcons.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/LogicalPixels.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"
#include "PikzelImGui/Widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <rtm/matrix3x4f.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <exception>
#include <format>
#include <numbers>
#include <ranges>
#include <stdexcept>
#include <utility>

namespace Pikzel {

namespace {

// Breadcrumbs are dropped this often, in seconds of the editor's time, while the character
// moves, and fade away over s_BreadcrumbLifetime.
constexpr float s_BreadcrumbInterval = 1.0f / 15.0f;
constexpr float s_BreadcrumbLifetime = 3.0f;


// A sun coming from behind the camera's usual position, over the character's shoulder, so that
// the side of it seen first is lit, and a sky to go with it.
void
AddLighting(Scene& scene) {
   AddSun(scene, rtm::vector_set(-0.4f, -0.8f, -0.45f));
   scene.Add<SkyLight>(scene.CreateEntity("Sky Light"));
}


// The events, warp windows and curves of the clip named clipName in a model's import settings.
ClipViewerPanel::Markers
GetSavedMarkers(const AssetSource& source, const std::string& clipName) {
   const auto found = source.settings.clips.find(clipName);
   if (found == source.settings.clips.end()) {
      return {};
   }
   return {.events = found->second.events, .warpWindows = found->second.warpWindows, .curves = found->second.curves};
}


// The clip's last frame index: frames are numbered from 0, at its start, to this, at its end.
int64_t
GetLastFrame(const Clip& clip) {
   return std::max<int64_t>(static_cast<int64_t>(clip.GetFrameCount()) - 1, 0);
}


// The root motion of a clip whose normalized time is set directly from `from` to `to`, as
// scrubbing and stepping do: the root track at `to`, relative to where it was at `from` (see
// GetRootMotion in Animation/RootMotion.h for the same calculation over playback).
//
// A clip that does not loop goes straight there. A looping clip goes the shorter way round the
// loop, so that stepping forwards from its last frame to its first moves the character a frame
// on, as playing would, rather than all the way back to where the clip started. The two ways
// end in the same pose, and differ only in how many strides the character has taken.
rtm::vqvf
GetScrubMotion(const Clip& clip, const float from, const float to, const bool isLooping) {
   const float duration = clip.GetDuration();
   const auto between = [&](const float a, const float b) {
      return rtm::vqv_mul(SampleRootMotion(clip, b * duration), rtm::vqv_inverse(SampleRootMotion(clip, a * duration)));
   };
   if (!isLooping || std::abs(to - from) <= 0.5f) {
      return between(from, to);
   }
   // Round the loop: on to the end and from the start, or back to the start and from the end.
   // vqv_mul applies its left transform first, so the later stretch goes on the left.
   return to < from ? rtm::vqv_mul(between(0.0f, to), between(from, 1.0f)) : rtm::vqv_mul(between(1.0f, to), between(from, 0.0f));
}


bool
IsIdentity(const rtm::vqvf& motion) {
   return rtm::vector_all_equal3(motion.translation, rtm::vector_zero()) && rtm::quat_get_w(motion.rotation) == 1.0f;
}


Transform
Inverse(const Transform& transform) {
   return RelativeTransform(Transform{}, transform, Transform{});
}


// The time of the frame nearest to seconds.
float
SnapToFrame(const Clip& clip, const float seconds) {
   const int64_t lastFrame = GetLastFrame(clip);
   const float duration = clip.GetDuration();
   if (lastFrame == 0 || !(duration > 0.0f)) {
      return 0.0f;
   }
   const float frameTime = duration / static_cast<float>(lastFrame);
   return std::clamp(std::round(seconds / frameTime) * frameTime, 0.0f, duration);
}


// Names an edit to the markers from what changed: an event or window added or removed, or one
// renamed, moved, or (a window) resized or changed in what it warps, or a curve's keys.
std::string
DescribeMarkerEdit(const ClipViewerPanel::Markers& before, const ClipViewerPanel::Markers& after) {
   if (after.events.size() > before.events.size()) {
      return "Add Event";
   }
   if (after.events.size() < before.events.size()) {
      return "Remove Event";
   }
   for (std::size_t i = 0; i < after.events.size(); ++i) {
      if (before.events[i].name != after.events[i].name) {
         return std::format("Rename {}", before.events[i].name);
      }
      if (before.events[i] != after.events[i]) {
         return std::format("Move {}", after.events[i].name);
      }
   }
   if (after.warpWindows.size() > before.warpWindows.size()) {
      return "Add Warp Window";
   }
   if (after.warpWindows.size() < before.warpWindows.size()) {
      return "Remove Warp Window";
   }
   for (std::size_t i = 0; i < after.warpWindows.size(); ++i) {
      const ClipWarpWindow& a = before.warpWindows[i];
      const ClipWarpWindow& b = after.warpWindows[i];
      if (a.name != b.name) {
         return std::format("Rename {}", a.name);
      }
      if (a.contactJoint != b.contactJoint) {
         return b.contactJoint.empty() ? std::format("Aim {} at the Root", b.name) : std::format("Aim {} at {}", b.name, b.contactJoint);
      }
      if (a.endTime - a.startTime == b.endTime - b.startTime && a.startTime != b.startTime) {
         return std::format("Move {}", b.name);
      }
      if (a.startTime != b.startTime || a.endTime != b.endTime) {
         return std::format("Resize {}", b.name);
      }
      if (a != b) {
         return std::format("Edit {}", b.name);
      }
   }
   if (after.curves.size() > before.curves.size()) {
      return "Add Curve";
   }
   if (after.curves.size() < before.curves.size()) {
      return "Remove Curve";
   }
   for (std::size_t i = 0; i < after.curves.size(); ++i) {
      if (before.curves[i].name != after.curves[i].name) {
         return std::format("Rename {}", before.curves[i].name);
      }
      if (before.curves[i] != after.curves[i]) {
         return std::format("Edit {}", after.curves[i].name);
      }
   }
   return "Edit Markers";
}


// The selected row is solid blue. Its fields' frames are made clear so the colour shows through
// them, rather than only in the gaps around them.
struct SelectedRowColors {
   std::optional<ScopedColor> frame;
   std::optional<ScopedColor> frameHovered;

   explicit SelectedRowColors(const bool isSelected) {
      if (isSelected) {
         ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, ImGui::GetColorU32(Theme::Accent));
         frame.emplace(ImGuiCol_FrameBg, Theme::WithAlpha(Theme::Accent, 0.0f));
         frameHovered.emplace(ImGuiCol_FrameBgHovered, Theme::AccentHovered);
      }
   }
};

}


ClipViewerPanel::ClipViewerPanel(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, AssetManager& assets, JobPool& jobs, AssetDatabase& database, const uint32_t framesInFlight, Toasts& toasts, CompileCallback onCompile)
: AssetEditorPanel("Clip Viewer", PKZL_ICON_FILM_STRIP, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse, database, toasts, std::move(onCompile))
, m_Assets(assets)
, m_Preview(device, imGuiRenderer, assets, framesInFlight)
, m_Animation(assets, jobs) {
   // Opened by choosing a clip to view.
   SetOpenByDefault(false);
   m_Preview.SetExposure(ComputeMeteredEv100(SunIlluminance));
}


ClipViewerPanel::~ClipViewerPanel() = default;


void
ClipViewerPanel::Open(const AssetId clip) {
   if (clip != m_Clip) {
      LeaveAsset([this, clip] {
         Show(clip);
      });
   }
   SetOpen(true);
   ImGui::SetWindowFocus(GetTitle().c_str());
}


void
ClipViewerPanel::Show(const AssetId clip) {
   m_Clip = clip;
   m_ClipName.clear();
   m_Source = {};
   m_Edited = {};
   m_Saved = {};
   m_SelectedEvent.reset();
   m_SelectedWarpWindow.reset();
   m_SelectedCurve.clear();
   m_LastEvent.clear();
   m_AreContactsStale = true;
   m_SelectedContact.reset();
   // A different model may be shown: let go of the last one's assets.
   m_Animation.ReleaseAssets();
   m_Preview.SetScene(Scene());
   BuildPreview();
   if (const AssetSource* source = m_Database.FindSource(m_Source)) {
      m_Saved = GetSavedMarkers(*source, m_ClipName);
      m_Edited = m_Saved;
   }
   m_History.Reset(m_Edited);
   m_EditDescription.clear();
}


void
ClipViewerPanel::BuildPreview() {
   // In place, so that a clip that was only recompiled is seen from where it was.
   Scene& scene = m_Preview.GetScene();
   scene = Scene();
   m_Character = {};
   m_Problem.clear();
   ResetRootMotion();

   const AssetInfo* clipInfo = m_Database.FindAsset(m_Clip);
   if (clipInfo == nullptr) {
      m_Problem = "The clip no longer exists. Its model may have been reimported without it.";
      return;
   }
   m_ClipName = clipInfo->name;
   m_Source = clipInfo->sourceId;
   const AssetSource* source = m_Database.FindSource(m_Source);
   if (source == nullptr) {
      m_Problem = "The clip's source no longer exists.";
      return;
   }
   const auto model = std::ranges::find(source->assets, AssetType::Model, &AssetInfo::type);
   if (model == source->assets.end()) {
      m_Problem = std::format("'{}' has no model to play its clip on.", Filesystem::ToUtf8(source->path.generic_u8string()));
      return;
   }
   m_Model = model->id;

   // Waited for, as opening a scene waits for its assets: a preview that appears complete is
   // worth the moment's pause after a double-click.
   try {
      // The handles are kept while the assets are used: the manager caches assets only while
      // a handle to them exists, so Wait on a temporary handle would leave a dangling reference.
      const AssetHandle<ModelAsset> modelHandle = m_Assets.Load<ModelAsset>(m_Model);
      const AssetHandle<ClipAsset> clipHandle = m_Assets.Load<ClipAsset>(m_Clip);
      const ModelAsset& modelAsset = modelHandle.Wait();
      const ClipAsset& clipAsset = clipHandle.Wait();

      AddLighting(scene);
      InstantiateModel(scene, modelAsset);
      // A model with several skeletons has an Animator for each. Only the one for the clip's
      // skeleton plays it; the others stand in their rest poses.
      scene.Each<Animator>([&](const Entity entity, Animator& animator) {
         const Entity skeleton = FindAnimatedSkeleton(scene, entity);
         if (m_Character.IsNull() && !skeleton.IsNull() && scene.Get<SkeletonPose>(skeleton).Skeleton == clipAsset.skeleton) {
            animator.Clip = m_Clip;
            m_Character = entity;
         } else {
            animator.Clip = {};
         }
      });
   } catch (const std::exception& e) {
      m_Problem = std::format("The clip or its model failed to load: {}", e.what());
      return;
   }
   if (m_Character.IsNull()) {
      m_Problem = "The clip's model has no skeleton the clip was made for.";
      return;
   }

   m_Animation.LoadAssets(scene);
   m_Animation.Update(scene, 0.0f, false);
   scene.UpdateWorldTransforms();
}


void
ClipViewerPanel::InvalidateAssets(const std::span<const AssetId> ids) {
   m_Animation.InvalidateAssets(ids);
   m_Preview.InvalidateAssets(ids);
   if (m_Clip.IsNull() || !(std::ranges::contains(ids, m_Clip) || std::ranges::contains(ids, m_Model))) {
      return;
   }
   m_AreContactsStale = true;
   // The model's hierarchy may have changed, so the preview is built again, carrying on from
   // where the clip was.
   std::optional<Animator> previous;
   if (const Animator* animator = FindAnimator()) {
      previous = *animator;
   }
   BuildPreview();
   m_UnpairedSkeleton = {};
   if (Animator* animator = FindAnimator(); animator && previous) {
      animator->Time = previous->Time;
      animator->PlaybackRate = previous->PlaybackRate;
      animator->Speed = previous->Speed;
      animator->IsLooping = previous->IsLooping;
      m_LastTime = animator->Time;
   }
}


void
ClipViewerPanel::Update(const float deltaTime) {
   if (!IsOpen() || m_Character.IsNull()) {
      return;
   }
   // The character stays where it stands: root motion is shown by moving the ground under it,
   // not applied (see the class comment). A time set since the last update, by scrubbing or
   // stepping, moves the ground too; the Animator's update does not count it.
   const ClipAsset* clipAsset = FindClipAsset();
   const bool hasRootMotion = clipAsset && clipAsset->clip.HasRootMotion();
   const auto moveRoot = [&](const rtm::vqvf& motion) {
      MoveRoot(m_IsMirrored ? MirrorTransform(motion) : motion);
   };
   if (const Animator* animator = FindAnimator(); animator && hasRootMotion && animator->Time != m_LastTime) {
      moveRoot(GetScrubMotion(clipAsset->clip, m_LastTime, animator->Time, animator->IsLooping));
   }
   m_Animation.Update(m_Preview.GetScene(), deltaTime, false);
   if (m_IsMirrored) {
      MirrorPreview();
   }
   if (const Animator* animator = FindAnimator()) {
      if (!animator->Events.empty()) {
         m_LastEvent = animator->Events.back().name;
      }
      if (hasRootMotion) {
         moveRoot(animator->RootMotion);
      }
      m_LastTime = animator->Time;
   }
   m_Preview.GetScene().UpdateWorldTransforms();
   if (hasRootMotion && m_IsRootMotionVisible) {
      UpdateTrail(deltaTime);
   } else {
      m_Trail.clear();
   }
}


void
ClipViewerPanel::Render(CommandList& commandList, const uint32_t inFlightIndex) {
   ScenePreview::Overlays overlays{.areSkeletonsVisible = m_IsSkeletonViewEnabled};
   if (m_IsRootMotionVisible) {
      // The ground, and the grid on it, is placed by the inverse of how far the character has
      // walked: the grid moves back as the character would move forwards.
      overlays.gridPlacement = MatrixFromTransform(Inverse(m_RootPlacement));
   }
   m_Preview.Render(commandList, inFlightIndex, overlays);
}


// Root motion is in the space of the skeleton's model, the entity its SkeletonPose is on, which
// may be turned or scaled within the character (a centimetre "Armature" lying on its back, say).
// With S the skeleton's world transform and M the motion, the motion in world space is
//
//    W = S^-1 M S
//
// (row vectors: into the skeleton's space, move, and back out), as AnimationSystem::
// ApplyRootMotion works it out for the Animator's entity. Root motion is relative to where the
// character faces, so each step is applied before the placement so far, as an entity's motion
// is applied before its Transform.
void
ClipViewerPanel::MoveRoot(const rtm::vqvf& motion) {
   const Scene& scene = m_Preview.GetScene();
   if (IsIdentity(motion) || !scene.IsValid(m_Character)) {
      return;
   }
   const Entity skeleton = FindAnimatedSkeleton(scene, m_Character);
   if (skeleton.IsNull()) {
      return;
   }
   const Transform skeletonWorld = scene.ComputeWorldTransform(skeleton);
   const Transform worldMotion = CombineTransforms(CombineTransforms(Inverse(skeletonWorld), Transform{.Translation = motion.translation, .Rotation = motion.rotation}), skeletonWorld);
   m_RootPlacement = CombineTransforms(worldMotion, m_RootPlacement);
   // Many small rotations multiplied together drift from unit length, and the scales, which
   // root motion never has, from 1.
   m_RootPlacement.Rotation = rtm::quat_normalize(m_RootPlacement.Rotation);
   m_RootPlacement.Scale = rtm::vector_set(1.0f);
}


// The animation system poses the skeleton afresh every update, so the pose it made is mirrored in
// place, after it, in model space, as the renderer reads it. Not by the Animator, which has no
// mirrored playback: the toggle is for looking at a clip, and nothing outside the viewer needs it.
void
ClipViewerPanel::MirrorPreview() {
   Scene& scene = m_Preview.GetScene();
   const Entity skeleton = scene.IsValid(m_Character) ? FindAnimatedSkeleton(scene, m_Character) : Entity{};
   if (skeleton.IsNull()) {
      return;
   }
   SkeletonPose& pose = scene.Get<SkeletonPose>(skeleton);
   const SkeletonAsset* skeletonAsset = m_Animation.FindSkeleton(pose.PoseSkeleton);
   if (skeletonAsset == nullptr || pose.ModelPose.size() != skeletonAsset->skeleton.GetJointCount()) {
      return;
   }
   m_MirroredPose.resize(pose.ModelPose.size());
   MirrorModelPose(skeletonAsset->skeleton, pose.ModelPose, m_MirroredPose);
   std::ranges::copy(m_MirroredPose, pose.ModelPose.begin());
}


const std::string&
ClipViewerPanel::FindUnpairedJoints() {
   const ClipAsset* clipAsset = FindClipAsset();
   if (clipAsset == nullptr || clipAsset->skeleton == m_UnpairedSkeleton) {
      return m_UnpairedJoints;
   }
   // Not found until the skeleton has loaded; the animation system loads it to play the clip.
   const SkeletonAsset* skeleton = m_Animation.FindSkeleton(clipAsset->skeleton);
   if (skeleton == nullptr) {
      return m_UnpairedJoints;
   }
   m_UnpairedSkeleton = clipAsset->skeleton;
   m_UnpairedJoints.clear();
   for (const uint16_t joint : skeleton->skeleton.FindUnpairedJoints()) {
      m_UnpairedJoints.append(m_UnpairedJoints.empty() ? "" : ", ").append(skeleton->skeleton.GetJointNames()[joint]);
   }
   return m_UnpairedJoints;
}


void
ClipViewerPanel::ResetRootMotion() {
   m_RootPlacement = {};
   m_LastTime = 0.0f;
   m_Trail.clear();
   m_SinceLastBreadcrumb = 0.0f;
}


rtm::vector4f
ClipViewerPanel::GetRootPosition() const {
   const Scene& scene = m_Preview.GetScene();
   const Entity skeleton = scene.IsValid(m_Character) ? FindAnimatedSkeleton(scene, m_Character) : Entity{};
   return skeleton.IsNull() ? rtm::vector_zero() : scene.ComputeWorldTransform(skeleton).Translation;
}


void
ClipViewerPanel::UpdateTrail(const float deltaTime) {
   for (Breadcrumb& breadcrumb : m_Trail) {
      breadcrumb.Age += deltaTime;
   }
   while (!m_Trail.empty() && m_Trail.front().Age >= s_BreadcrumbLifetime) {
      m_Trail.pop_front();
   }

   m_SinceLastBreadcrumb += deltaTime;
   if (m_SinceLastBreadcrumb < s_BreadcrumbInterval) {
      return;
   }
   m_SinceLastBreadcrumb = 0.0f;
   // The point under the character, which stays still in the world, taken onto the ground that
   // has slid beneath it.
   const rtm::vector4f position = rtm::matrix_mul_point3(GetRootPosition(), MatrixFromTransform(m_RootPlacement));
   // None while the character stands still, so a paused clip's trail fades away rather than
   // piling up where it stopped.
   constexpr float minimumSpacing = 1e-3f;
   if (!m_Trail.empty() && rtm::vector_length3(rtm::vector_sub(position, m_Trail.back().Position)) < minimumSpacing) {
      return;
   }
   m_Trail.push_back({.Position = position});
}


// The breadcrumbs are drawn over the image with ImGui rather than rendered into the scene: they
// are an editor overlay, not part of what is previewed, and a few dots need no pipeline of their
// own. The cost is that the character never hides them, which for marks on the ground behind it
// hardly matters.
void
ClipViewerPanel::DrawTrail(const ScenePreview::View& view) const {
   if (m_Trail.empty()) {
      return;
   }
   // From the ground, which has slid under the character, to the world the preview shows.
   const rtm::matrix3x4f groundToWorld = MatrixFromTransform(Inverse(m_RootPlacement));

   ImDrawList& drawList = *ImGui::GetWindowDrawList();
   drawList.PushClipRect(view.position, {view.position.x + view.size.x, view.position.y + view.size.y}, true);
   const float radius = 3_lp;
   std::optional<ImVec2> previous;
   for (const Breadcrumb& breadcrumb : m_Trail) {
      const std::optional<ImVec2> point = view.Project(rtm::matrix_mul_point3(breadcrumb.Position, groundToWorld));
      // In the selection outline's color, which stands out against the grid and the sky, fading
      // out over the breadcrumb's lifetime, faster towards the end.
      const float life = 1.0f - breadcrumb.Age / s_BreadcrumbLifetime;
      const ImU32 color = ImGui::GetColorU32(Theme::WithAlpha(Theme::SelectionOutline, life * life));
      if (point && previous) {
         drawList.AddLine(*previous, *point, color, 1.5f);
      }
      if (point) {
         drawList.AddCircleFilled(*point, radius, color);
      }
      previous = point;
   }
   drawList.PopClipRect();
}


Animator*
ClipViewerPanel::FindAnimator() {
   Scene& scene = m_Preview.GetScene();
   return scene.IsValid(m_Character) ? scene.TryGet<Animator>(m_Character) : nullptr;
}


const ClipAsset*
ClipViewerPanel::FindClipAsset() {
   return m_Clip.IsNull() ? nullptr : m_Animation.FindClip(m_Clip);
}


void
ClipViewerPanel::OnImGui(EditorContext&) {
   DrawUnappliedEditsPopup();
   const auto showMessage = [](const char* message) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextWrapped("%s", message);
   };
   if (m_Clip.IsNull()) {
      showMessage("Double-click a clip in the asset browser to view it here.");
      return;
   }
   if (!m_Problem.empty()) {
      showMessage(m_Problem.c_str());
      return;
   }
   const ClipAsset* clipAsset = FindClipAsset();
   if (clipAsset == nullptr || FindAnimator() == nullptr) {
      showMessage("The clip is loading, or failed to load (see the console).");
      return;
   }
   SyncMarkers();

   UpdateContacts(*clipAsset);
   const Clip& clip = clipAsset->clip;
   HandleShortcuts(clip);
   DrawToolbar(clip);

   // The preview takes what is left once the timeline and the marker lists have their room.
   const ImGuiStyle& style = ImGui::GetStyle();
   const float timelineHeight = ImGui::GetFrameHeight() * 3.0f + style.ItemSpacing.y;
   const float markersHeight = ImGui::GetFrameHeightWithSpacing() * 8.0f;
   DrawPreview(clip, std::max(ImGui::GetContentRegionAvail().y - timelineHeight - markersHeight, 64_lp));
   DrawTimeline(clip);
   DrawMarkers(clip);
   RecordEdit();
   OnHistoryAction(ReadHistoryShortcuts());

   if (std::exchange(m_IsApplyRequested, false)) {
      Apply();
   }
}


// As in the ragdoll editor (see RagdollEditorPanel::RecordEdit): once nothing is held (a flag
// dragged on the timeline, a name typed, a time dragged), markers that differ from the
// history's current step become a step.
void
ClipViewerPanel::RecordEdit() {
   if (ImGui::IsAnyItemActive() || m_Edited == m_History.GetCurrent()) {
      return;
   }
   std::string description = std::exchange(m_EditDescription, {});
   if (description.empty()) {
      description = DescribeMarkerEdit(m_History.GetCurrent(), m_Edited);
   }
   m_History.Record(std::move(description), m_Edited);
}


void
ClipViewerPanel::Undo() {
   if (m_History.CanUndo() && !ImGui::IsAnyItemActive()) {
      m_Edited = m_History.Undo();
      ForgetMissingSelection();
   }
}


void
ClipViewerPanel::Redo() {
   if (m_History.CanRedo() && !ImGui::IsAnyItemActive()) {
      m_Edited = m_History.Redo();
      ForgetMissingSelection();
   }
}


void
ClipViewerPanel::OnHistoryAction(const HistoryAction action) {
   if (action == HistoryAction::Undo) {
      Undo();
   } else if (action == HistoryAction::Redo) {
      Redo();
   }
}


void
ClipViewerPanel::ForgetMissingSelection() {
   if (m_SelectedEvent && *m_SelectedEvent >= m_Edited.events.size()) {
      m_SelectedEvent.reset();
   }
   if (m_SelectedWarpWindow && *m_SelectedWarpWindow >= m_Edited.warpWindows.size()) {
      m_SelectedWarpWindow.reset();
   }
}


// Space plays and pauses, the left and right arrows step a frame, and Home and End jump to the
// ends, while the panel has the focus and no text is being typed.
void
ClipViewerPanel::HandleShortcuts(const Clip& clip) {
   if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) || ImGui::GetIO().WantTextInput) {
      return;
   }
   Animator& animator = *FindAnimator();
   const auto currentFrame = static_cast<int64_t>(std::lround(animator.Time * static_cast<float>(GetLastFrame(clip))));
   if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
      if (animator.PlaybackRate == 0.0f) {
         Play(1.0f);
      } else {
         animator.PlaybackRate = 0.0f;
      }
   } else if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) {
      PauseAtFrame(clip, currentFrame - 1);
   } else if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) {
      PauseAtFrame(clip, currentFrame + 1);
   } else if (ImGui::IsKeyPressed(ImGuiKey_Home, false)) {
      PauseAtFrame(clip, 0);
   } else if (ImGui::IsKeyPressed(ImGuiKey_End, false)) {
      PauseAtFrame(clip, GetLastFrame(clip));
   }
}


// Stepping and jumping pause on a frame, so that it can be looked at. Stepping past an end of a
// looping clip comes round to the other end.
void
ClipViewerPanel::PauseAtFrame(const Clip& clip, int64_t frame) {
   Animator& animator = *FindAnimator();
   const int64_t lastFrame = GetLastFrame(clip);
   if (animator.IsLooping && lastFrame > 0) {
      frame = (frame % (lastFrame + 1) + lastFrame + 1) % (lastFrame + 1);
   }
   frame = std::clamp<int64_t>(frame, 0, lastFrame);
   animator.PlaybackRate = 0.0f;
   animator.Time = lastFrame == 0 ? 0.0f : static_cast<float>(frame) / static_cast<float>(lastFrame);
}


// A clip that does not loop, and has stopped at the end it is asked to play towards, starts again
// from the other end.
void
ClipViewerPanel::Play(const float direction) {
   Animator& animator = *FindAnimator();
   if (!animator.IsLooping && (direction > 0.0f ? animator.Time >= 1.0f : animator.Time <= 0.0f)) {
      animator.Time = direction > 0.0f ? 0.0f : 1.0f;
   }
   animator.PlaybackRate = direction;
}


void
ClipViewerPanel::DrawToolbar(const Clip& clip) {
   Animator& animator = *FindAnimator();
   const int64_t lastFrame = GetLastFrame(clip);
   const auto currentFrame = static_cast<int64_t>(std::lround(animator.Time * static_cast<float>(lastFrame)));

   // The way it is playing, if it is, is shown by which of reverse, pause and play is filled.
   const float buttonSpacing = 2_lp;
   const float groupSpacing = 12_lp;
   if (Widgets::IconButton("##First", DuotoneIcons::SkipBack, "First frame (Home)")) {
      PauseAtFrame(clip, 0);
   }
   ImGui::SameLine(0.0f, buttonSpacing);
   if (Widgets::IconButton("##Previous", DuotoneIcons::CaretLeft, "Previous frame (Left)")) {
      PauseAtFrame(clip, currentFrame - 1);
   }
   ImGui::SameLine(0.0f, buttonSpacing);
   if (Widgets::IconButton("##Reverse", DuotoneIcons::Rewind, "Play backwards", animator.PlaybackRate < 0.0f)) {
      Play(-1.0f);
   }
   ImGui::SameLine(0.0f, buttonSpacing);
   if (Widgets::IconButton("##Pause", DuotoneIcons::Pause, "Pause (Space)", animator.PlaybackRate == 0.0f)) {
      animator.PlaybackRate = 0.0f;
   }
   ImGui::SameLine(0.0f, buttonSpacing);
   if (Widgets::IconButton("##Play", DuotoneIcons::Play, "Play (Space)", animator.PlaybackRate > 0.0f)) {
      Play(1.0f);
   }
   ImGui::SameLine(0.0f, buttonSpacing);
   if (Widgets::IconButton("##Next", DuotoneIcons::CaretRight, "Next frame (Right)")) {
      PauseAtFrame(clip, currentFrame + 1);
   }
   ImGui::SameLine(0.0f, buttonSpacing);
   if (Widgets::IconButton("##Last", DuotoneIcons::SkipForward, "Last frame (End)")) {
      PauseAtFrame(clip, lastFrame);
   }

   ImGui::SameLine(0.0f, groupSpacing);
   if (Widgets::IconButton("##Loop", DuotoneIcons::Repeat, "Loop: start again from the beginning at the end, rather than stopping.", animator.IsLooping)) {
      animator.IsLooping = !animator.IsLooping;
   }
   ImGui::SameLine(0.0f, groupSpacing);
   ImGui::AlignTextToFramePadding();
   ImGui::TextUnformatted(PKZL_ICON_GAUGE);
   ImGui::SameLine(0.0f, buttonSpacing);
   ImGui::SetNextItemWidth(70_lp);
   Widgets::FloatValue("##Speed", animator.Speed, {.speed = 0.01f, .min = 0.0f, .max = 10.0f, .format = "%.2fx"});
   ImGui::SetItemTooltip("How fast the preview plays. Only the preview's: the clip itself has no speed.");

   ImGui::SameLine();
   const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
   ImGui::AlignTextToFramePadding();
   const float duration = clip.GetDuration();
   std::string status = std::format("Frame {} of {}, {:.2f} of {:.2f} s", currentFrame, lastFrame, animator.Time * duration, duration);
   if (clip.HasRootMotion()) {
      // The root track's last frame is how far one play of the clip moves the character.
      const rtm::vqvf& end = clip.GetRootMotion().back();
      const float distance = rtm::vector_length3(end.translation);
      const float degrees = 2.0f * std::acos(std::min(std::abs(rtm::quat_get_w(end.rotation)), 1.0f)) * 180.0f / std::numbers::pi_v<float>;
      status += std::format(". Root motion: {:.2f} m and {:.0f} degrees per play", distance, degrees);
   }
   if (!m_LastEvent.empty()) {
      status += std::format(". Last event: {}", m_LastEvent);
   }
   ImGui::TextUnformatted(status.c_str());
}


void
ClipViewerPanel::DrawPreview(const Clip& clip, const float height) {
   const std::optional<ScenePreview::View> view = m_Preview.BeginDraw({0.0f, height});
   if (!view) {
      return;
   }
   if (m_IsRootMotionVisible) {
      DrawTrail(*view);
   }
   m_Preview.EndDraw(false, {}, [&] {
      const float buttonSpacing = 2_lp;
      const float groupSpacing = 12_lp;
      const auto toggleButton = [](const char* id, const DuotoneIcon& icon, bool& isEnabled, const char* tooltip) {
         if (Widgets::IconButton(id, icon, tooltip, isEnabled)) {
            isEnabled = !isEnabled;
         }
      };
      toggleButton("##Skeleton", DuotoneIcons::Bone, m_IsSkeletonViewEnabled, "Skeleton: draw the skeleton's bones, and each joint's axes (x red, y green, z blue).");
      ImGui::SameLine(0.0f, buttonSpacing);
      if (Widgets::IconButton("##Mirror", DuotoneIcons::FlipHorizontal, "Mirror: show the clip left for right, pose and root motion, as a mirrored Play Clip plays it. A quick check that the rig mirrors well: its left and right joints are paired by name, and its rest pose should be symmetric.\n\nOnly the view is mirrored: warp windows, contacts and events stay as authored.", m_IsMirrored)) {
         m_IsMirrored = !m_IsMirrored;
         m_RootPlacement = {};
         m_Trail.clear();
      }
      if (m_IsMirrored) {
         if (const std::string& unpaired = FindUnpairedJoints(); !unpaired.empty()) {
            ImGui::SameLine(0.0f, buttonSpacing);
            ImGui::AlignTextToFramePadding();
            {
               const ScopedColor color(ImGuiCol_Text, Theme::Warning);
               ImGui::TextUnformatted(PKZL_ICON_WARNING);
            }
            ImGui::SetItemTooltip("These joints are named for one side, but no joint is named for the other, so mirrored they stay on their own side: %s.\n\nUsually a naming mismatch. Partners are found by _l/_r, .L/.R and Left/Right in the name.", unpaired.c_str());
         }
      }
      if (clip.HasRootMotion()) {
         ImGui::SameLine(0.0f, groupSpacing);
         toggleButton("##RootMotion", DuotoneIcons::Footprints, m_IsRootMotionVisible, "Root motion: keep the character in place and move the grid under it by the clip's root motion, leaving a trail where the root has been.");
         ImGui::SameLine(0.0f, buttonSpacing);
         if (Widgets::IconButton("##ResetRoot", DuotoneIcons::ArrowCounterClockwise, "Reset: put the grid back where it started.")) {
            m_RootPlacement = {};
            m_Trail.clear();
         }
      }
   });
}


// The timeline is three lanes: events at the top, marked by flags that can be dragged to move
// them; warp windows below them, as bars that can be dragged to move them, or by an end to
// change it; and the clip's frames at the bottom, with the playhead. Clicking or dragging
// anywhere but on a marker scrubs: the clip pauses, and shows the frame under the mouse.
// Everything snaps to frames, as a clip has nothing between them but interpolation; holding Alt
// lets go of the snapping. Double-clicking adds a warp window in the warp lane, and an event
// anywhere else.
void
ClipViewerPanel::DrawTimeline(const Clip& clip) {
   Animator& animator = *FindAnimator();
   const float duration = clip.GetDuration();
   const int64_t lastFrame = GetLastFrame(clip);
   const float laneHeight = ImGui::GetFrameHeight();
   const float width = ImGui::GetContentRegionAvail().x;
   const ImVec2 min = ImGui::GetCursorScreenPos();
   const ImVec2 max = {min.x + width, min.y + 3.0f * laneHeight};
   const float warpTop = min.y + laneHeight;
   const float trackTop = warpTop + laneHeight;
   // Keeps the ends of the clip clear of the edges, so that a flag there can still be grabbed.
   const float inset = ImGui::GetFontSize() * 0.5f;
   const float trackWidth = std::max(width - 2.0f * inset, 1.0f);
   const auto toX = [&](const float seconds) {
      return min.x + inset + (duration > 0.0f ? seconds / duration : 0.0f) * trackWidth;
   };
   const auto snap = [&](const float seconds) {
      return ImGui::GetIO().KeyAlt ? seconds : SnapToFrame(clip, seconds);
   };
   const auto toUnsnappedSeconds = [&](const float x) {
      return std::clamp((x - min.x - inset) / trackWidth, 0.0f, 1.0f) * duration;
   };
   const auto toSeconds = [&](const float x) {
      return snap(toUnsnappedSeconds(x));
   };

   ImGui::InvisibleButton("##Timeline", {width, max.y - min.y}, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
   const bool isHovered = ImGui::IsItemHovered();
   const ImVec2 mouse = ImGui::GetMousePos();
   const bool isInWarpLane = mouse.y >= warpTop && mouse.y < trackTop;
   const float flagHalfWidth = laneHeight * 0.3f;
   // How close to a window's end the mouse must be to grab the end rather than the window.
   const float edgeHalfWidth = ImGui::GetFontSize() * 0.3f;

   // The window under the mouse, in the warp lane: the selected one if it is there, as it is
   // drawn on top, or else the last drawn. Each end of it can be grabbed a little either side.
   std::optional<std::size_t> hoveredWindow;
   WarpWindowPart hoveredPart = WarpWindowPart::Whole;
   if (isHovered && isInWarpLane) {
      const auto findPart = [&](const ClipWarpWindow& window) -> std::optional<WarpWindowPart> {
         const float startX = toX(window.startTime);
         const float endX = toX(window.endTime);
         if (mouse.x < startX - edgeHalfWidth || mouse.x > endX + edgeHalfWidth) {
            return std::nullopt;
         }
         // A window too narrow to have a middle is grabbed by the end nearer the mouse.
         if (std::abs(mouse.x - endX) <= edgeHalfWidth && std::abs(mouse.x - endX) <= std::abs(mouse.x - startX)) {
            return WarpWindowPart::End;
         }
         if (std::abs(mouse.x - startX) <= edgeHalfWidth) {
            return WarpWindowPart::Start;
         }
         return WarpWindowPart::Whole;
      };
      for (std::size_t i = 0; i < m_Edited.warpWindows.size(); ++i) {
         if (const std::optional<WarpWindowPart> part = findPart(m_Edited.warpWindows[i]); part && (!hoveredWindow || hoveredWindow != m_SelectedWarpWindow)) {
            hoveredWindow = i;
            hoveredPart = *part;
         }
      }
   }

   // The flag under the mouse, outside the warp lane, the last drawn winning, as it is drawn on
   // top.
   std::optional<std::size_t> hoveredEvent;
   if (isHovered && !isInWarpLane) {
      for (std::size_t i = 0; i < m_Edited.events.size(); ++i) {
         if (std::abs(mouse.x - toX(m_Edited.events[i].time)) <= flagHalfWidth + 2.0f) {
            hoveredEvent = i;
         }
      }
   }

   if (ImGui::IsItemActivated() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
      if (hoveredWindow) {
         SelectWarpWindow(*hoveredWindow);
         m_DraggedWarpWindow = DraggedWarpWindow{.index = *hoveredWindow, .part = hoveredPart, .offset = toUnsnappedSeconds(mouse.x) - m_Edited.warpWindows[*hoveredWindow].startTime};
      } else if (hoveredEvent) {
         m_DraggedEvent = hoveredEvent;
         SelectEvent(*hoveredEvent);
      }
   }
   if (ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      if (m_DraggedWarpWindow && m_DraggedWarpWindow->index < m_Edited.warpWindows.size()) {
         ClipWarpWindow& window = m_Edited.warpWindows[m_DraggedWarpWindow->index];
         switch (m_DraggedWarpWindow->part) {
            case WarpWindowPart::Start:
               window.startTime = std::min(toSeconds(mouse.x), window.endTime);
               break;
            case WarpWindowPart::End:
               window.endTime = std::max(toSeconds(mouse.x), window.startTime);
               break;
            case WarpWindowPart::Whole: {
               // Moved as a whole, it keeps its length, and stops at the clip's ends.
               const float length = window.endTime - window.startTime;
               window.startTime = std::clamp(snap(toUnsnappedSeconds(mouse.x) - m_DraggedWarpWindow->offset), 0.0f, duration - length);
               window.endTime = window.startTime + length;
               break;
            }
         }
      } else if (m_DraggedEvent && *m_DraggedEvent < m_Edited.events.size()) {
         m_Edited.events[*m_DraggedEvent].time = toSeconds(mouse.x);
      } else {
         animator.PlaybackRate = 0.0f;
         animator.Time = duration > 0.0f ? toSeconds(mouse.x) / duration : 0.0f;
      }
   }
   if (!ImGui::IsItemActive()) {
      m_DraggedEvent.reset();
      m_DraggedWarpWindow.reset();
   }
   if (isHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
      if (isInWarpLane && !hoveredWindow) {
         AddWarpWindow(clip, toSeconds(mouse.x));
      } else if (!isInWarpLane && !hoveredEvent) {
         AddEvent(toSeconds(mouse.x));
      }
   }
   if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
      if (hoveredWindow) {
         SelectWarpWindow(*hoveredWindow);
         ImGui::OpenPopup("WarpWindowMenu");
      } else if (hoveredEvent) {
         SelectEvent(*hoveredEvent);
         ImGui::OpenPopup("EventMenu");
      }
   }
   if (ImGui::BeginPopup("EventMenu")) {
      if (ImGui::MenuItem(PKZL_ICON_TRASH " Delete Event") && m_SelectedEvent && *m_SelectedEvent < m_Edited.events.size()) {
         m_Edited.events.erase(m_Edited.events.begin() + static_cast<std::ptrdiff_t>(*m_SelectedEvent));
         m_SelectedEvent.reset();
      }
      ImGui::EndPopup();
   }
   if (ImGui::BeginPopup("WarpWindowMenu")) {
      if (ImGui::MenuItem(PKZL_ICON_TRASH " Delete Warp Window") && m_SelectedWarpWindow && *m_SelectedWarpWindow < m_Edited.warpWindows.size()) {
         m_Edited.warpWindows.erase(m_Edited.warpWindows.begin() + static_cast<std::ptrdiff_t>(*m_SelectedWarpWindow));
         m_SelectedWarpWindow.reset();
      }
      ImGui::EndPopup();
   }

   const WarpWindowPart cursorPart = m_DraggedWarpWindow ? m_DraggedWarpWindow->part : hoveredPart;
   if ((m_DraggedWarpWindow || hoveredWindow) && cursorPart != WarpWindowPart::Whole) {
      ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
   }
   if (hoveredWindow && !m_DraggedWarpWindow) {
      const ClipWarpWindow& window = m_Edited.warpWindows[*hoveredWindow];
      ImGui::SetTooltip("Warp window %s, %.2f s to %.2f s\nDrag to move it, or drag an end to change it; right-click to delete it.", window.name.c_str(), window.startTime, window.endTime);
   } else if (hoveredEvent && !m_DraggedEvent) {
      ImGui::SetTooltip("%s at %.2f s\nDrag to move it; right-click to delete it.", m_Edited.events[*hoveredEvent].name.c_str(), m_Edited.events[*hoveredEvent].time);
   } else if (isHovered && !ImGui::IsItemActive()) {
      ImGui::SetTooltip(isInWarpLane ? "Click or drag to scrub; double-click to add a warp window. Hold Alt to go between frames." : "Click or drag to scrub; double-click to add an event. Hold Alt to go between frames.");
   }

   ImDrawList& drawList = *ImGui::GetWindowDrawList();
   const float rounding = ImGui::GetStyle().FrameRounding;
   drawList.AddRectFilled({min.x, trackTop}, max, ImGui::GetColorU32(ImGuiCol_FrameBg), rounding);

   // A tick for every frame, where there is room for them, and a taller one, labelled, at every
   // whole second.
   const ImU32 tickColor = ImGui::GetColorU32(Theme::TextMuted);
   if (lastFrame > 0 && trackWidth / static_cast<float>(lastFrame) >= 4.0f) {
      for (int64_t frame = 0; frame <= lastFrame; ++frame) {
         const float x = min.x + inset + trackWidth * static_cast<float>(frame) / static_cast<float>(lastFrame);
         drawList.AddLine({x, max.y - laneHeight * 0.25f}, {x, max.y}, tickColor);
      }
   }
   for (int second = 0; static_cast<float>(second) <= duration; ++second) {
      const float x = toX(static_cast<float>(second));
      drawList.AddLine({x, trackTop}, {x, max.y}, tickColor);
      const std::string label = std::format("{}s", second);
      drawList.AddText({x + 3.0f, trackTop + 1.0f}, tickColor, label.c_str());
   }

   // Warp windows are bars in their lane, named where there is room, grey unless hovered or
   // selected. The selected one is drawn last, on top, and shades the frames it covers, so that
   // the playhead can be seen going through it.
   const auto drawWindow = [&](const std::size_t i) {
      const ClipWarpWindow& window = m_Edited.warpWindows[i];
      const bool isSelected = i == m_SelectedWarpWindow;
      const ImVec4 color = isSelected ? Theme::Accent : (i == hoveredWindow ? Theme::Text : Theme::TextMuted);
      const ImVec2 barMin = {toX(window.startTime), warpTop + 3.0f};
      // At least a couple of pixels wide, so that a window of no length can still be seen.
      const ImVec2 barMax = {std::max(toX(window.endTime), barMin.x + 2.0f), trackTop - 3.0f};
      drawList.AddRectFilled(barMin, barMax, ImGui::GetColorU32(Theme::WithAlpha(color, isSelected ? 0.45f : 0.25f)), rounding);
      drawList.AddRect(barMin, barMax, ImGui::GetColorU32(color), rounding, isSelected ? 2.0f : 1.0f);
      drawList.PushClipRect(barMin, barMax, true);
      const std::string label = window.contactJoint.empty() ? window.name : std::format("{} ({})", window.name, window.contactJoint);
      drawList.AddText({barMin.x + 4.0f, barMin.y + (barMax.y - barMin.y - ImGui::GetFontSize()) * 0.5f}, ImGui::GetColorU32(Theme::Text), label.c_str());
      drawList.PopClipRect();
      if (isSelected) {
         drawList.AddRectFilled({barMin.x, trackTop}, {barMax.x, max.y}, ImGui::GetColorU32(Theme::WithAlpha(Theme::Accent, 0.2f)));
      }
   };
   for (std::size_t i = 0; i < m_Edited.warpWindows.size(); ++i) {
      if (i != m_SelectedWarpWindow) {
         drawWindow(i);
      }
   }
   if (m_SelectedWarpWindow && *m_SelectedWarpWindow < m_Edited.warpWindows.size()) {
      drawWindow(*m_SelectedWarpWindow);
   }

   // The selected contact shades the frames its joint is planted for.
   if (m_SelectedContact && *m_SelectedContact < m_Contacts.size()) {
      const ClipContact& contact = m_Contacts[*m_SelectedContact];
      const float startX = toX(contact.startTime);
      drawList.AddRectFilled({startX, trackTop}, {std::max(toX(contact.endTime), startX + 2.0f), max.y}, ImGui::GetColorU32(Theme::WithAlpha(Theme::Playing, 0.3f)));
   }

   // The selected curve is drawn over the frames, from the bottom of the lane at 0 (or its lowest
   // value, below that) to the top at 1 (or its highest).
   if (!m_SelectedCurve.empty()) {
      const std::vector<ClipCurve> curves = GetShownCurves(clip);
      if (const auto curve = std::ranges::find(curves, m_SelectedCurve, &ClipCurve::name); curve != curves.end()) {
         const auto [lowest, highest] = std::ranges::minmax(curve->values);
         const float bottom = std::min(lowest, 0.0f);
         const float range = std::max(highest, 1.0f) - bottom;
         std::vector<ImVec2> points;
         for (int64_t frame = 0; frame <= lastFrame; ++frame) {
            const float value = curve->values.size() == 1 ? curve->values.front() : curve->values[static_cast<std::size_t>(frame)];
            const float seconds = lastFrame > 0 ? duration * static_cast<float>(frame) / static_cast<float>(lastFrame) : 0.0f;
            points.push_back({toX(seconds), max.y - 2.0f - ((value - bottom) / range * (laneHeight - 4.0f))});
         }
         drawList.AddPolyline(points.data(), static_cast<int>(points.size()), ImGui::GetColorU32(Theme::Playing), 2.0f);
      }
   }

   // The playhead stays in the frame lane, under the markers, so that it never hides one.
   const float playheadX = toX(animator.Time * duration);
   drawList.AddLine({playheadX, trackTop}, {playheadX, max.y}, ImGui::GetColorU32(Theme::Accent), 2.0f);

   // Flags hang from the top of the event lane, with a line down across the track. They are
   // grey, lighter when hovered; only the selected one is coloured, and drawn last, on top.
   const auto drawFlag = [&](const std::size_t i) {
      const float x = toX(m_Edited.events[i].time);
      const bool isSelected = i == m_SelectedEvent;
      const ImU32 color = ImGui::GetColorU32(isSelected ? Theme::Accent : (i == hoveredEvent ? Theme::Text : Theme::TextMuted));
      drawList.AddTriangleFilled({x - flagHalfWidth, min.y + 2.0f}, {x + flagHalfWidth, min.y + 2.0f}, {x, warpTop - 2.0f}, color);
      drawList.AddLine({x, warpTop - 2.0f}, {x, max.y}, color, isSelected ? 2.0f : 1.0f);
   };
   for (std::size_t i = 0; i < m_Edited.events.size(); ++i) {
      if (i != m_SelectedEvent) {
         drawFlag(i);
      }
   }
   if (m_SelectedEvent && *m_SelectedEvent < m_Edited.events.size()) {
      drawFlag(*m_SelectedEvent);
   }
}


void
ClipViewerPanel::AddEvent(const float seconds) {
   m_Edited.events.push_back({.name = std::format("Event {}", m_Edited.events.size() + 1), .time = seconds});
   SelectEvent(m_Edited.events.size() - 1);
}


// A new window starts at seconds and lasts a quarter of a second, or to the clip's end if that
// comes first: long enough to grab and stretch to the move it is for.
void
ClipViewerPanel::AddWarpWindow(const Clip& clip, const float seconds) {
   const float duration = clip.GetDuration();
   const float startTime = std::clamp(seconds, 0.0f, duration);
   const float endTime = std::max(SnapToFrame(clip, std::min(startTime + 0.25f, duration)), startTime);
   m_Edited.warpWindows.push_back({.name = std::format("Warp {}", m_Edited.warpWindows.size() + 1), .startTime = startTime, .endTime = endTime});
   SelectWarpWindow(m_Edited.warpWindows.size() - 1);
}


void
ClipViewerPanel::SelectEvent(const std::size_t index) {
   m_SelectedEvent = index;
   m_SelectedWarpWindow.reset();
   m_ShownList = MarkerList::Events;
}


void
ClipViewerPanel::SelectWarpWindow(const std::size_t index) {
   m_SelectedWarpWindow = index;
   m_SelectedEvent.reset();
   m_ShownList = MarkerList::WarpWindows;
}


void
ClipViewerPanel::DrawMarkers(const Clip& clip) {
   Animator& animator = *FindAnimator();
   const float playhead = SnapToFrame(clip, animator.Time * clip.GetDuration());

   if (ImGui::Button(PKZL_ICON_PLUS " Add Event")) {
      AddEvent(playhead);
   }
   ImGui::SetItemTooltip("Add an event at the playhead.");
   ImGui::SameLine();
   if (ImGui::Button(PKZL_ICON_PLUS " Add Warp Window")) {
      AddWarpWindow(clip, playhead);
   }
   ImGui::SetItemTooltip("Add a warp window starting at the playhead: a stretch of the clip whose root motion gameplay can bend to reach a target, such as a ledge.");
   ImGui::SameLine();
   OnHistoryAction(DrawHistoryButtons(m_History));
   ImGui::SameLine();
   if (m_Edited != m_Saved) {
      const bool isBeingCompiled = m_Database.IsCompiling(m_Source);
      {
         const ScopedDisabled disabled(isBeingCompiled);
         if (ImGui::Button(PKZL_ICON_CHECK " Apply & Reimport")) {
            m_IsApplyRequested = true;
         }
      }
      ImGui::SetItemTooltip(isBeingCompiled ? "The model is being compiled. The changes can be applied once that is done." : "Save the events, warp windows and curves to the model's .meta file, and reimport it with them.");
      ImGui::SameLine();
      if (ImGui::Button(PKZL_ICON_ARROW_COUNTER_CLOCKWISE " Revert")) {
         m_Edited = m_Saved;
         m_EditDescription = "Revert";
         m_SelectedEvent.reset();
         m_SelectedWarpWindow.reset();
      }
      ImGui::SetItemTooltip("Go back to the saved events, warp windows and curves. Undo brings the edits back.");
      ImGui::SameLine();
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted("Not applied");
   }

   if (!ImGui::BeginTabBar("Markers")) {
      return;
   }
   const auto tabFlags = [&](const MarkerList list) {
      return m_ShownList == list ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
   };
   const std::string eventsLabel = std::format("Events ({})###Events", m_Edited.events.size());
   if (ImGui::BeginTabItem(eventsLabel.c_str(), nullptr, tabFlags(MarkerList::Events))) {
      DrawEventTable(clip);
      ImGui::EndTabItem();
   }
   const std::string windowsLabel = std::format("Warp Windows ({})###WarpWindows", m_Edited.warpWindows.size());
   if (ImGui::BeginTabItem(windowsLabel.c_str(), nullptr, tabFlags(MarkerList::WarpWindows))) {
      DrawWarpWindowTable(clip);
      ImGui::EndTabItem();
   }
   const std::string contactsLabel = std::format("Contacts ({})###Contacts", m_Contacts.size());
   if (ImGui::BeginTabItem(contactsLabel.c_str())) {
      DrawContactTable(clip);
      ImGui::EndTabItem();
   }
   const std::string curvesLabel = std::format("Curves ({})###Curves", GetShownCurves(clip).size());
   if (ImGui::BeginTabItem(curvesLabel.c_str())) {
      DrawCurves(clip);
      ImGui::EndTabItem();
   }
   m_ShownList.reset();
   ImGui::EndTabBar();
}


void
ClipViewerPanel::DrawEventTable(const Clip& clip) {
   Animator& animator = *FindAnimator();
   const float duration = clip.GetDuration();
   const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV;
   if (!ImGui::BeginTable("Events", 3, flags, ImGui::GetContentRegionAvail())) {
      return;
   }
   ImGui::TableSetupScrollFreeze(0, 1);
   ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 0.6f);
   ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthStretch, 0.4f);
   ImGui::TableSetupColumn("##Actions", ImGuiTableColumnFlags_WidthFixed);
   ImGui::TableHeadersRow();

   std::optional<std::size_t> removed;
   for (std::size_t i = 0; i < m_Edited.events.size(); ++i) {
      const ScopedId id(static_cast<int>(i));
      ClipEvent& event = m_Edited.events[i];
      ImGui::TableNextRow();
      const SelectedRowColors colors(i == m_SelectedEvent);
      ImGui::TableNextColumn();
      ImGui::SetNextItemWidth(-FLT_MIN);
      Widgets::TextValue("##Name", event.name, "Event name");
      if (ImGui::IsItemActivated()) {
         SelectEvent(i);
      }
      ImGui::TableNextColumn();
      ImGui::SetNextItemWidth(-FLT_MIN);
      if (Widgets::FloatValue("##Time", event.time, {.speed = 0.01f, .min = 0.0f, .max = duration, .format = "%.2f s"})) {
         event.time = std::clamp(event.time, 0.0f, duration);
      }
      if (ImGui::IsItemActivated()) {
         SelectEvent(i);
      }
      ImGui::TableNextColumn();
      if (ImGui::SmallButton(PKZL_ICON_ARROW_RIGHT " Go to")) {
         SelectEvent(i);
         animator.PlaybackRate = 0.0f;
         animator.Time = duration > 0.0f ? event.time / duration : 0.0f;
      }
      ImGui::SetItemTooltip("Pause the clip at the event.");
      ImGui::SameLine();
      if (ImGui::SmallButton(PKZL_ICON_X)) {
         removed = i;
      }
      ImGui::SetItemTooltip("Remove the event");
   }
   ImGui::EndTable();
   if (removed) {
      m_Edited.events.erase(m_Edited.events.begin() + static_cast<std::ptrdiff_t>(*removed));
      m_SelectedEvent.reset();
   }
}


// A window's name is the warp target gameplay sets for it (Animator::WarpTargets). Its start
// cannot be moved past its end, nor its end before its start.
void
ClipViewerPanel::DrawWarpWindowTable(const Clip& clip) {
   Animator& animator = *FindAnimator();
   const float duration = clip.GetDuration();
   const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV;
   const ClipAsset* clipAsset = FindClipAsset();
   const SkeletonAsset* skeleton = clipAsset != nullptr ? m_Animation.FindSkeleton(clipAsset->skeleton) : nullptr;
   if (!ImGui::BeginTable("WarpWindows", 7, flags, ImGui::GetContentRegionAvail())) {
      return;
   }
   ImGui::TableSetupScrollFreeze(0, 1);
   ImGui::TableSetupColumn("Target", ImGuiTableColumnFlags_WidthStretch, 0.3f);
   ImGui::TableSetupColumn("Start", ImGuiTableColumnFlags_WidthStretch, 0.2f);
   ImGui::TableSetupColumn("End", ImGuiTableColumnFlags_WidthStretch, 0.2f);
   ImGui::TableSetupColumn("Aims", ImGuiTableColumnFlags_WidthStretch, 0.3f);
   ImGui::TableSetupColumn("Move", ImGuiTableColumnFlags_WidthFixed);
   ImGui::TableSetupColumn("Turn", ImGuiTableColumnFlags_WidthFixed);
   ImGui::TableSetupColumn("##Actions", ImGuiTableColumnFlags_WidthFixed);
   ImGui::TableHeadersRow();

   std::optional<std::size_t> removed;
   for (std::size_t i = 0; i < m_Edited.warpWindows.size(); ++i) {
      const ScopedId id(static_cast<int>(i));
      ClipWarpWindow& window = m_Edited.warpWindows[i];
      ImGui::TableNextRow();
      const SelectedRowColors colors(i == m_SelectedWarpWindow);
      const auto selectIfActivated = [&] {
         if (ImGui::IsItemActivated()) {
            SelectWarpWindow(i);
         }
      };
      ImGui::TableNextColumn();
      ImGui::SetNextItemWidth(-FLT_MIN);
      Widgets::TextValue("##Name", window.name, "Warp target name");
      ImGui::SetItemTooltip("The name of the warp target gameplay sets on the Animator for this window to reach.");
      selectIfActivated();
      ImGui::TableNextColumn();
      ImGui::SetNextItemWidth(-FLT_MIN);
      if (Widgets::FloatValue("##Start", window.startTime, {.speed = 0.01f, .min = 0.0f, .max = window.endTime, .format = "%.2f s"})) {
         window.startTime = std::clamp(window.startTime, 0.0f, window.endTime);
      }
      selectIfActivated();
      ImGui::TableNextColumn();
      ImGui::SetNextItemWidth(-FLT_MIN);
      if (Widgets::FloatValue("##End", window.endTime, {.speed = 0.01f, .min = window.startTime, .max = duration, .format = "%.2f s"})) {
         window.endTime = std::clamp(window.endTime, window.startTime, duration);
      }
      selectIfActivated();
      // The root, or the joint whose contact the target is for (see "Contacts" in
      // Animation/MotionWarping.h).
      ImGui::TableNextColumn();
      ImGui::SetNextItemWidth(-FLT_MIN);
      if (ImGui::BeginCombo("##Aims", window.contactJoint.empty() ? "Root" : window.contactJoint.c_str())) {
         SelectWarpWindow(i);
         if (ImGui::Selectable("Root", window.contactJoint.empty())) {
            window.contactJoint.clear();
         }
         if (skeleton != nullptr) {
            for (const std::string& name : skeleton->skeleton.GetJointNames()) {
               if (ImGui::Selectable(name.c_str(), name == window.contactJoint)) {
                  window.contactJoint = name;
               }
            }
         }
         ImGui::EndCombo();
      }
      Widgets::ItemTooltip("What the target says the position of, when the window ends: the root, or a joint, such as the foot that lands on a step. Aimed at a joint, the target is where that joint lands, and the character ends wherever puts it there.\n\nThe Contacts tab sets this, and the window's end, from a contact.");
      ImGui::TableNextColumn();
      if (ImGui::Checkbox("##Move", &window.isTranslationWarped)) {
         SelectWarpWindow(i);
      }
      ImGui::SetItemTooltip("Move the character so that it ends the window at the target's position.");
      ImGui::TableNextColumn();
      if (ImGui::Checkbox("##Turn", &window.isRotationWarped)) {
         SelectWarpWindow(i);
      }
      ImGui::SetItemTooltip("Turn the character so that it ends the window facing the way the target faces.");
      ImGui::TableNextColumn();
      if (ImGui::SmallButton(PKZL_ICON_ARROW_RIGHT " Go to")) {
         SelectWarpWindow(i);
         animator.PlaybackRate = 0.0f;
         animator.Time = duration > 0.0f ? window.startTime / duration : 0.0f;
      }
      ImGui::SetItemTooltip("Pause the clip at the window's start.");
      ImGui::SameLine();
      if (ImGui::SmallButton(PKZL_ICON_X)) {
         removed = i;
      }
      ImGui::SetItemTooltip("Remove the warp window");
   }
   ImGui::EndTable();
   if (removed) {
      m_Edited.warpWindows.erase(m_Edited.warpWindows.begin() + static_cast<std::ptrdiff_t>(*removed));
      m_SelectedWarpWindow.reset();
   }
}


std::vector<ClipCurve>
ClipViewerPanel::GetShownCurves(const Clip& clip) const {
   std::vector<ClipCurve> curves;
   for (const KeyedCurve& curve : m_Edited.curves) {
      curves.push_back(MakeClipCurve(curve, clip.GetDuration(), clip.GetFrameCount()));
   }
   // The clip still has the saved curves in it, including any since removed or renamed here.
   for (const ClipCurve& curve : clip.GetCurves()) {
      if (!std::ranges::contains(m_Edited.curves, curve.name, &KeyedCurve::name) && !std::ranges::contains(m_Saved.curves, curve.name, &KeyedCurve::name)) {
         curves.push_back(curve);
      }
   }
   std::ranges::stable_sort(curves, {}, &ClipCurve::name);
   return curves;
}


// The curves on the left, and the keys of the selected one, if it was written by hand, on the right.
void
ClipViewerPanel::DrawCurves(const Clip& clip) {
   const Animator& animator = *FindAnimator();
   const float seconds = animator.Time * clip.GetDuration();
   const std::vector<ClipCurve> curves = GetShownCurves(clip);
   if (ImGui::Button(PKZL_ICON_PLUS " Add Curve")) {
      std::size_t number = m_Edited.curves.size() + 1;
      const auto isUsed = [&](const std::string& name) {
         return std::ranges::contains(curves, name, &ClipCurve::name);
      };
      while (isUsed(std::format("Curve {}", number))) {
         ++number;
      }
      m_Edited.curves.push_back({.name = std::format("Curve {}", number), .keys = {{.time = SnapToFrame(clip, seconds)}}});
      m_SelectedCurve = m_Edited.curves.back().name;
   }
   ImGui::SetItemTooltip("Add a curve: a named number that changes over the clip, blended with its pose, for gameplay and systems such as foot placement to read.");

   const bool areKeysShown = std::ranges::contains(m_Edited.curves, m_SelectedCurve, &KeyedCurve::name);
   const ImVec2 available = ImGui::GetContentRegionAvail();
   const float listWidth = areKeysShown ? available.x * 0.6f : available.x;
   const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV;
   std::optional<std::string> removed;
   if (ImGui::BeginTable("Curves", 4, flags, {listWidth, available.y})) {
      ImGui::TableSetupScrollFreeze(0, 1);
      ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 0.5f);
      ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 0.2f);
      ImGui::TableSetupColumn("From", ImGuiTableColumnFlags_WidthStretch, 0.3f);
      ImGui::TableSetupColumn("##Actions", ImGuiTableColumnFlags_WidthFixed);
      ImGui::TableHeadersRow();
      for (std::size_t i = 0; i < curves.size(); ++i) {
         const ScopedId id(static_cast<int>(i));
         const ClipCurve& curve = curves[i];
         const bool isWritten = std::ranges::contains(m_Edited.curves, curve.name, &KeyedCurve::name);
         ImGui::TableNextRow();
         const SelectedRowColors colors(curve.name == m_SelectedCurve);
         ImGui::TableNextColumn();
         if (ImGui::Selectable(curve.name.c_str())) {
            m_SelectedCurve = curve.name;
         }
         ImGui::TableNextColumn();
         ImGui::Text("%.2f", SampleCurve(clip, curve, seconds));
         ImGui::TableNextColumn();
         ImGui::TextUnformatted(isWritten ? "Keys" : "Import");
         ImGui::TableNextColumn();
         if (isWritten) {
            if (ImGui::SmallButton(PKZL_ICON_X)) {
               removed = curve.name;
            }
            ImGui::SetItemTooltip("Remove the curve. One found at import that it replaced comes back once applied.");
         } else {
            if (ImGui::SmallButton("Edit")) {
               m_Edited.curves.push_back(MakeKeyedCurve(curve, clip.GetDuration()));
               m_SelectedCurve = curve.name;
            }
            ImGui::SetItemTooltip("Replace the curve found at import with keys that can be edited, starting from the same values.");
         }
      }
      ImGui::EndTable();
   }
   if (areKeysShown) {
      ImGui::SameLine();
      // Looked up only now, as a click in the list may have selected another curve, perhaps one found
      // at import, which has no keys to draw.
      if (const auto edited = std::ranges::find(m_Edited.curves, m_SelectedCurve, &KeyedCurve::name); edited != m_Edited.curves.end()) {
         DrawCurveKeys(clip, *edited);
      }
   }
   if (removed) {
      std::erase_if(m_Edited.curves, [&](const KeyedCurve& curve) {
         return curve.name == *removed;
      });
   }
}


void
ClipViewerPanel::DrawCurveKeys(const Clip& clip, KeyedCurve& curve) {
   Animator& animator = *FindAnimator();
   const float duration = clip.GetDuration();
   const float playhead = SnapToFrame(clip, animator.Time * duration);
   if (!ImGui::BeginChild("CurveKeys")) {
      ImGui::EndChild();
      return;
   }
   // Renamed once the typing is done, and only to a name no other curve has, as curves are told
   // apart by name.
   std::string name = curve.name;
   ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
   ImGui::InputTextWithHint("##Name", "Curve name", &name, ImGuiInputTextFlags_EnterReturnsTrue);
   if (ImGui::IsItemDeactivatedAfterEdit() && !name.empty() && !std::ranges::contains(m_Edited.curves, name, &KeyedCurve::name)) {
      curve.name = name;
      m_SelectedCurve = name;
   }
   ImGui::SameLine();
   if (ImGui::Button(PKZL_ICON_PLUS " Add Key")) {
      const float value = SampleCurve(clip, MakeClipCurve(curve, duration, clip.GetFrameCount()), playhead);
      curve.keys.push_back({.time = playhead, .value = value});
      std::ranges::stable_sort(curve.keys, {}, &CurveKey::time);
   }
   ImGui::SetItemTooltip("Add a key at the playhead, with the value the curve has there.");

   const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV;
   std::optional<std::size_t> removed;
   bool isSortNeeded = false;
   if (ImGui::BeginTable("Keys", 3, flags, ImGui::GetContentRegionAvail())) {
      ImGui::TableSetupScrollFreeze(0, 1);
      ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthStretch);
      ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
      ImGui::TableSetupColumn("##Actions", ImGuiTableColumnFlags_WidthFixed);
      ImGui::TableHeadersRow();
      for (std::size_t i = 0; i < curve.keys.size(); ++i) {
         const ScopedId id(static_cast<int>(i));
         CurveKey& key = curve.keys[i];
         ImGui::TableNextRow();
         ImGui::TableNextColumn();
         ImGui::SetNextItemWidth(-FLT_MIN);
         if (Widgets::FloatValue("##Time", key.time, {.speed = 0.01f, .min = 0.0f, .max = duration, .format = "%.2f s"})) {
            key.time = std::clamp(key.time, 0.0f, duration);
         }
         // Not while it is dragged, which would swap the key being held for another.
         isSortNeeded = isSortNeeded || ImGui::IsItemDeactivatedAfterEdit();
         ImGui::TableNextColumn();
         ImGui::SetNextItemWidth(-FLT_MIN);
         Widgets::FloatValue("##Value", key.value, {.speed = 0.01f, .format = "%.2f"});
         ImGui::TableNextColumn();
         if (ImGui::SmallButton(PKZL_ICON_ARROW_RIGHT " Go to")) {
            animator.PlaybackRate = 0.0f;
            animator.Time = duration > 0.0f ? key.time / duration : 0.0f;
         }
         ImGui::SetItemTooltip("Pause the clip at the key.");
         ImGui::SameLine();
         if (ImGui::SmallButton(PKZL_ICON_X)) {
            removed = i;
         }
         ImGui::SetItemTooltip("Remove the key");
      }
      ImGui::EndTable();
   }
   if (removed) {
      curve.keys.erase(curve.keys.begin() + static_cast<std::ptrdiff_t>(*removed));
   }
   if (isSortNeeded) {
      std::ranges::stable_sort(curve.keys, {}, &CurveKey::time);
   }
   ImGui::EndChild();
}


void
ClipViewerPanel::UpdateContacts(const ClipAsset& clipAsset) {
   if (!m_AreContactsStale) {
      return;
   }
   // Not found until the skeleton has loaded; the animation system loads it to play the clip.
   const SkeletonAsset* skeleton = m_Animation.FindSkeleton(clipAsset.skeleton);
   if (skeleton == nullptr) {
      return;
   }
   if (clipAsset.skeleton != m_ContactSkeleton) {
      m_ContactSkeleton = clipAsset.skeleton;
      m_ContactJoints = FindLikelyContactJoints(skeleton->skeleton);
   }
   std::erase_if(m_ContactJoints, [&](const uint16_t joint) {
      return joint >= skeleton->skeleton.GetJointCount();
   });
   try {
      m_Contacts = FindClipContacts(clipAsset.clip, skeleton->skeleton, m_ContactJoints, m_ContactSettings);
   } catch (const std::exception& e) {
      PKZL_LOG_ERROR("Could not find the contacts of clip '{}': {}", clipAsset.name, e.what());
      m_Contacts.clear();
   }
   if (m_SelectedContact && *m_SelectedContact >= m_Contacts.size()) {
      m_SelectedContact.reset();
   }
   m_AreContactsStale = false;
}


// The thresholds, the joints to watch and copying sit above the list: changing any of them finds
// the contacts again at once, so the effect of a threshold can be seen as it is dragged.
void
ClipViewerPanel::DrawContactTable(const Clip& clip) {
   const SkeletonAsset* skeleton = m_Animation.FindSkeleton(m_ContactSkeleton);
   if (skeleton == nullptr) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextUnformatted("The clip's skeleton is loading.");
      return;
   }
   const std::span<const std::string> names = skeleton->skeleton.GetJointNames();

   if (ImGui::Button(std::format(PKZL_ICON_BONE " Joints ({})", m_ContactJoints.size()).c_str())) {
      ImGui::OpenPopup("ContactJoints");
   }
   ImGui::SetItemTooltip("Choose the joints to look for contacts of. They start as the skeleton's hands, feet and toes.");
   if (ImGui::BeginPopup("ContactJoints")) {
      ImGui::BeginChild("Joints", {ImGui::GetFontSize() * 14.0f, ImGui::GetTextLineHeightWithSpacing() * 16.0f});
      for (uint16_t joint = 0; joint < names.size(); ++joint) {
         const auto found = std::ranges::find(m_ContactJoints, joint);
         bool isWatched = found != m_ContactJoints.end();
         const ScopedId id(static_cast<int>(joint));
         if (ImGui::Checkbox(names[joint].c_str(), &isWatched)) {
            if (isWatched) {
               m_ContactJoints.insert(std::ranges::upper_bound(m_ContactJoints, joint), joint);
            } else {
               m_ContactJoints.erase(found);
            }
            m_AreContactsStale = true;
         }
      }
      ImGui::EndChild();
      ImGui::EndPopup();
   }
   ImGui::SameLine();
   ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
   if (Widgets::FloatValue("##MaxSpeed", m_ContactSettings.maxSpeed, {.speed = 0.01f, .min = 0.01f, .max = 10.0f, .format = "%.2f m/s"})) {
      m_AreContactsStale = true;
   }
   ImGui::SetItemTooltip("A planted joint moves across the ground slower than this.");
   ImGui::SameLine();
   ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
   if (Widgets::FloatValue("##MaxVerticalSpeed", m_ContactSettings.maxVerticalSpeed, {.speed = 0.01f, .min = 0.01f, .max = 10.0f, .format = "%.2f m/s up"})) {
      m_AreContactsStale = true;
   }
   ImGui::SetItemTooltip("A planted joint moves up or down slower than this. Looser than across the ground, as hands are often authored creeping up a ledge as the body pulls up over them.");
   ImGui::SameLine();
   ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
   if (Widgets::FloatValue("##MinDuration", m_ContactSettings.minDuration, {.speed = 0.005f, .min = 0.0f, .max = 2.0f, .format = "%.2f s"})) {
      m_AreContactsStale = true;
   }
   ImGui::SetItemTooltip("A contact lasts at least this long: shorter stillness, such as a swinging limb turning round, is left out.");
   ImGui::SameLine();
   {
      const bool isDefault = m_ContactSettings == ContactSettings{} && m_ContactJoints == FindLikelyContactJoints(skeleton->skeleton);
      const ScopedDisabled disabled(isDefault);
      if (ImGui::Button(PKZL_ICON_ARROW_COUNTER_CLOCKWISE " Reset")) {
         m_ContactSettings = {};
         m_ContactJoints = FindLikelyContactJoints(skeleton->skeleton);
         m_AreContactsStale = true;
      }
   }
   ImGui::SetItemTooltip("Go back to the default thresholds and the skeleton's hands, feet and toes.");
   ImGui::SameLine();
   if (ImGui::Button(PKZL_ICON_COPY " Copy")) {
      std::string table = "| Joint | Frames | Seconds | From root (x, y, z) | In clip (x, y, z) | Slide |\n|---|---|---|---|---|---|\n";
      for (const ClipContact& contact : m_Contacts) {
         table += std::format("| {} | {}-{} | {:.2f}-{:.2f} | {:.2f}, {:.2f}, {:.2f} | {:.2f}, {:.2f}, {:.2f} | {:.2f} |\n", names[contact.joint], contact.startFrame, contact.endFrame, contact.startTime, contact.endTime, contact.rootOffset.x, contact.rootOffset.y, contact.rootOffset.z, contact.position.x, contact.position.y, contact.position.z, contact.slide);
      }
      ImGui::SetClipboardText(table.c_str());
   }
   ImGui::SetItemTooltip("Copy the contacts as a Markdown table.");

   const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV;
   if (!ImGui::BeginTable("Contacts", 5, flags, ImGui::GetContentRegionAvail())) {
      return;
   }
   ImGui::TableSetupScrollFreeze(0, 1);
   ImGui::TableSetupColumn("Joint", ImGuiTableColumnFlags_WidthStretch, 0.25f);
   ImGui::TableSetupColumn("Frames", ImGuiTableColumnFlags_WidthStretch, 0.25f);
   ImGui::TableSetupColumn("From Root", ImGuiTableColumnFlags_WidthStretch, 0.35f);
   ImGui::TableSetupColumn("Slide", ImGuiTableColumnFlags_WidthStretch, 0.15f);
   ImGui::TableSetupColumn("##Actions", ImGuiTableColumnFlags_WidthFixed);
   ImGui::TableHeadersRow();
   for (std::size_t i = 0; i < m_Contacts.size(); ++i) {
      const ScopedId id(static_cast<int>(i));
      const ClipContact& contact = m_Contacts[i];
      ImGui::TableNextRow();
      const SelectedRowColors colors(i == m_SelectedContact);
      ImGui::TableNextColumn();
      if (ImGui::Selectable(names[contact.joint].c_str(), i == m_SelectedContact, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
         m_SelectedContact = i;
      }
      ImGui::TableNextColumn();
      ImGui::Text("%u-%u (%.2f-%.2f s)", contact.startFrame, contact.endFrame, contact.startTime, contact.endTime);
      ImGui::TableNextColumn();
      ImGui::Text("%.2f, %.2f, %.2f", contact.rootOffset.x, contact.rootOffset.y, contact.rootOffset.z);
      ImGui::SetItemTooltip("Where the joint is when it lands, relative to the root then, in metres: x to the character's left, y up, z forwards.");
      ImGui::TableNextColumn();
      ImGui::Text("%.2f m", contact.slide);
      ImGui::SetItemTooltip("The furthest the joint moves from where it landed while it is planted.");
      ImGui::TableNextColumn();
      if (ImGui::SmallButton(PKZL_ICON_ARROW_RIGHT " Go to")) {
         m_SelectedContact = i;
         PauseAtFrame(clip, contact.startFrame);
      }
      ImGui::SetItemTooltip("Pause the clip on the frame the joint lands.");
      ImGui::SameLine();
      if (ImGui::SmallButton(PKZL_ICON_CROSSHAIR " Warp")) {
         m_SelectedContact = i;
         AimWarpWindow(clip, contact, names[contact.joint]);
      }
      ImGui::SetItemTooltip("Aim the selected warp window at this contact: it ends on the frame the joint lands, and its target becomes where the joint lands. With no window selected, adds one, from a quarter of a second before.");
   }
   ImGui::EndTable();
}


// The window ends where the contact starts: the frame the joint lands on, which is where a warp
// should have put the character (see "Contacts" in Animation/MotionWarping.h).
void
ClipViewerPanel::AimWarpWindow(const Clip& clip, const ClipContact& contact, const std::string& joint) {
   if (!m_SelectedWarpWindow || *m_SelectedWarpWindow >= m_Edited.warpWindows.size()) {
      AddWarpWindow(clip, std::max(contact.startTime - 0.25f, 0.0f));
   }
   ClipWarpWindow& window = m_Edited.warpWindows[*m_SelectedWarpWindow];
   window.endTime = contact.startTime;
   window.startTime = std::min(window.startTime, window.endTime);
   window.contactJoint = joint;
   m_EditDescription = std::format("Aim {} at {}", window.name, joint);
   m_ShownList = MarkerList::WarpWindows;
}


void
ClipViewerPanel::SyncMarkers() {
   const AssetSource* source = m_Database.FindSource(m_Source);
   if (source == nullptr) {
      return;
   }
   Markers saved = GetSavedMarkers(*source, m_ClipName);
   if (saved == m_Saved) {
      return;
   }
   // Edits not yet applied are kept; with none, the new saved markers are shown, and the history
   // starts again from them, since undoing would otherwise go back to markers no file holds.
   if (m_Edited == m_Saved) {
      m_Edited = saved;
      m_SelectedEvent.reset();
      m_SelectedWarpWindow.reset();
      m_History.Reset(m_Edited);
   }
   m_Saved = std::move(saved);
}


bool
ClipViewerPanel::HasUnappliedEdits() const {
   return m_Edited != m_Saved;
}


const std::string&
ClipViewerPanel::GetAssetName() const {
   return m_ClipName;
}


// The rest of the model's import settings are left as they are saved: only the clip's events
// and warp windows change, so that applying here never applies, or loses, settings being edited
// elsewhere.
void
ClipViewerPanel::SaveEdits(const AssetSource& source) {
   if (m_Database.FindAsset(m_Clip) == nullptr) {
      throw std::runtime_error("its model no longer has the clip.");
   }
   ModelImportSettings settings = source.settings;
   ClipImportSettings& clipSettings = settings.clips[m_ClipName];
   clipSettings.events = m_Edited.events;
   clipSettings.warpWindows = m_Edited.warpWindows;
   // A clip's settings are kept only while there is something in them (see the asset browser).
   if (clipSettings == ClipImportSettings{}) {
      settings.clips.erase(m_ClipName);
   }
   m_Database.SetImportSettings(m_Source, settings);
   m_Saved = m_Edited;
}

}
