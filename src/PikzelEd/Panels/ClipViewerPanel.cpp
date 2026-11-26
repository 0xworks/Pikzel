#include "PikzelEd/Panels/ClipViewerPanel.h"
#include "PikzelEd/HistoryControls.h"
#include "Pikzel/Asset/AssetDatabase.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Renderer/Camera.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/Exposure.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/SceneRenderer.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/SkyLight.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/ModelInstantiation.h"
#include "PikzelEd/Panels/ViewportPanel.h"
#include "PikzelImGui/DuotoneIcons.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/LogicalPixels.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"
#include "PikzelImGui/Widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <rtm/matrix3x4f.h>
#include <rtm/matrix4x4f.h>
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
#include <utility>

namespace Pikzel {

namespace {

// The textures start small; the first frame resizes them to the panel.
constexpr uint32_t s_InitialSize = 64;

// The preview's sun, as bright as the editor's default scene's, and exposed for it.
constexpr float s_SunIlluminance = 100'000.0f;

// Breadcrumbs are dropped this often, in seconds of the editor's time, while the character
// moves, and fade away over s_BreadcrumbLifetime.
constexpr float s_BreadcrumbInterval = 1.0f / 15.0f;
constexpr float s_BreadcrumbLifetime = 3.0f;


// A sun coming from behind the camera's usual position, over the character's shoulder, so that
// the side of it seen first is lit, and a sky to go with it.
void
AddLighting(Scene& scene) {
   const rtm::vector4f from = rtm::vector_set(0.0f, 0.0f, -1.0f);
   const rtm::vector4f to = rtm::vector_normalize3(rtm::vector_set(-0.4f, -0.8f, -0.45f));
   const rtm::vector4f axis = rtm::vector_cross3(from, to);
   const float w = 1.0f + rtm::vector_dot3(from, to);
   const Entity sun = scene.CreateEntity("Sun");
   scene.Get<Transform>(sun).Rotation = rtm::quat_normalize(rtm::quat_set(rtm::vector_get_x(axis), rtm::vector_get_y(axis), rtm::vector_get_z(axis), w));
   scene.Add<Light>(sun, Light{.Type = LightType::Directional, .Color = {1.0f, 0.96f, 0.9f}, .Intensity = s_SunIlluminance});
   scene.Add<SkyLight>(scene.CreateEntity("Sky Light"));
}


// The events of the clip named clipName in a model's import settings.
std::vector<ClipEvent>
GetSavedEvents(const AssetSource& source, const std::string& clipName) {
   const auto found = source.settings.clips.find(clipName);
   return found != source.settings.clips.end() ? found->second.events : std::vector<ClipEvent>{};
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


// Names an edit to the events from what changed: one added or removed, or one renamed or moved.
std::string
DescribeEventEdit(const std::vector<ClipEvent>& before, const std::vector<ClipEvent>& after) {
   if (after.size() > before.size()) {
      return "Add Event";
   }
   if (after.size() < before.size()) {
      return "Remove Event";
   }
   for (std::size_t i = 0; i < after.size(); ++i) {
      if (before[i].name != after[i].name) {
         return std::format("Rename {}", before[i].name);
      }
      if (before[i] != after[i]) {
         return std::format("Move {}", after[i].name);
      }
   }
   return "Edit Events";
}

}


ClipViewerPanel::ClipViewerPanel(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, AssetManager& assets, JobPool& jobs, AssetDatabase& database, const uint32_t framesInFlight, CompileCallback onCompile)
: Panel("Clip Viewer", PKZL_ICON_FILM_STRIP, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)
, m_Device(device)
, m_Assets(assets)
, m_Database(database)
, m_OnCompile(std::move(onCompile))
, m_FramesInFlight(framesInFlight)
, m_Animation(assets, jobs)
, m_ColorTexture(device, {.width = s_InitialSize, .height = s_InitialSize, .format = ViewportPanel::ColorFormat, .usage = TextureUsage::ColorAttachment | TextureUsage::ShaderResource})
, m_DepthTexture(device, {.width = s_InitialSize, .height = s_InitialSize, .format = ViewportPanel::DepthFormat, .usage = TextureUsage::DepthAttachment})
, m_Image(imGuiRenderer, m_ColorTexture)
, m_Grid(device, ViewportPanel::ColorFormat, ViewportPanel::DepthFormat)
, m_Ev100(ComputeMeteredEv100(s_SunIlluminance)) {
   // Opened by choosing a clip to view.
   SetOpenByDefault(false);
}


// The renderer's GPU resources may still be in use by frames in flight.
ClipViewerPanel::~ClipViewerPanel() {
   m_Device.WaitIdle();
}


void
ClipViewerPanel::Open(const AssetId clip) {
   if (clip != m_Clip) {
      m_Clip = clip;
      m_EditedEvents.clear();
      m_SavedEvents.clear();
      m_SelectedEvent.reset();
      m_LastEvent.clear();
      // A different model may be shown: let go of the last one's assets.
      m_Animation.ReleaseAssets();
      if (m_Renderer) {
         m_Renderer->ReleaseAssets();
      }
      BuildPreview();
      m_IsFramingRequested = true;
      if (const AssetSource* source = m_Database.FindSource(m_Source)) {
         m_SavedEvents = GetSavedEvents(*source, m_ClipName);
         m_EditedEvents = m_SavedEvents;
      }
      m_History.Reset(m_EditedEvents);
      m_EditDescription.clear();
   }
   SetOpen(true);
   ImGui::SetWindowFocus(GetTitle().c_str());
}


void
ClipViewerPanel::BuildPreview() {
   m_Scene = Scene();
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
      m_Problem = std::format("'{}' has no model to play its clip on.", source->path.generic_string());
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

      AddLighting(m_Scene);
      InstantiateModel(m_Scene, modelAsset);
      // A model with several skeletons has an Animator for each. Only the one for the clip's
      // skeleton plays it; the others stand in their rest poses.
      m_Scene.Each<Animator>([&](const Entity entity, Animator& animator) {
         const Entity skeleton = FindAnimatedSkeleton(m_Scene, entity);
         if (m_Character.IsNull() && !skeleton.IsNull() && m_Scene.Get<SkeletonPose>(skeleton).Skeleton == clipAsset.skeleton) {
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

   if (!m_Renderer) {
      m_Renderer = std::make_unique<SceneRenderer>(m_Device, m_Assets, SceneRendererSettings{.colorFormat = ViewportPanel::ColorFormat, .depthFormat = ViewportPanel::DepthFormat, .framesInFlight = m_FramesInFlight});
   }
   m_Animation.LoadAssets(m_Scene);
   m_Animation.Update(m_Scene, 0.0f, false);
   m_Scene.UpdateWorldTransforms();
   m_Renderer->LoadAssets(m_Scene);
}


void
ClipViewerPanel::InvalidateAssets(const std::span<const AssetId> ids) {
   m_Animation.InvalidateAssets(ids);
   if (m_Renderer) {
      m_Renderer->InvalidateAssets(ids);
   }
   if (m_Clip.IsNull() || !(std::ranges::contains(ids, m_Clip) || std::ranges::contains(ids, m_Model))) {
      return;
   }
   // The model's hierarchy may have changed, so the preview is built again, carrying on from
   // where the clip was.
   std::optional<Animator> previous;
   if (const Animator* animator = FindAnimator()) {
      previous = *animator;
   }
   BuildPreview();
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
   if (const Animator* animator = FindAnimator(); animator && hasRootMotion && animator->Time != m_LastTime) {
      MoveRoot(GetScrubMotion(clipAsset->clip, m_LastTime, animator->Time, animator->IsLooping));
   }
   m_Animation.Update(m_Scene, deltaTime, false);
   if (const Animator* animator = FindAnimator()) {
      if (!animator->Events.empty()) {
         m_LastEvent = animator->Events.back().name;
      }
      if (hasRootMotion) {
         MoveRoot(animator->RootMotion);
      }
      m_LastTime = animator->Time;
   }
   m_Scene.UpdateWorldTransforms();
   if (hasRootMotion && m_IsRootMotionVisible) {
      UpdateTrail(deltaTime);
   } else {
      m_Trail.clear();
   }

   if (m_IsFramingRequested && m_Renderer) {
      if (const std::optional<BoundingBox> bounds = m_Renderer->ComputeBounds(m_Scene)) {
         m_IsFramingRequested = false;
         const rtm::vector4f center = rtm::vector_mul(rtm::vector_add(bounds->min, bounds->max), 0.5f);
         const float radius = std::max(0.5f * static_cast<float>(rtm::vector_length3(rtm::vector_sub(bounds->max, bounds->min))), 1e-3f);
         m_Camera.FrameSphere(center, radius);
         m_NearDistance = radius * 1e-3f;
      }
   }
}


void
ClipViewerPanel::Render(CommandList& commandList, const uint32_t inFlightIndex) {
   PKZL_PROFILE_FUNCTION();
   if (!m_IsImagePlaced || !m_Renderer) {
      return;
   }
   m_IsImagePlaced = false;

   // As the viewport renders the scene (see ViewportPanel::Render).
   commandList.TransitionTexture(m_ColorTexture, m_AreTexturesNew ? TextureState::Undefined : TextureState::ShaderResource, TextureState::ColorAttachment);
   commandList.TransitionTexture(m_DepthTexture, m_AreTexturesNew ? TextureState::Undefined : TextureState::DepthAttachment, TextureState::DepthAttachment);
   m_AreTexturesNew = false;

   const SceneView view = GetSceneView();
   m_Renderer->BeginFrame(m_Scene, commandList, inFlightIndex);
   m_Renderer->Render(m_Scene, view, commandList, m_ColorTexture.GetRenderTarget(), m_DepthTexture.GetRenderTarget());
   if (m_IsGridVisible) {
      commandList.TransitionTexture(m_DepthTexture, TextureState::DepthAttachment, TextureState::DepthAttachment);
      // The ground, and the grid on it, is placed by the inverse of how far the character has
      // walked: the grid moves back as the character would move forwards.
      const rtm::matrix3x4f placement = m_IsRootMotionVisible ? MatrixFromTransform(Inverse(m_RootPlacement)) : rtm::matrix3x4f(rtm::matrix_identity());
      m_Grid.Render(view, commandList, m_ColorTexture.GetRenderTarget(), m_DepthTexture.GetRenderTarget(), ViewportGrid::GetThemeColors(), placement);
   }
   commandList.TransitionTexture(m_ColorTexture, TextureState::ColorAttachment, TextureState::ShaderResource);
}


SceneView
ClipViewerPanel::GetSceneView() const {
   return {
      .viewMatrix = m_Camera.GetViewMatrix(),
      .position = m_Camera.GetPosition(),
      .forward = m_Camera.GetForward(),
      .verticalFov = m_Camera.GetVerticalFov(),
      .nearDistance = m_NearDistance,
      .ev100 = m_Ev100,
      .isSkeletonViewEnabled = m_IsSkeletonViewEnabled,
   };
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
   if (IsIdentity(motion) || !m_Scene.IsValid(m_Character)) {
      return;
   }
   const Entity skeleton = FindAnimatedSkeleton(m_Scene, m_Character);
   if (skeleton.IsNull()) {
      return;
   }
   const Transform skeletonWorld = m_Scene.ComputeWorldTransform(skeleton);
   const Transform worldMotion = CombineTransforms(CombineTransforms(Inverse(skeletonWorld), Transform{.Translation = motion.translation, .Rotation = motion.rotation}), skeletonWorld);
   m_RootPlacement = CombineTransforms(worldMotion, m_RootPlacement);
   // Many small rotations multiplied together drift from unit length, and the scales, which
   // root motion never has, from 1.
   m_RootPlacement.Rotation = rtm::quat_normalize(m_RootPlacement.Rotation);
   m_RootPlacement.Scale = rtm::vector_set(1.0f);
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
   const Entity skeleton = m_Scene.IsValid(m_Character) ? FindAnimatedSkeleton(m_Scene, m_Character) : Entity{};
   return skeleton.IsNull() ? rtm::vector_zero() : m_Scene.ComputeWorldTransform(skeleton).Translation;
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
// hardly matters. Each is projected as the renderer projects the scene (see Camera.h).
void
ClipViewerPanel::DrawTrail(const ImVec2& position, const ImVec2& size) const {
   if (m_Trail.empty()) {
      return;
   }
   const SceneView view = GetSceneView();
   const rtm::matrix4x4f viewProjection = rtm::matrix_mul(view.viewMatrix, CreatePerspectiveMatrix(view.verticalFov, size.x / size.y, view.nearDistance));
   // From the ground, which has slid under the character, to the world the preview shows.
   const rtm::matrix3x4f groundToWorld = MatrixFromTransform(Inverse(m_RootPlacement));
   const auto toScreen = [&](const rtm::vector4f ground) -> std::optional<ImVec2> {
      const rtm::vector4f world = rtm::matrix_mul_point3(ground, groundToWorld);
      const rtm::vector4f clip = rtm::matrix_mul_vector(rtm::vector_set(rtm::vector_get_x(world), rtm::vector_get_y(world), rtm::vector_get_z(world), 1.0f), viewProjection);
      // w is the distance in front of the camera. Points behind it, or nearer than the near
      // plane, are not drawn.
      const float w = rtm::vector_get_w(clip);
      if (!(w > view.nearDistance)) {
         return std::nullopt;
      }
      return ImVec2(position.x + (0.5f + 0.5f * rtm::vector_get_x(clip) / w) * size.x, position.y + (0.5f - 0.5f * rtm::vector_get_y(clip) / w) * size.y);
   };

   ImDrawList& drawList = *ImGui::GetWindowDrawList();
   drawList.PushClipRect(position, {position.x + size.x, position.y + size.y}, true);
   const float radius = 3_lp;
   std::optional<ImVec2> previous;
   for (const Breadcrumb& breadcrumb : m_Trail) {
      const std::optional<ImVec2> point = toScreen(breadcrumb.Position);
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
   return m_Scene.IsValid(m_Character) ? m_Scene.TryGet<Animator>(m_Character) : nullptr;
}


const ClipAsset*
ClipViewerPanel::FindClipAsset() {
   return m_Clip.IsNull() ? nullptr : m_Animation.FindClip(m_Clip);
}


void
ClipViewerPanel::OnImGui(EditorContext&) {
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
   SyncEvents();

   const Clip& clip = clipAsset->clip;
   HandleShortcuts(clip);
   DrawToolbar(clip);

   // The preview takes what is left once the timeline and the event list have their room.
   const ImGuiStyle& style = ImGui::GetStyle();
   const float timelineHeight = ImGui::GetFrameHeight() * 2.0f + style.ItemSpacing.y;
   const float eventsHeight = ImGui::GetFrameHeightWithSpacing() * 7.0f;
   DrawPreview(clip, std::max(ImGui::GetContentRegionAvail().y - timelineHeight - eventsHeight, 64_lp));
   DrawTimeline(clip);
   DrawEvents(clip);
   RecordEdit();
   OnHistoryAction(ReadHistoryShortcuts());

   if (std::exchange(m_IsApplyRequested, false)) {
      ApplyEvents();
   }
}


// As in the ragdoll editor (see RagdollEditorPanel::RecordEdit): once nothing is held (a flag
// dragged on the timeline, a name typed, a time dragged), events that differ from the history's
// current step become a step.
void
ClipViewerPanel::RecordEdit() {
   if (ImGui::IsAnyItemActive() || m_EditedEvents == m_History.GetCurrent()) {
      return;
   }
   std::string description = std::exchange(m_EditDescription, {});
   if (description.empty()) {
      description = DescribeEventEdit(m_History.GetCurrent(), m_EditedEvents);
   }
   m_History.Record(std::move(description), m_EditedEvents);
}


void
ClipViewerPanel::Undo() {
   if (m_History.CanUndo() && !ImGui::IsAnyItemActive()) {
      m_EditedEvents = m_History.Undo();
      ForgetMissingSelection();
   }
}


void
ClipViewerPanel::Redo() {
   if (m_History.CanRedo() && !ImGui::IsAnyItemActive()) {
      m_EditedEvents = m_History.Redo();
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
   if (m_SelectedEvent && *m_SelectedEvent >= m_EditedEvents.size()) {
      m_SelectedEvent.reset();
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
   const ScopedStyle padding(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
   if (!ImGui::BeginChild("Preview", {0.0f, height}, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
      ImGui::EndChild();
      return;
   }
   const ImVec2 size = ImGui::GetContentRegionAvail();
   if (size.x >= 1.0f && size.y >= 1.0f) {
      // As in the viewport: one texel per pixel, the image placed for Render to fill.
      const ImVec2 framebufferScale = ImGui::GetIO().DisplayFramebufferScale;
      const auto width = static_cast<uint32_t>(std::lround(size.x * framebufferScale.x));
      const auto pixelHeight = static_cast<uint32_t>(std::lround(size.y * framebufferScale.y));
      if (width != m_ColorTexture.GetWidth() || pixelHeight != m_ColorTexture.GetHeight()) {
         Resize(width, pixelHeight);
      }
      const ImVec2 position = ImGui::GetCursorScreenPos();
      ImGui::GetWindowDrawList()->AddImage(m_Image.GetId(), position, {position.x + size.x, position.y + size.y});
      m_IsImagePlaced = true;
      if (m_IsRootMotionVisible) {
         DrawTrail(position, size);
      }

      // Left drag orbits, middle drag pans, and the wheel zooms, as in the viewport. There is
      // nothing to fly around in a preview of one character.
      ImGui::InvisibleButton("##Preview", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
      const bool isActive = ImGui::IsItemActive();
      const ImGuiIO& io = ImGui::GetIO();
      m_Camera.Update({
         .deltaX = isActive ? io.MouseDelta.x : 0.0f,
         .deltaY = isActive ? io.MouseDelta.y : 0.0f,
         .scroll = ImGui::IsItemHovered() ? io.MouseWheel : 0.0f,
         .isOrbiting = isActive && ImGui::IsMouseDown(ImGuiMouseButton_Left),
         .isPanning = isActive && ImGui::IsMouseDown(ImGuiMouseButton_Middle),
         .deltaTime = io.DeltaTime,
         .viewportHeight = size.y,
      });

      // Preview settings, floating over the top-left corner, as the viewport's.
      ImGui::SetCursorScreenPos({position.x + 8_lp, position.y + 8_lp});
      const ScopedColor background(ImGuiCol_ChildBg, Theme::WithAlpha(Theme::Background0, 0.75f));
      const ScopedStyle overlayPadding(ImGuiStyleVar_WindowPadding, ImVec2(6_lp, 4_lp));
      const ScopedStyle rounding(ImGuiStyleVar_ChildRounding, 4_lp);
      if (ImGui::BeginChild("##Overlay", {0.0f, 0.0f}, ImGuiChildFlags_AutoResizeX | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar)) {
         // Laid out as the viewport's overlay: icon buttons in groups, each toggle filled while on.
         const float buttonSpacing = 2_lp;
         const float groupSpacing = 12_lp;
         if (Widgets::IconButton("##Frame", DuotoneIcons::FrameCorners, "Frame: point the camera at the character.")) {
            m_IsFramingRequested = true;
         }

         ImGui::SameLine(0.0f, groupSpacing);
         ImGui::AlignTextToFramePadding();
         ImGui::TextUnformatted(PKZL_ICON_APERTURE);
         ImGui::SameLine(0.0f, buttonSpacing);
         ImGui::SetNextItemWidth(70_lp);
         Widgets::FloatValue("##Ev100", m_Ev100, {.speed = 0.05f, .min = -6.0f, .max = 24.0f, .format = "EV %.1f"});
         ImGui::SetItemTooltip("Exposure: the camera's exposure value at ISO 100. Match it to the scene: about 15 in sunlight, 12 overcast, 7 indoors. For a given scene, higher lets in less light, so the image is darker.");

         const auto toggleButton = [](const char* id, const DuotoneIcon& icon, bool& isEnabled, const char* tooltip) {
            if (Widgets::IconButton(id, icon, tooltip, isEnabled)) {
               isEnabled = !isEnabled;
            }
         };
         ImGui::SameLine(0.0f, groupSpacing);
         toggleButton("##Grid", DuotoneIcons::GridFour, m_IsGridVisible, "Grid: show a grid on the ground plane, with the X and Z axes.");
         ImGui::SameLine(0.0f, buttonSpacing);
         toggleButton("##Skeleton", DuotoneIcons::Bone, m_IsSkeletonViewEnabled, "Skeleton: draw the skeleton's bones, and each joint's axes (x red, y green, z blue).");
         if (clip.HasRootMotion()) {
            ImGui::SameLine(0.0f, groupSpacing);
            toggleButton("##RootMotion", DuotoneIcons::Footprints, m_IsRootMotionVisible, "Root motion: keep the character in place and move the grid under it by the clip's root motion, leaving a trail where the root has been.");
            ImGui::SameLine(0.0f, buttonSpacing);
            if (Widgets::IconButton("##ResetRoot", DuotoneIcons::ArrowCounterClockwise, "Reset: put the grid back where it started.")) {
               m_RootPlacement = {};
               m_Trail.clear();
            }
         }
      }
      ImGui::EndChild();
   }
   ImGui::EndChild();
}


void
ClipViewerPanel::Resize(const uint32_t width, const uint32_t height) {
   // As the viewport: the old textures may be in use by frames in flight.
   m_Device.WaitIdle();
   m_ColorTexture = Texture(m_Device, {.width = width, .height = height, .format = ViewportPanel::ColorFormat, .usage = TextureUsage::ColorAttachment | TextureUsage::ShaderResource});
   m_DepthTexture = Texture(m_Device, {.width = width, .height = height, .format = ViewportPanel::DepthFormat, .usage = TextureUsage::DepthAttachment});
   m_Image.SetTexture(m_ColorTexture);
   m_AreTexturesNew = true;
}


// The timeline is two lanes: events above, marked by flags that can be dragged to move them, and
// the clip's frames below, with the playhead across both. Clicking or dragging anywhere but on a
// flag scrubs: the clip pauses, and shows the frame under the mouse. Both snap to frames, as a
// clip has nothing between them but interpolation; holding Alt lets go of the snapping.
// Double-clicking adds an event where it was clicked.
void
ClipViewerPanel::DrawTimeline(const Clip& clip) {
   Animator& animator = *FindAnimator();
   const float duration = clip.GetDuration();
   const int64_t lastFrame = GetLastFrame(clip);
   const float laneHeight = ImGui::GetFrameHeight();
   const float width = ImGui::GetContentRegionAvail().x;
   const ImVec2 min = ImGui::GetCursorScreenPos();
   const ImVec2 max = {min.x + width, min.y + 2.0f * laneHeight};
   // Keeps the ends of the clip clear of the edges, so that a flag there can still be grabbed.
   const float inset = ImGui::GetFontSize() * 0.5f;
   const float trackWidth = std::max(width - 2.0f * inset, 1.0f);
   const auto toX = [&](const float seconds) {
      return min.x + inset + (duration > 0.0f ? seconds / duration : 0.0f) * trackWidth;
   };
   const auto toSeconds = [&](const float x) {
      const float seconds = std::clamp((x - min.x - inset) / trackWidth, 0.0f, 1.0f) * duration;
      return ImGui::GetIO().KeyAlt ? seconds : SnapToFrame(clip, seconds);
   };

   ImGui::InvisibleButton("##Timeline", {width, max.y - min.y}, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
   const bool isHovered = ImGui::IsItemHovered();
   const ImVec2 mouse = ImGui::GetMousePos();
   const float flagHalfWidth = laneHeight * 0.3f;

   // The flag under the mouse, the last drawn winning, as it is drawn on top.
   std::optional<std::size_t> hoveredEvent;
   if (isHovered) {
      for (std::size_t i = 0; i < m_EditedEvents.size(); ++i) {
         if (std::abs(mouse.x - toX(m_EditedEvents[i].time)) <= flagHalfWidth + 2.0f) {
            hoveredEvent = i;
         }
      }
   }

   if (ImGui::IsItemActivated() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
      if (hoveredEvent) {
         m_DraggedEvent = hoveredEvent;
         m_SelectedEvent = hoveredEvent;
      }
   }
   if (ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      if (m_DraggedEvent && *m_DraggedEvent < m_EditedEvents.size()) {
         m_EditedEvents[*m_DraggedEvent].time = toSeconds(mouse.x);
      } else {
         animator.PlaybackRate = 0.0f;
         animator.Time = duration > 0.0f ? toSeconds(mouse.x) / duration : 0.0f;
      }
   }
   if (!ImGui::IsItemActive()) {
      m_DraggedEvent.reset();
   }
   if (isHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !hoveredEvent) {
      m_EditedEvents.push_back({.name = std::format("Event {}", m_EditedEvents.size() + 1), .time = toSeconds(mouse.x)});
      m_SelectedEvent = m_EditedEvents.size() - 1;
   }
   if (hoveredEvent && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
      m_SelectedEvent = hoveredEvent;
      ImGui::OpenPopup("EventMenu");
   }
   if (ImGui::BeginPopup("EventMenu")) {
      if (ImGui::MenuItem(PKZL_ICON_TRASH " Delete Event") && m_SelectedEvent && *m_SelectedEvent < m_EditedEvents.size()) {
         m_EditedEvents.erase(m_EditedEvents.begin() + static_cast<std::ptrdiff_t>(*m_SelectedEvent));
         m_SelectedEvent.reset();
      }
      ImGui::EndPopup();
   }
   if (hoveredEvent && !m_DraggedEvent) {
      ImGui::SetTooltip("%s at %.2f s\nDrag to move it; right-click to delete it.", m_EditedEvents[*hoveredEvent].name.c_str(), m_EditedEvents[*hoveredEvent].time);
   } else if (isHovered && !ImGui::IsItemActive()) {
      ImGui::SetTooltip("Click or drag to scrub; double-click to add an event. Hold Alt to go between frames.");
   }

   ImDrawList& drawList = *ImGui::GetWindowDrawList();
   const float trackTop = min.y + laneHeight;
   drawList.AddRectFilled({min.x, trackTop}, max, ImGui::GetColorU32(ImGuiCol_FrameBg), ImGui::GetStyle().FrameRounding);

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

   // The playhead stays in the frame lane, under the event flags, so that it never hides one.
   const float playheadX = toX(animator.Time * duration);
   drawList.AddLine({playheadX, trackTop}, {playheadX, max.y}, ImGui::GetColorU32(Theme::Accent), 2.0f);

   // Flags hang from the top of the event lane, with a line down across the track. They are
   // grey, lighter when hovered; only the selected one is coloured, and drawn last, on top.
   const auto drawFlag = [&](const std::size_t i) {
      const float x = toX(m_EditedEvents[i].time);
      const bool isSelected = i == m_SelectedEvent;
      const ImU32 color = ImGui::GetColorU32(isSelected ? Theme::Accent : (i == hoveredEvent ? Theme::Text : Theme::TextMuted));
      drawList.AddTriangleFilled({x - flagHalfWidth, min.y + 2.0f}, {x + flagHalfWidth, min.y + 2.0f}, {x, trackTop - 2.0f}, color);
      drawList.AddLine({x, trackTop - 2.0f}, {x, max.y}, color, isSelected ? 2.0f : 1.0f);
   };
   for (std::size_t i = 0; i < m_EditedEvents.size(); ++i) {
      if (i != m_SelectedEvent) {
         drawFlag(i);
      }
   }
   if (m_SelectedEvent && *m_SelectedEvent < m_EditedEvents.size()) {
      drawFlag(*m_SelectedEvent);
   }
}


void
ClipViewerPanel::DrawEvents(const Clip& clip) {
   Animator& animator = *FindAnimator();
   const float duration = clip.GetDuration();

   if (ImGui::Button(PKZL_ICON_PLUS " Add Event")) {
      m_EditedEvents.push_back({.name = std::format("Event {}", m_EditedEvents.size() + 1), .time = SnapToFrame(clip, animator.Time * duration)});
      m_SelectedEvent = m_EditedEvents.size() - 1;
   }
   ImGui::SetItemTooltip("Add an event at the playhead.");
   ImGui::SameLine();
   OnHistoryAction(DrawHistoryButtons(m_History));
   ImGui::SameLine();
   if (m_EditedEvents != m_SavedEvents) {
      const bool isBeingCompiled = m_Database.IsCompiling(m_Source);
      {
         const ScopedDisabled disabled(isBeingCompiled);
         if (ImGui::Button(PKZL_ICON_CHECK " Apply & Reimport")) {
            m_IsApplyRequested = true;
         }
      }
      ImGui::SetItemTooltip(isBeingCompiled ? "The model is being compiled. The events can be applied once that is done." : "Save the events to the model's .meta file, and reimport it with them.");
      ImGui::SameLine();
      if (ImGui::Button(PKZL_ICON_ARROW_COUNTER_CLOCKWISE " Revert")) {
         m_EditedEvents = m_SavedEvents;
         m_EditDescription = "Revert";
         m_SelectedEvent.reset();
      }
      ImGui::SetItemTooltip("Go back to the saved events. Undo brings the edits back.");
      ImGui::SameLine();
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted("Not applied");
   } else {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::AlignTextToFramePadding();
      ImGui::Text("%zu event%s", m_EditedEvents.size(), m_EditedEvents.size() == 1 ? "" : "s");
   }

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
   for (std::size_t i = 0; i < m_EditedEvents.size(); ++i) {
      const ScopedId id(static_cast<int>(i));
      ClipEvent& event = m_EditedEvents[i];
      ImGui::TableNextRow();
      // The selected row is solid blue. Its fields' frames are made clear so the colour shows
      // through them, rather than only in the gaps around them.
      const bool isSelected = i == m_SelectedEvent;
      std::optional<ScopedColor> frame;
      std::optional<ScopedColor> frameHovered;
      if (isSelected) {
         ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, ImGui::GetColorU32(Theme::Accent));
         frame.emplace(ImGuiCol_FrameBg, Theme::WithAlpha(Theme::Accent, 0.0f));
         frameHovered.emplace(ImGuiCol_FrameBgHovered, Theme::AccentHovered);
      }
      ImGui::TableNextColumn();
      ImGui::SetNextItemWidth(-FLT_MIN);
      Widgets::TextValue("##Name", event.name, "Event name");
      if (ImGui::IsItemActivated()) {
         m_SelectedEvent = i;
      }
      ImGui::TableNextColumn();
      ImGui::SetNextItemWidth(-FLT_MIN);
      if (Widgets::FloatValue("##Time", event.time, {.speed = 0.01f, .min = 0.0f, .max = duration, .format = "%.2f s"})) {
         event.time = std::clamp(event.time, 0.0f, duration);
      }
      if (ImGui::IsItemActivated()) {
         m_SelectedEvent = i;
      }
      ImGui::TableNextColumn();
      if (ImGui::SmallButton(PKZL_ICON_ARROW_RIGHT " Go to")) {
         m_SelectedEvent = i;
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
      m_EditedEvents.erase(m_EditedEvents.begin() + static_cast<std::ptrdiff_t>(*removed));
      m_SelectedEvent.reset();
   }
}


void
ClipViewerPanel::SyncEvents() {
   const AssetSource* source = m_Database.FindSource(m_Source);
   if (source == nullptr) {
      return;
   }
   std::vector<ClipEvent> saved = GetSavedEvents(*source, m_ClipName);
   if (saved == m_SavedEvents) {
      return;
   }
   // Edits not yet applied are kept; with none, the new saved events are shown, and the history
   // starts again from them, since undoing would otherwise go back to events no file holds.
   if (m_EditedEvents == m_SavedEvents) {
      m_EditedEvents = saved;
      m_SelectedEvent.reset();
      m_History.Reset(m_EditedEvents);
   }
   m_SavedEvents = std::move(saved);
}


// The rest of the model's import settings are left as they are saved: only the clip's events
// change, so that applying here never applies, or loses, settings being edited elsewhere.
void
ClipViewerPanel::ApplyEvents() {
   const AssetSource* source = m_Database.FindSource(m_Source);
   // A model being compiled cannot have its settings changed (see AssetDatabase.h); the edits
   // stay, to be applied once it is done.
   if (source == nullptr || m_Database.IsCompiling(m_Source)) {
      return;
   }
   ModelImportSettings settings = source->settings;
   ClipImportSettings& clipSettings = settings.clips[m_ClipName];
   clipSettings.events = m_EditedEvents;
   // A clip's settings are kept only while there is something in them (see the asset browser).
   if (clipSettings == ClipImportSettings{}) {
      settings.clips.erase(m_ClipName);
   }
   m_Database.SetImportSettings(m_Source, settings);
   m_OnCompile(m_Source);
}

}
