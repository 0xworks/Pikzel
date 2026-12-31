#include "PikzelEd/Panels/ViewportPanel.h"
#include "Pikzel/Renderer/Camera.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/SceneRenderer.h"
#include "Pikzel/Renderer/UiRenderer.h"
#include "Pikzel/Scene/CameraSystem.h"
#include "Pikzel/Scene/Components/Camera.h"
#include "Pikzel/Scene/Components/JiggleBones.h"
#include "Pikzel/Scene/JiggleSystem.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelEd/EntityEdits.h"
#include "PikzelEd/EntityFraming.h"
#include "PikzelEd/EntityPicking.h"
#include "PikzelEd/Toasts.h"
#include "PikzelImGui/AssetDragDrop.h"
#include "PikzelImGui/DuotoneIcons.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/LogicalPixels.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"
#include "PikzelImGui/Widgets.h"

#include <rtm/matrix4x4f.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace Pikzel {

namespace {

// The textures start small; the first frame resizes them to the panel.
constexpr uint32_t s_InitialSize = 64;

// The camera preview's size, as a fraction of the panel's width and height.
constexpr float s_PreviewScale = 0.25f;

// How strongly the selected entities other than the active one are outlined, next to it.
constexpr float s_FaintOutlineAlpha = 0.5f;


Color
ToColor(const ImVec4& color, const float alpha) {
   return Color::FromSrgb(color.x, color.y, color.z, alpha);
}


// The undo description of a gizmo drag: "Move Lamp" or "Move 3 Entities", for example.
std::string
GetGizmoEditDescription(const TransformGizmo::Operation operation, const Scene& scene, const std::span<const Entity> entities) {
   const std::string label = GetEntitiesLabel(scene, entities);
   switch (operation) {
      case TransformGizmo::Operation::Translate:
         return std::format("Move {}", label);
      case TransformGizmo::Operation::Rotate:
         return std::format("Rotate {}", label);
      case TransformGizmo::Operation::Scale:
         return std::format("Scale {}", label);
   }
   return std::format("Transform {}", label);
}


// The undo description of a drag of a jiggle collider's gizmo: "Move Collider on Head", for
// example.
std::string
GetColliderEditDescription(const TransformGizmo::Operation operation, const JiggleBonesCollider& collider) {
   switch (operation) {
      case TransformGizmo::Operation::Translate:
         return std::format("Move Collider on {}", collider.Joint);
      case TransformGizmo::Operation::Rotate:
         return std::format("Rotate Collider on {}", collider.Joint);
      case TransformGizmo::Operation::Scale:
         return std::format("Resize Collider on {}", collider.Joint);
   }
   return std::format("Edit Collider on {}", collider.Joint);
}


// Where a world space point lands on the viewport's image, at position and size, as the renderer
// projects it (see Camera.h). Nothing for a point behind the camera.
std::optional<ImVec2>
ProjectToImage(const rtm::vector4f& point, const rtm::matrix4x4f& viewProjection, const ImVec2 position, const ImVec2 size) {
   const rtm::vector4f clip = rtm::matrix_mul_vector(rtm::vector_set(rtm::vector_get_x(point), rtm::vector_get_y(point), rtm::vector_get_z(point), 1.0f), viewProjection);
   // w is the distance in front of the camera.
   const float w = rtm::vector_get_w(clip);
   if (!(w > 0.0f)) {
      return std::nullopt;
   }
   return ImVec2(position.x + (0.5f + 0.5f * rtm::vector_get_x(clip) / w) * size.x, position.y + (0.5f - 0.5f * rtm::vector_get_y(clip) / w) * size.y);
}


// The radius of a sphere around a box, for the camera to frame. Never zero, which it could not look at.
float
GetRadius(const BoundingBox& bounds) {
   return std::max(0.5f * static_cast<float>(rtm::vector_length3(rtm::vector_sub(bounds.max, bounds.min))), 1e-3f);
}


rtm::vector4f
GetCenter(const BoundingBox& bounds) {
   return rtm::vector_mul(rtm::vector_add(bounds.min, bounds.max), 0.5f);
}


// How close the near plane is, as a fraction of the radius of what is framed. With reversed-Z and an
// infinite far plane it can be very close without hurting depth precision much. Scaling it keeps
// tiny and huge scenes alike usable.
constexpr float s_NearDistanceFraction = 1e-3f;


// Appends entity and all its descendants to entities.
void
CollectSubtree(const Scene& scene, const Entity entity, std::vector<Entity>& entities) {
   entities.push_back(entity);
   scene.ForEachChild(entity, [&](const Entity child) {
      CollectSubtree(scene, child, entities);
   });
}


const DuotoneIcon&
GetIcon(const EntityIconKind kind) {
   switch (kind) {
      case EntityIconKind::Camera:
         return DuotoneIcons::VideoCamera;
      case EntityIconKind::DirectionalLight:
         return DuotoneIcons::Sun;
      case EntityIconKind::PointLight:
         return DuotoneIcons::Lightbulb;
      case EntityIconKind::SpotLight:
         return DuotoneIcons::Flashlight;
      case EntityIconKind::SkyLight:
         return DuotoneIcons::CloudSun;
      case EntityIconKind::AudioEmitter:
         return DuotoneIcons::SpeakerHigh;
      case EntityIconKind::AudioListener:
         return DuotoneIcons::Ear;
   }
   return DuotoneIcons::MapPin;
}


Texture
CreateColorTexture(GraphicsDevice& device, const uint32_t width, const uint32_t height) {
   return Texture(device, {.width = width, .height = height, .format = ViewportPanel::ColorFormat, .usage = TextureUsage::ColorAttachment | TextureUsage::ShaderResource});
}


Texture
CreateDepthTexture(GraphicsDevice& device, const uint32_t width, const uint32_t height) {
   return Texture(device, {.width = width, .height = height, .format = ViewportPanel::DepthFormat, .usage = TextureUsage::DepthAttachment});
}


Texture
CreateEntityIdTexture(GraphicsDevice& device, const uint32_t width, const uint32_t height) {
   return Texture(device, {.width = width, .height = height, .format = SceneRenderer::EntityIdFormat, .usage = TextureUsage::ColorAttachment});
}

}


ViewportPanel::ViewportPanel(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, SceneRenderer& sceneRenderer, const CameraSystem& cameras, const JiggleSystem& jiggle, const uint32_t framesInFlight)
: Panel("Viewport", PKZL_ICON_CUBE, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse, false)
, m_Device(device)
, m_SceneRenderer(sceneRenderer)
, m_Cameras(cameras)
, m_Jiggle(jiggle)
, m_ColorTexture(CreateColorTexture(device, s_InitialSize, s_InitialSize))
, m_DepthTexture(CreateDepthTexture(device, s_InitialSize, s_InitialSize))
, m_EntityIdTexture(CreateEntityIdTexture(device, s_InitialSize, s_InitialSize))
, m_Image(imGuiRenderer, m_ColorTexture)
, m_Grid(device, ColorFormat, DepthFormat)
, m_SelectionOutline(device, ColorFormat, s_InitialSize, s_InitialSize)
, m_ImGuiRenderer(imGuiRenderer)
, m_PendingPicks(framesInFlight)
, m_AutoExposure(device, framesInFlight)
, m_PreviewAutoExposure(device, framesInFlight) {
}


void
ViewportPanel::RenderScene(const Scene& scene, const std::span<const DebugLine> debugLines, CommandList& commandList, const uint32_t inFlightIndex, const ViewportGameUi* gameUi) {
   // Before anything else: a pick made in this slot's previous frame is finished now, even if
   // the panel is hidden this frame.
   CollectPick(inFlightIndex);

   if (!m_IsImagePlaced) {
      return;
   }
   m_IsImagePlaced = false;

   // The work every view of the scene shares this frame (skinning, above all), before the
   // views: the panel's, the camera preview's, and the picking and outline passes.
   m_SceneRenderer.BeginFrame(scene, commandList, inFlightIndex);

   // Depth goes from DepthAttachment to DepthAttachment: no change of layout, but the barrier
   // makes this frame's depth writes wait for the previous frame's.
   commandList.TransitionTexture(m_ColorTexture, m_AreTexturesNew ? TextureState::Undefined : TextureState::ShaderResource, TextureState::ColorAttachment);
   commandList.TransitionTexture(m_DepthTexture, m_AreTexturesNew ? TextureState::Undefined : TextureState::DepthAttachment, TextureState::DepthAttachment);
   m_AreTexturesNew = false;

   const bool isViewingGameCamera = IsViewingGameCamera(scene);
   m_DebugLines.assign(debugLines.begin(), debugLines.end());
   if (!isViewingGameCamera) {
      AddCameraFrustums(scene);
   }
   SceneView view = GetSceneView(scene);
   view.debugLines = m_DebugLines;
   if (const Entity exposedCamera = isViewingGameCamera ? m_Cameras.GetActiveCamera(scene) : Entity(); exposedCamera != m_AutoExposureCamera) {
      m_AutoExposure.Reset();
      m_AutoExposureCamera = exposedCamera;
      view.isCameraCut = true;
   }
   view.autoExposure = &m_AutoExposure;
   m_SceneRenderer.Render(scene, view, commandList, m_ColorTexture.GetRenderTarget(), m_DepthTexture.GetRenderTarget());
   // The grid is an editing aid, not part of the game's view.
   if (m_IsGridVisible && !isViewingGameCamera) {
      // The grid tests against the scene's depth; the barrier orders its reads after the
      // scene's writes.
      commandList.TransitionTexture(m_DepthTexture, TextureState::DepthAttachment, TextureState::DepthAttachment);
      m_Grid.Render(view, commandList, m_ColorTexture.GetRenderTarget(), m_DepthTexture.GetRenderTarget(), ViewportGrid::GetThemeColors());
   }
   const auto outline = [&](const std::vector<Entity>& entities, const float alpha) {
      if (entities.empty()) {
         return;
      }
      // The outline's mask pass reuses the depth texture; the barrier orders its depth writes
      // after the scene's, and after the other outline's.
      commandList.TransitionTexture(m_DepthTexture, TextureState::DepthAttachment, TextureState::DepthAttachment);
      m_SelectionOutline.Render(m_SceneRenderer, scene, view, entities, commandList, m_ColorTexture.GetRenderTarget(), m_DepthTexture.GetRenderTarget(), ToColor(Theme::SelectionOutline, alpha), m_OutlineWidth);
   };
   // The active entity's outline goes over the others'.
   outline(m_FaintlyOutlinedEntities, s_FaintOutlineAlpha);
   outline(m_OutlinedEntities, 1.0f);
   // The game's UI is part of the game's view, over everything the game draws; from the editor's
   // camera, it would be a HUD floating over a scene seen from somewhere else.
   if (gameUi && isViewingGameCamera) {
      gameUi->renderer.Render(gameUi->drawList, commandList, m_ColorTexture.GetRenderTarget(), inFlightIndex);
   }
   commandList.TransitionTexture(m_ColorTexture, TextureState::ColorAttachment, TextureState::ShaderResource);

   // The camera may have been deselected or deleted since OnImGui placed the preview.
   if (m_IsPreviewPlaced) {
      m_IsPreviewPlaced = false;
      if (const Entity camera = GetPreviewCamera(scene); !camera.IsNull()) {
         RenderPreview(scene, camera, commandList);
      }
   }

   if (m_PickRequest) {
      RecordPick(scene, commandList, inFlightIndex);
      m_PickRequest.reset();
   }
}


std::pair<uint32_t, uint32_t>
ViewportPanel::GetImageSize() const {
   return {m_ColorTexture.GetWidth(), m_ColorTexture.GetHeight()};
}


UiViewport
ViewportPanel::GetUiViewport() const {
   return {.x = m_ImagePosition.x, .y = m_ImagePosition.y, .width = m_ImageDisplaySize.x, .height = m_ImageDisplaySize.y};
}


bool
ViewportPanel::IsIKViewEnabled() const {
   return m_IsIKViewEnabled;
}


bool
ViewportPanel::IsPhysicsViewEnabled() const {
   return m_IsPhysicsViewEnabled;
}


bool
ViewportPanel::IsAiViewEnabled() const {
   return m_IsAiViewEnabled;
}


bool
ViewportPanel::IsScriptViewEnabled() const {
   return m_IsScriptViewEnabled;
}


SceneView
ViewportPanel::GetSceneView(const Scene& scene) const {
   if (IsViewingGameCamera(scene)) {
      const Entity camera = m_Cameras.GetActiveCamera(scene);
      SceneView view = CreateSceneView(scene.Get<Camera>(camera), scene.Get<WorldTransform>(camera).Matrix);
      if (!m_ImageSettings.isBloomEnabled) {
         view.bloomStrength = 0.0f;
      }
      view.sampleCount = m_ImageSettings.sampleCount;
      view.isAmbientOcclusionEnabled = m_ImageSettings.isAmbientOcclusionEnabled;
      view.ambientOcclusionRadius = m_ImageSettings.ambientOcclusionRadius;
      view.ambientOcclusionStrength = m_ImageSettings.ambientOcclusionStrength;
      view.isAmbientOcclusionViewEnabled = m_IsAmbientOcclusionViewEnabled;
      view.isCascadeViewEnabled = m_IsCascadeViewEnabled;
      view.isLightClusterViewEnabled = m_IsLightClusterViewEnabled;
      view.isSkeletonViewEnabled = m_IsSkeletonViewEnabled;
      return view;
   }
   return {
      .viewMatrix = m_Camera.GetViewMatrix(),
      .position = m_Camera.GetPosition(),
      .forward = m_Camera.GetForward(),
      .verticalFov = m_Camera.GetVerticalFov(),
      .nearDistance = m_NearDistance,
      .ev100 = m_Exposure.ev100,
      .isAutoExposureEnabled = m_Exposure.isAutomatic,
      .autoExposureSettings = {.compensation = m_Exposure.compensation},
      .bloomStrength = m_ImageSettings.isBloomEnabled ? m_ImageSettings.bloomStrength : 0.0f,
      .sampleCount = m_ImageSettings.sampleCount,
      .isAmbientOcclusionEnabled = m_ImageSettings.isAmbientOcclusionEnabled,
      .ambientOcclusionRadius = m_ImageSettings.ambientOcclusionRadius,
      .ambientOcclusionStrength = m_ImageSettings.ambientOcclusionStrength,
      .isCascadeViewEnabled = m_IsCascadeViewEnabled,
      .isLightClusterViewEnabled = m_IsLightClusterViewEnabled,
      .isSkeletonViewEnabled = m_IsSkeletonViewEnabled,
      .isAmbientOcclusionViewEnabled = m_IsAmbientOcclusionViewEnabled,
   };
}


SceneView
ViewportPanel::GetStillView(const Scene& scene) const {
   SceneView view = GetSceneView(scene);
   if (view.isAutoExposureEnabled) {
      view.ev100 = m_AutoExposure.GetEv100().value_or(view.ev100);
      view.isAutoExposureEnabled = false;
   }
   return view;
}


bool
ViewportPanel::IsViewingGameCamera(const Scene& scene) const {
   return m_IsPlaying && m_IsGameCameraEnabled && !m_Cameras.GetActiveCamera(scene).IsNull();
}


// Each frustum is drawn from the camera's position out to a fixed distance, since the real one
// never ends, with a triangle above its far edge to show which way is up, as most editors do.
// The frustum's shape uses the viewport's aspect ratio, which is what the camera would be
// rendered with if the game ran in a window of the viewport's size.
void
ViewportPanel::AddCameraFrustums(const Scene& scene) {
   constexpr float length = 1.0f;
   const float aspectRatio = static_cast<float>(m_ColorTexture.GetWidth()) / static_cast<float>(m_ColorTexture.GetHeight());
   scene.Each<const Camera, const WorldTransform>([&](const Entity entity, const Camera& camera, const WorldTransform& world) {
      const SceneView view = CreateSceneView(camera, world.Matrix);
      const rtm::vector4f up = rtm::vector_normalize3(world.Matrix.y_axis, rtm::vector_set(0.0f, 1.0f, 0.0f));
      const rtm::vector4f right = rtm::vector_cross3(view.forward, up);
      const float halfHeight = length * std::tan(0.5f * camera.VerticalFov);
      const float halfWidth = halfHeight * aspectRatio;

      const rtm::vector4f center = rtm::vector_mul_add(view.forward, length, view.position);
      const auto corner = [&](const float x, const float y) {
         return rtm::vector_mul_add(up, y * halfHeight, rtm::vector_mul_add(right, x * halfWidth, center));
      };
      const std::array corners = {corner(-1.0f, -1.0f), corner(1.0f, -1.0f), corner(1.0f, 1.0f), corner(-1.0f, 1.0f)};
      const rtm::vector4f apex = rtm::vector_mul_add(up, 1.6f * halfHeight, center);

      const bool isSelected = m_Selection.Contains(entity);
      const Color color = isSelected ? ToColor(Theme::Accent, 1.0f) : ToColor(Theme::TextMuted, 0.6f);
      const std::array<float, 4> lineColor = {color.r, color.g, color.b, color.a};
      for (size_t i = 0; i < corners.size(); ++i) {
         m_DebugLines.push_back({.from = view.position, .to = corners[i], .color = lineColor});
         m_DebugLines.push_back({.from = corners[i], .to = corners[(i + 1) % corners.size()], .color = lineColor});
      }
      m_DebugLines.push_back({.from = corners[3], .to = apex, .color = lineColor});
      m_DebugLines.push_back({.from = apex, .to = corners[2], .color = lineColor});
   });
}


ViewportPanel::CameraPreview::CameraPreview(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, const uint32_t width, const uint32_t height)
: color(CreateColorTexture(device, width, height))
, depth(CreateDepthTexture(device, width, height))
, image(imGuiRenderer, color) {
}


Entity
ViewportPanel::GetPreviewCamera(const Scene& scene) const {
   const Entity active = m_Selection.GetActive();
   if (IsViewingGameCamera(scene) || !scene.IsValid(active) || !scene.Has<Camera>(active)) {
      return {};
   }
   return active;
}


void
ViewportPanel::ResizePreview(const uint32_t width, const uint32_t height) {
   if (m_Preview && m_Preview->color.GetWidth() == width && m_Preview->color.GetHeight() == height) {
      return;
   }
   // As in Resize: the old textures may be in use by frames in flight.
   if (m_Preview) {
      m_Device.WaitIdle();
      m_Preview.reset();
   }
   m_Preview.emplace(m_Device, m_ImGuiRenderer, width, height);
}


void
ViewportPanel::DrawPreview(const Scene& scene, const Entity camera, const ImVec2 imagePosition, const ImVec2 imageSize) {
   const ImVec2 framebufferScale = ImGui::GetIO().DisplayFramebufferScale;
   const ImVec2 size = {std::floor(imageSize.x * s_PreviewScale), std::floor(imageSize.y * s_PreviewScale)};
   if (size.x < 16.0f || size.y < 16.0f) {
      return;
   }
   ResizePreview(static_cast<uint32_t>(std::lround(size.x * framebufferScale.x)), static_cast<uint32_t>(std::lround(size.y * framebufferScale.y)));

   const float margin = 12_lp;
   const ImVec2 min = {imagePosition.x + imageSize.x - size.x - margin, imagePosition.y + imageSize.y - size.y - margin};
   const ImVec2 max = {min.x + size.x, min.y + size.y};
   ImDrawList* drawList = ImGui::GetWindowDrawList();
   drawList->AddImage(m_Preview->image.GetId(), min, max);
   const float borderThickness = 1_lp;
   drawList->AddRect(min, max, ImGui::GetColorU32(Theme::Accent), 0.0f, borderThickness);

   // The camera's name over its top-left corner, so it is clear which camera this is.
   const std::string label = GetEntityLabel(scene, camera);
   const ImVec2 textPosition = {min.x + 6_lp, min.y + 4_lp};
   const ImVec2 textSize = ImGui::CalcTextSize(label.c_str());
   drawList->AddRectFilled({textPosition.x - 3_lp, textPosition.y - 1_lp}, {textPosition.x + textSize.x + 3_lp, textPosition.y + textSize.y + 1_lp}, ImGui::GetColorU32(Theme::WithAlpha(Theme::Background0, 0.75f)), 3_lp);
   drawList->AddText(textPosition, ImGui::GetColorU32(Theme::Text), label.c_str());
   m_IsPreviewPlaced = true;
}


void
ViewportPanel::RenderPreview(const Scene& scene, const Entity camera, CommandList& commandList) {
   CameraPreview& preview = *m_Preview;
   commandList.TransitionTexture(preview.color, preview.isNew ? TextureState::Undefined : TextureState::ShaderResource, TextureState::ColorAttachment);
   commandList.TransitionTexture(preview.depth, preview.isNew ? TextureState::Undefined : TextureState::DepthAttachment, TextureState::DepthAttachment);
   preview.isNew = false;

   // As the game would show it: the camera's own exposure, and no editing aids.
   SceneView view = CreateSceneView(scene.Get<Camera>(camera), scene.Get<WorldTransform>(camera).Matrix);
   if (camera != m_PreviewAutoExposureCamera) {
      m_PreviewAutoExposure.Reset();
      m_PreviewAutoExposureCamera = camera;
      view.isCameraCut = true;
   }
   view.autoExposure = &m_PreviewAutoExposure;
   m_SceneRenderer.Render(scene, view, commandList, preview.color.GetRenderTarget(), preview.depth.GetRenderTarget());
   commandList.TransitionTexture(preview.color, TextureState::ColorAttachment, TextureState::ShaderResource);
}


void
ViewportPanel::RecordPick(const Scene& scene, CommandList& commandList, const uint32_t inFlightIndex) {
   const ScissorRect region = GetPickRegion(m_PickRequest->from, m_PickRequest->to, m_EntityIdTexture.GetWidth(), m_EntityIdTexture.GetHeight());

   // The id pass reuses the depth texture, which the scene was just rendered into: the
   // DepthAttachment-to-DepthAttachment barrier orders the id pass's depth writes after the
   // scene's. The id texture's first use comes from Undefined, and later ones from the
   // CopySource state the previous pick left it in.
   commandList.TransitionTexture(m_DepthTexture, TextureState::DepthAttachment, TextureState::DepthAttachment);
   commandList.TransitionTexture(m_EntityIdTexture, m_IsEntityIdTextureNew ? TextureState::Undefined : TextureState::CopySource, TextureState::ColorAttachment);
   m_IsEntityIdTextureNew = false;

   m_SceneRenderer.RenderEntityIds(scene, GetSceneView(scene), commandList, m_EntityIdTexture.GetRenderTarget(), m_DepthTexture.GetRenderTarget(), region);

   commandList.TransitionTexture(m_EntityIdTexture, TextureState::ColorAttachment, TextureState::CopySource);
   // Copies need each row of 4-byte ids to start at an aligned address.
   const uint32_t alignment = m_Device.GetTextureCopyRowAlignment();
   const uint32_t rowPitch = (region.width * static_cast<uint32_t>(sizeof(uint32_t)) + alignment - 1) / alignment * alignment;
   Buffer buffer(m_Device, {.size = static_cast<uint64_t>(rowPitch) * region.height, .isHostReadable = true});
   commandList.CopyTextureToBuffer(m_EntityIdTexture, region, buffer, rowPitch);
   m_PendingPicks[inFlightIndex] = PendingPick{.buffer = std::move(buffer), .region = region, .rowPitch = rowPitch, .mode = m_PickRequest->mode, .iconIds = std::move(m_PickRequest->iconIds)};
}


void
ViewportPanel::CollectPick(const uint32_t inFlightIndex) {
   std::optional<PendingPick> pick = std::exchange(m_PendingPicks[inFlightIndex], std::nullopt);
   if (!pick) {
      return;
   }

   PickResult result = {.ids = std::move(pick->iconIds), .mode = pick->mode};
   std::vector<uint32_t> row(pick->region.width);
   for (uint32_t y = 0; y < pick->region.height; ++y) {
      pick->buffer.Read(std::as_writable_bytes(std::span(row)), static_cast<uint64_t>(y) * pick->rowPitch);
      CollectEntityIds(row, result.ids);
   }
   m_PickResult = std::move(result);
}


void
ViewportPanel::UpdateBoxSelect(const EditorContext& context, const bool isActive, const bool isDrag, const ImVec2 position, const ImVec2 size) {
   // Not where a click would not select: while it gives the game the mouse, or the game has it.
   const bool isSelecting = !m_CapturesOnClick && !context.isInputCaptured;
   const ImGuiIO& io = ImGui::GetIO();
   const ImVec2 mouse = {io.MousePos.x - position.x, io.MousePos.y - position.y};
   // A left press while another button already holds the viewport, to fly with Shift say, does not
   // activate it again, so it starts no box.
   if (isSelecting && io.KeyShift && ImGui::IsItemActivated() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
      m_BoxSelect = BoxSelect{.start = mouse, .isAdding = io.KeyCtrl};
   }
   if (!m_BoxSelect) {
      return;
   }
   // ImGui lets go of the button on Esc as well, so the rest of the drag does not move the camera.
   if (!isSelecting || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
      m_BoxSelect.reset();
      return;
   }

   const ImVec2 start = m_BoxSelect->start;
   if (isActive) {
      if (isDrag) {
         const ImVec2 end = {std::clamp(mouse.x, 0.0f, size.x), std::clamp(mouse.y, 0.0f, size.y)};
         const ImVec2 min = {position.x + std::min(start.x, end.x), position.y + std::min(start.y, end.y)};
         const ImVec2 max = {position.x + std::max(start.x, end.x), position.y + std::max(start.y, end.y)};
         ImDrawList* drawList = ImGui::GetWindowDrawList();
         drawList->AddRectFilled(min, max, ImGui::GetColorU32(Theme::WithAlpha(Theme::Accent, 0.15f)));
         drawList->AddRect(min, max, ImGui::GetColorU32(Theme::Accent), 0.0f, 1_lp);
      }
      return;
   }
   if (isDrag && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
      // As for a click, the gizmo goes back to the entity.
      m_SelectedCollider.reset();
      const ImVec2 scale = io.DisplayFramebufferScale;
      m_PickRequest = PickRequest{
         .from = {start.x * scale.x, start.y * scale.y},
         .to = {mouse.x * scale.x, mouse.y * scale.y},
         .mode = m_BoxSelect->isAdding ? PickMode::Add : PickMode::Replace,
      };
      CollectIconIds(m_Icons, {start.x, start.y}, {mouse.x, mouse.y}, m_PickRequest->iconIds);
   }
   m_BoxSelect.reset();
}


void
ViewportPanel::FrameBounds(const BoundingBox& bounds) {
   const float radius = GetRadius(bounds);
   m_Camera.FrameSphere(GetCenter(bounds), radius);
   m_NearDistance = radius * s_NearDistanceFraction;
}


void
ViewportPanel::FrameSelection(const Scene& scene) {
   std::vector<Entity> framed = GetTopmostEntities(scene, m_Selection.GetEntities());
   std::optional<BoundingBox> bounds;
   if (framed.empty()) {
      // The meshes alone, if there are any: a sun or an empty entity far away would make them tiny.
      bounds = m_SceneRenderer.ComputeBounds(scene);
      scene.Each<const Hierarchy>([&](const Entity entity, const Hierarchy& hierarchy) {
         if (hierarchy.Parent.IsNull()) {
            framed.push_back(entity);
         }
      });
   }
   if (!bounds) {
      bounds = ComputeFramingBounds(scene, framed, [&](const Entity entity) {
         return m_SceneRenderer.ComputeBounds(scene, entity);
      });
   }
   if (!bounds) {
      return;
   }
   const float radius = GetRadius(*bounds);
   m_Camera.FocusSphere(GetCenter(*bounds), radius);
   // Something small in a large scene may be nearer than the scene's near plane. It is never moved
   // further away, as the camera may go on from something large to something small without framing it.
   m_NearDistance = std::min(m_NearDistance, radius * s_NearDistanceFraction);
}


const ViewportExposure&
ViewportPanel::GetExposure() const {
   return m_Exposure;
}


void
ViewportPanel::SetExposure(const ViewportExposure& exposure) {
   m_Exposure = exposure;
}


const ViewportImageSettings&
ViewportPanel::GetImageSettings() const {
   return m_ImageSettings;
}


void
ViewportPanel::SetImageSettings(const ViewportImageSettings& settings) {
   m_ImageSettings = settings;
}


ViewportToolSettings
ViewportPanel::GetToolSettings() const {
   return {
      .isGridVisible = m_IsGridVisible,
      .areIconsVisible = m_AreIconsVisible,
      .gizmoOperation = m_Gizmo.GetOperation(),
      .gizmoSpace = m_Gizmo.GetSpace(),
   };
}


void
ViewportPanel::SetToolSettings(const ViewportToolSettings& settings) {
   m_IsGridVisible = settings.isGridVisible;
   m_AreIconsVisible = settings.areIconsVisible;
   m_Gizmo.SetOperation(settings.gizmoOperation);
   m_Gizmo.SetSpace(settings.gizmoSpace);
}


bool
ViewportPanel::IsGameCameraEnabled() const {
   return m_IsGameCameraEnabled;
}


void
ViewportPanel::SetGameCameraEnabled(const bool isEnabled) {
   m_IsGameCameraEnabled = isEnabled;
}


void
ViewportPanel::SetCapturesOnClick(const bool isCapturing) {
   m_CapturesOnClick = isCapturing;
}


void
ViewportPanel::SetToasts(Toasts* toasts) {
   m_Toasts = toasts;
}


bool
ViewportPanel::ConsumeCaptureRequest() {
   return std::exchange(m_IsCaptureRequested, false);
}


void
ViewportPanel::OnImGui(EditorContext& context) {
   const ImVec2 size = ImGui::GetContentRegionAvail();
   if (size.x < 1.0f || size.y < 1.0f) {
      return;
   }

   // The panel's size is in ImGui's display units; the texture needs one texel per pixel.
   const ImVec2 framebufferScale = ImGui::GetIO().DisplayFramebufferScale;
   const auto width = static_cast<uint32_t>(std::lround(size.x * framebufferScale.x));
   const auto height = static_cast<uint32_t>(std::lround(size.y * framebufferScale.y));
   if (width != m_ColorTexture.GetWidth() || height != m_ColorTexture.GetHeight()) {
      Resize(width, height);
   }

   m_IsPlaying = context.isPlaying;
   m_Selection = context.selection;
   const bool isViewingGameCamera = IsViewingGameCamera(context.scene);

   const ImVec2 position = ImGui::GetCursorScreenPos();
   ImGui::GetWindowDrawList()->AddImage(m_Image.GetId(), position, {position.x + size.x, position.y + size.y});
   m_IsImagePlaced = true;
   m_ImagePosition = position;
   m_ImageDisplaySize = size;
   // A frame around a scene being played, so that it is never mistaken for the one being
   // edited: what is changed in it now is thrown away when play stops.
   if (context.isPlaying) {
      const float thickness = 2_lp;
      const float inset = 0.5f * thickness;
      ImGui::GetWindowDrawList()->AddRect({position.x + inset, position.y + inset}, {position.x + size.x - inset, position.y + size.y - inset}, ImGui::GetColorU32(Theme::Accent), 0.0f, thickness);
   }

   // The gizmo is drawn over the image, with the projection the scene is rendered with, so its
   // handles sit exactly on the entity.
   if (!context.isInputCaptured) {
      HandleShortcuts(context.scene);
   }
   // A pick finished since the last frame: select what it found, or nothing if it found
   // empty space. A Ctrl+click on empty space, most likely a near miss, changes nothing, and nor
   // does adding an empty box.
   if (const std::optional<PickResult> pick = std::exchange(m_PickResult, std::nullopt)) {
      std::vector<Entity> entities = FindPickedEntities(context.scene, pick->ids);
      switch (pick->mode) {
         case PickMode::Replace:
            context.selection.Set(std::move(entities));
            break;
         case PickMode::Toggle:
            for (const Entity entity : entities) {
               context.selection.Toggle(entity);
            }
            break;
         case PickMode::Add:
            context.selection.Add(entities);
            break;
      }
   }

   const Entity active = context.selection.GetActive();
   const bool hasSelection = context.scene.IsValid(active);
   // What the gizmo moves, and what is outlined: each with its descendants.
   const std::vector<Entity> topmost = GetTopmostEntities(context.scene, context.selection.GetEntities());
   // The gizmo works through the editor camera, so it is left out of the game camera's view.
   const bool isGizmoShown = hasSelection && !isViewingGameCamera;
   m_OutlinedEntities.clear();
   m_FaintlyOutlinedEntities.clear();
   if (hasSelection) {
      CollectSubtree(context.scene, active, m_OutlinedEntities);
   }
   for (const Entity entity : topmost) {
      if (entity != active) {
         CollectSubtree(context.scene, entity, m_FaintlyOutlinedEntities);
      }
   }
   m_OutlineWidth = 2.0f * GetUiScale() * framebufferScale.x;

   // A collider belongs to the entity it was chosen on, and lasts no longer than that is active.
   if (active != m_SelectedColliderEntity) {
      m_SelectedCollider.reset();
      m_SelectedColliderEntity = active;
   }
   const rtm::matrix4x4f projection = CreatePerspectiveMatrix(m_Camera.GetVerticalFov(), size.x / size.y, m_NearDistance);
   const rtm::matrix4x4f viewProjection = rtm::matrix_mul(m_Camera.GetViewMatrix(), projection);
   UpdateIcons(context, viewProjection, position, size);
   std::optional<size_t> hoveredCollider;
   m_ColliderJoints.clear();
   if (isGizmoShown) {
      hoveredCollider = DrawColliderHandles(context.scene, active, viewProjection, position, size);
   }
   if (m_SelectedCollider && *m_SelectedCollider >= m_ColliderJoints.size()) {
      m_SelectedCollider.reset();
   }
   if (m_SelectedCollider && !m_BoxSelect && !context.isInputCaptured && ImGui::IsKeyPressed(ImGuiKey_Escape, false) && ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows)) {
      m_SelectedCollider.reset();
   }

   if (isGizmoShown) {
      // A drag of the gizmo is recorded for undo as one step, when it ends.
      const std::span<const Entity> edited = m_SelectedCollider ? std::span(&active, 1) : std::span(topmost);
      m_GizmoEditRecorder.Begin(context.scene, context.components, edited);
      m_Gizmo.SetSnapping(ImGui::GetIO().KeyCtrl);
      bool isMoved = false;
      std::string description;
      if (m_SelectedCollider) {
         JiggleBonesCollider& collider = context.scene.Get<JiggleBones>(active).Colliders[*m_SelectedCollider];
         isMoved = m_Gizmo.DrawCollider(collider, m_ColliderJoints[*m_SelectedCollider], m_Camera.GetViewMatrix(), projection, position, size, !m_IsCameraMoving);
         description = GetColliderEditDescription(m_Gizmo.GetOperation(), collider);
      } else {
         isMoved = m_Gizmo.Draw(context.scene, active, topmost, m_Camera.GetViewMatrix(), projection, position, size, !m_IsCameraMoving);
         description = GetGizmoEditDescription(m_Gizmo.GetOperation(), context.scene, topmost);
      }
      m_GizmoEditRecorder.End(context, isMoved, m_Gizmo.IsUsing(), description);
   } else {
      m_GizmoEditRecorder.End(context, false, false, {});
   }

   // An invisible button covering the panel takes the mouse, so that a drag which starts in
   // the viewport keeps steering the camera even if the cursor leaves it.
   //
   // While the mouse is over one of the gizmo's handles the button is left out, for two
   // reasons. A click there is meant for the gizmo, not the camera. And ImGuizmo only starts a
   // drag when no ImGui item is hovered (it is not an ImGui item itself, so it cannot take part
   // in ImGui's usual arbitration of who gets the mouse). IsOver reports the previous frame,
   // so the handle under the mouse takes over a frame after the mouse reaches it, which is
   // too short to notice.
   //
   // A collider's dot under the mouse takes the click the same way, as long as the gizmo's
   // handles are not under it too: they are drawn over the dots.
   const bool isGizmoUnderMouse = isGizmoShown && !m_IsCameraMoving && TransformGizmo::IsOver();
   const bool isColliderUnderMouse = hoveredCollider && !isGizmoUnderMouse && !m_IsCameraMoving && !m_Gizmo.IsUsing();
   bool isHovered = false;
   bool isActive = false;
   if (isGizmoUnderMouse) {
      isHovered = ImGui::IsWindowHovered();
      ImGui::Dummy(size);
   } else if (isColliderUnderMouse) {
      isHovered = ImGui::IsWindowHovered();
      ImGui::Dummy(size);
      const JiggleBonesCollider& collider = context.scene.Get<const JiggleBones>(active).Colliders[*hoveredCollider];
      const bool isSelected = m_SelectedCollider == hoveredCollider;
      if (isHovered) {
         ImGui::SetTooltip("%s", std::format("Collider on {}. Click to {} it.", collider.Joint, isSelected ? "stop editing" : "edit").c_str());
         if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            m_SelectedCollider = isSelected ? std::nullopt : hoveredCollider;
         }
      }
   } else {
      const bool isClicked = ImGui::InvisibleButton("##Viewport", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
      isHovered = ImGui::IsItemHovered();
      isActive = ImGui::IsItemActive();

      // A left click that did not turn into a drag (an orbit, or a box) picks the entity under the
      // mouse. The button reports the click when the button is released over it. How far
      // the mouse strayed while held is checked, rather than where it ended up, so an orbit
      // that comes back to where it started does not count as a click.
      const ImGuiIO& clickIo = ImGui::GetIO();
      const bool isDrag = clickIo.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] >= clickIo.MouseDragThreshold * clickIo.MouseDragThreshold;
      //
      // While the scene plays, the click gives the game the mouse and keyboard instead. It is
      // taken on release, so the button is up again by the time the game has the mouse, and
      // the click does not reach the game as a press.
      if (isClicked && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && !isDrag && m_CapturesOnClick) {
         m_IsCaptureRequested = true;
      } else if (isClicked && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && !isDrag) {
         // Picking something else, or nothing, hands the gizmo back to the entity.
         m_SelectedCollider.reset();
         const ImVec2 mouse = ImGui::GetMousePos();
         const PickMode mode = clickIo.KeyCtrl ? PickMode::Toggle : PickMode::Replace;
         // An icon under the mouse is over whatever the id pass would find there, which is not looked for.
         if (const Entity iconEntity = FindIconAt(m_Icons, {mouse.x - position.x, mouse.y - position.y}); !iconEntity.IsNull()) {
            m_PickResult = PickResult{.ids = {GetPickId(iconEntity)}, .mode = mode};
         } else {
            const std::array<float, 2> pixel = {(mouse.x - position.x) * framebufferScale.x, (mouse.y - position.y) * framebufferScale.y};
            m_PickRequest = PickRequest{.from = pixel, .to = pixel, .mode = mode};
         }
      }
      UpdateBoxSelect(context, isActive, isDrag, position, size);
   }
   m_IsCameraMoving = isActive;

   // A model or prefab dragged from the asset browser and dropped on the view is added to the
   // scene as a root, or under a prefab's root (see GetTopLevelParent), where its file placed it.
   // Placing it under the mouse, on whatever surface is there, would need the depth of the pixel
   // under it, which picking could provide.
   if (ImGui::BeginDragDropTarget()) {
      static constexpr std::array types = {AssetType::Model, AssetType::Prefab};
      if (const std::optional<AssetId> asset = AcceptAssetDrop(context.assetDatabase, types)) {
         const AssetInfo* info = context.assetDatabase.FindAsset(*asset);
         if (info != nullptr && info->type == AssetType::Prefab) {
            InstantiatePrefabAsset(context, *asset, GetTopLevelParent(context));
         } else {
            InstantiateModelAsset(context, *asset, GetTopLevelParent(context));
         }
         // The focus is still where the drag began. It follows what was dropped, now selected, so
         // that the entity shortcuts act on it.
         ImGui::SetWindowFocus();
      }
      ImGui::EndDragDropTarget();
   }

   // Left drag orbits, middle drag pans, and the wheel zooms. Holding the right button flies:
   // the mouse looks around, WASD moves, Q and E go down and up, Shift goes faster, and the
   // wheel sets the speed. The keys only count while the right button is held, so they stay
   // free for other uses. Through the game camera, the editor camera stays where it is: moving
   // it unseen would only be confusing when switching back. It also stays put while a box is being
   // dragged, so that what is in the box does not move.
   const ImGuiIO& io = ImGui::GetIO();
   const bool isCameraFixed = isViewingGameCamera || m_BoxSelect;
   const bool isCameraControlled = (isActive || isHovered) && !isCameraFixed;
   const bool isFlying = isCameraControlled && isActive && ImGui::IsMouseDown(ImGuiMouseButton_Right);
   const auto axis = [isFlying](const ImGuiKey negative, const ImGuiKey positive) {
      if (!isFlying) {
         return 0.0f;
      }
      return (ImGui::IsKeyDown(positive) ? 1.0f : 0.0f) - (ImGui::IsKeyDown(negative) ? 1.0f : 0.0f);
   };
   const bool isDragging = isCameraControlled && isActive;
   m_Camera.Update({
      .deltaX = isDragging ? io.MouseDelta.x : 0.0f,
      .deltaY = isDragging ? io.MouseDelta.y : 0.0f,
      .scroll = (isHovered || isFlying) && !isCameraFixed ? io.MouseWheel : 0.0f,
      .isOrbiting = isDragging && !isFlying && ImGui::IsMouseDown(ImGuiMouseButton_Left),
      .isPanning = isDragging && !isFlying && ImGui::IsMouseDown(ImGuiMouseButton_Middle),
      .isFlying = isFlying,
      .moveRight = axis(ImGuiKey_A, ImGuiKey_D),
      .moveUp = axis(ImGuiKey_Q, ImGuiKey_E),
      .moveForward = axis(ImGuiKey_S, ImGuiKey_W),
      .isMovingFast = isFlying && io.KeyShift,
      .deltaTime = io.DeltaTime,
      .viewportHeight = size.y,
   });

   if (const Entity previewCamera = GetPreviewCamera(context.scene); !previewCamera.IsNull()) {
      DrawPreview(context.scene, previewCamera, position, size);
   }

   ImGui::SetCursorScreenPos({position.x + 8_lp, position.y + 8_lp});
   DrawOverlay(context.scene);
   if (m_Toasts) {
      // Under the toolbar, which is the last item drawn.
      m_Toasts->Draw(*ImGui::GetWindowDrawList(), {position.x + 8_lp, ImGui::GetItemRectMax().y + 8_lp}, std::min(420_lp, size.x - 16_lp));
   }

   // How to give the game the mouse and keyboard, and how to get them back, along the bottom.
   const char* hint = nullptr;
   if (context.isInputCaptured) {
      hint = "Press Alt+M to release the mouse, or Alt+C for the editor camera";
   } else if (m_CapturesOnClick) {
      hint = "Click to control the game";
   } else if (m_IsPlaying && !m_IsGameCameraEnabled) {
      hint = "Editor camera. Press Alt+C to return to the game camera";
   }
   if (hint) {
      const ImVec2 textSize = ImGui::CalcTextSize(hint);
      const ImVec2 textPosition = {position.x + 0.5f * (size.x - textSize.x), position.y + size.y - textSize.y - 12_lp};
      ImDrawList* drawList = ImGui::GetWindowDrawList();
      const float padding = 6_lp;
      drawList->AddRectFilled({textPosition.x - padding, textPosition.y - padding}, {textPosition.x + textSize.x + padding, textPosition.y + textSize.y + padding}, ImGui::GetColorU32(Theme::WithAlpha(Theme::Background0, 0.75f)), 4_lp);
      drawList->AddText(textPosition, ImGui::GetColorU32(Theme::Text), hint);
   }
}


void
ViewportPanel::Resize(const uint32_t width, const uint32_t height) {
   // The old textures may still be in use by frames in flight, so the GPU is drained before
   // they are destroyed. That stalls the CPU, but only while the panel is being resized. A
   // queue of resources to destroy once their frames complete would avoid the stall, at the
   // cost of more machinery than the editor needs yet.
   m_Device.WaitIdle();
   m_ColorTexture = CreateColorTexture(m_Device, width, height);
   m_DepthTexture = CreateDepthTexture(m_Device, width, height);
   m_EntityIdTexture = CreateEntityIdTexture(m_Device, width, height);
   m_IsEntityIdTextureNew = true;
   m_SelectionOutline.Resize(width, height);
   m_Image.SetTexture(m_ColorTexture);
   m_AreTexturesNew = true;
}


std::optional<size_t>
ViewportPanel::DrawColliderHandles(const Scene& scene, const Entity entity, const rtm::matrix4x4f& viewProjection, const ImVec2 position, const ImVec2 size) {
   const JiggleBones* jiggle = scene.TryGet<const JiggleBones>(entity);
   if (!m_IsIKViewEnabled || !jiggle) {
      return std::nullopt;
   }
   // The last update's joints match the component's colliders, unless a collider was added or
   // removed since, when the next update finds them again.
   JiggleDebug debug = m_Jiggle.Inspect(scene, entity);
   if (debug.colliderJoints.size() != jiggle->Colliders.size()) {
      return std::nullopt;
   }
   m_ColliderJoints = std::move(debug.colliderJoints);

   ImDrawList& drawList = *ImGui::GetWindowDrawList();
   drawList.PushClipRect(position, {position.x + size.x, position.y + size.y}, true);
   const ImVec2 mouse = ImGui::GetMousePos();
   const float radius = 5_lp;
   const float hitRadius = 8_lp;
   std::optional<size_t> hovered;
   float hoveredDistanceSquared = hitRadius * hitRadius;
   for (size_t i = 0; i < m_ColliderJoints.size(); ++i) {
      const JiggleBonesCollider& collider = jiggle->Colliders[i];
      const Transform& joint = m_ColliderJoints[i];
      const rtm::vector4f middle = rtm::vector_mul(rtm::vector_add(rtm::vector_load3(collider.Start.data()), rtm::vector_load3(collider.End.data())), 0.5f);
      const rtm::vector4f world = rtm::vector_add(joint.Translation, rtm::quat_mul_vector3(middle, joint.Rotation));
      const std::optional<ImVec2> point = ProjectToImage(world, viewProjection, position, size);
      if (!point) {
         continue;
      }
      const float dx = point->x - mouse.x;
      const float dy = point->y - mouse.y;
      if (dx * dx + dy * dy < hoveredDistanceSquared) {
         hoveredDistanceSquared = dx * dx + dy * dy;
         hovered = i;
      }
      // The selected collider in the selection's colour; the others in the colour the IK view
      // draws colliders in.
      const ImVec4 color = m_SelectedCollider == i ? Theme::SelectionOutline : ImVec4(0.5f, 0.5f, 1.0f, 1.0f);
      drawList.AddCircleFilled(*point, radius, ImGui::GetColorU32(color));
      drawList.AddCircle(*point, radius, ImGui::GetColorU32(Theme::Background0), 0, 1_lp);
   }
   drawList.PopClipRect();
   return hovered;
}


// Each icon is on a dark disc, so that it can be made out against any scene. A selected entity's has a ring
// in the outline's color, as do those below a selected entity: the outline goes around its children too,
// and is fainter for those other than the active one.
void
ViewportPanel::UpdateIcons(const EditorContext& context, const rtm::matrix4x4f& viewProjection, const ImVec2 position, const ImVec2 size) {
   m_Icons.clear();
   const Scene& scene = context.scene;
   // They are placed as the editor camera sees them, and are no part of what the game shows.
   if (!m_AreIconsVisible || IsViewingGameCamera(scene)) {
      return;
   }
   m_Icons = FindEntityIcons(scene, {
      .viewProjection = viewProjection,
      .verticalFov = m_Camera.GetVerticalFov(),
      .nearDistance = m_NearDistance,
      .width = size.x,
      .height = size.y,
      .minRadius = 8_lp,
      .maxRadius = 13_lp,
   });

   const Entity active = context.selection.GetActive();
   const auto getRingAlpha = [&](const Entity entity) {
      float alpha = 0.0f;
      for (Entity current = entity; !current.IsNull(); current = scene.GetParent(current)) {
         if (current == active) {
            return 1.0f;
         }
         if (context.selection.Contains(current)) {
            alpha = s_FaintOutlineAlpha;
         }
      }
      return alpha;
   };
   ImDrawList& drawList = *ImGui::GetWindowDrawList();
   drawList.PushClipRect(position, {position.x + size.x, position.y + size.y}, true);
   for (const EntityIcon& icon : m_Icons) {
      const ImVec2 center = {position.x + icon.center[0], position.y + icon.center[1]};
      drawList.AddCircleFilled(center, icon.radius, ImGui::GetColorU32(Theme::WithAlpha(Theme::Background0, 0.7f)));
      // Whole pixels, as each size of a glyph is drawn into the font atlas once.
      const float glyphSize = std::round(1.4f * icon.radius);
      const ImVec2 topLeft = {std::round(center.x - 0.5f * glyphSize), std::round(center.y - 0.5f * glyphSize)};
      Widgets::DrawIcon(drawList, topLeft, glyphSize, GetIcon(icon.kind), ImGui::GetColorU32(Theme::IconForeground), ImGui::GetColorU32(Theme::IconBackground));
      if (const float alpha = getRingAlpha(icon.entity); alpha > 0.0f) {
         drawList.AddCircle(center, icon.radius, ImGui::GetColorU32(Theme::WithAlpha(Theme::SelectionOutline, alpha)), 0, 2_lp);
      }
   }
   drawList.PopClipRect();
}


// W, E and R pick the gizmo's operation and F frames the selection, as in most 3D editors, while the
// viewport is hovered or focused. They are left alone while the right button is held, when W and E fly
// the camera, with Ctrl held, and while text is being typed anywhere. A playing game that has the
// keyboard gets them instead (see EditorContext::isInputCaptured).
void
ViewportPanel::HandleShortcuts(const Scene& scene) {
   const ImGuiIO& io = ImGui::GetIO();
   const bool isViewportTargeted = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) || ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
   if (!isViewportTargeted || io.WantTextInput || io.KeyCtrl || ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
      return;
   }
   if (ImGui::IsKeyPressed(ImGuiKey_W, false)) {
      m_Gizmo.SetOperation(TransformGizmo::Operation::Translate);
   } else if (ImGui::IsKeyPressed(ImGuiKey_E, false)) {
      m_Gizmo.SetOperation(TransformGizmo::Operation::Rotate);
   } else if (ImGui::IsKeyPressed(ImGuiKey_R, false)) {
      m_Gizmo.SetOperation(TransformGizmo::Operation::Scale);
   }
   // Not through the game camera, where the editor camera would move unseen, nor in the middle of a
   // drag of a box or the gizmo, which are measured against a view that stays put.
   if (ImGui::IsKeyPressed(ImGuiKey_F, false) && !IsViewingGameCamera(scene) && !m_BoxSelect && !m_Gizmo.IsUsing()) {
      FrameSelection(scene);
   }
}


// Viewport settings, floating over the top-left corner of the image. It is a child window,
// so that it takes the mouse ahead of the viewport underneath.
void
ViewportPanel::DrawOverlay(const Scene& scene) {
   const ScopedColor background(ImGuiCol_ChildBg, Theme::WithAlpha(Theme::Background0, 0.75f));
   const ScopedStyle padding(ImGuiStyleVar_WindowPadding, ImVec2(6_lp, 4_lp));
   const ScopedStyle rounding(ImGuiStyleVar_ChildRounding, 4_lp);
   if (ImGui::BeginChild("##Overlay", {0.0f, 0.0f}, ImGuiChildFlags_AutoResizeX | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar)) {
      // Icon buttons in groups: the gizmo's operation, with the current one filled, and the space
      // its handles follow; the camera; then what is drawn over the scene, each filled while it
      // is shown. Wider gaps separate the groups.
      const float buttonSpacing = 2_lp;
      const float groupSpacing = 12_lp;
      const auto operationButton = [&](const char* id, const DuotoneIcon& icon, const TransformGizmo::Operation operation, const char* tooltip) {
         if (Widgets::IconButton(id, icon, tooltip, m_Gizmo.GetOperation() == operation)) {
            m_Gizmo.SetOperation(operation);
         }
         ImGui::SameLine(0.0f, buttonSpacing);
      };
      operationButton("##Move", DuotoneIcons::ArrowsOutCardinal, TransformGizmo::Operation::Translate, "Move the selection (W). Hold Ctrl to snap.");
      operationButton("##Rotate", DuotoneIcons::ArrowClockwise, TransformGizmo::Operation::Rotate, "Rotate the selection (E). Hold Ctrl to snap.");
      operationButton("##Scale", DuotoneIcons::ArrowsOut, TransformGizmo::Operation::Scale, "Scale the selection (R). Hold Ctrl to snap.");

      {
         const bool isLocal = m_Gizmo.GetSpace() == TransformGizmo::Space::Local;
         const ScopedDisabled disabled(m_Gizmo.GetOperation() == TransformGizmo::Operation::Scale);
         const char* tooltip = isLocal ? "Handles follow the selection's own axes. Click to follow the world's. Scaling always uses the selection's own." : "Handles follow the world's axes. Click to follow the selection's own. Scaling always uses the selection's own.";
         if (Widgets::IconButton("##Space", isLocal ? DuotoneIcons::Cube : DuotoneIcons::Globe, tooltip)) {
            m_Gizmo.SetSpace(isLocal ? TransformGizmo::Space::World : TransformGizmo::Space::Local);
         }
      }

      // Which camera a playing scene is seen through.
      if (m_IsPlaying) {
         ImGui::SameLine(0.0f, groupSpacing);
         const bool hasCamera = !m_Cameras.GetActiveCamera(scene).IsNull();
         const ScopedDisabled disabled(!hasCamera);
         const char* tooltip = hasCamera ? "See the scene through its active camera, as the game shows it. Turn off to look around with the editor camera (Alt+C)." : "The scene has no Camera, so it is seen through the editor camera. Add a Camera component to an entity to give the game a view.";
         if (Widgets::IconButton("##GameCamera", DuotoneIcons::VideoCamera, tooltip, m_IsGameCameraEnabled && hasCamera)) {
            m_IsGameCameraEnabled = !m_IsGameCameraEnabled;
         }
      }

      // Through the game camera, the exposure is the camera's own. With automatic exposure, the
      // value edited is the compensation, and the exposure measured is shown in the tooltip.
      ImGui::SameLine(0.0f, groupSpacing);
      {
         const ScopedDisabled disabled(IsViewingGameCamera(scene));
         if (Widgets::IconButton("##AutoExposure", DuotoneIcons::Aperture, "Automatic exposure: measure the image and adapt to it, as the eye does, instead of using a fixed exposure value. Through the game camera, the camera's own setting is used.", m_Exposure.isAutomatic)) {
            m_Exposure.isAutomatic = !m_Exposure.isAutomatic;
         }
         ImGui::SameLine(0.0f, buttonSpacing);
         ImGui::SetNextItemWidth(70_lp);
         if (m_Exposure.isAutomatic) {
            Widgets::FloatValue("##ExposureCompensation", m_Exposure.compensation, {.speed = 0.02f, .min = -8.0f, .max = 8.0f, .format = "%+.1f EV"});
         } else {
            Widgets::FloatValue("##Ev100", m_Exposure.ev100, {.speed = 0.05f, .min = -6.0f, .max = 24.0f, .format = "EV %.1f"});
         }
      }
      if (m_Exposure.isAutomatic) {
         const std::optional<float> measured = m_AutoExposure.GetEv100();
         const std::string exposure = measured ? std::format(" Now EV {:.1f}.", *measured) : std::string();
         ImGui::SetItemTooltip("%s", std::format("Exposure compensation: stops added to the measured exposure. Positive brightens the image, negative darkens it.{} Through the game camera, the camera's own settings are used.", exposure).c_str());
      } else {
         ImGui::SetItemTooltip("Exposure: the camera's exposure value at ISO 100. Match it to the scene: about 15 in sunlight, 12 overcast, 7 indoors. For a given scene, higher lets in less light, so the image is darker. Through the game camera, the camera's own is used.");
      }

      const auto toggleButton = [](const char* id, const DuotoneIcon& icon, bool& isEnabled, const char* tooltip) {
         if (Widgets::IconButton(id, icon, tooltip, isEnabled)) {
            isEnabled = !isEnabled;
         }
      };
      ImGui::SameLine(0.0f, groupSpacing);
      toggleButton("##Bloom", DuotoneIcons::Sparkle, m_ImageSettings.isBloomEnabled, "Bloom: spread a faint glow around bright light, such as highlights, the sun and emissive surfaces, as a camera's lens does.");
      // Its settings, in a drop-down with no preview: just the arrow, beside the toggle. Through the
      // game camera, the strength is the camera's own.
      ImGui::SameLine(0.0f, 0.0f);
      {
         const ScopedDisabled disabled(IsViewingGameCamera(scene));
         ImGui::SetNextWindowSizeConstraints(ImVec2(220_lp, 0.0f), ImVec2(std::numeric_limits<float>::max(), std::numeric_limits<float>::max()));
         if (ImGui::BeginCombo("##BloomSettings", nullptr, ImGuiComboFlags_NoPreview)) {
            if (const PropertyTable table("Bloom"); table) {
               Widgets::SetNextRowTooltip("How much of the image's light is spread into the glow. 0.04 is subtle, like a clean lens; 0.15 to 0.3 is a stylised glow, which also softens the image a little.");
               Widgets::Float("Strength", m_ImageSettings.bloomStrength, {.speed = 0.002f, .min = 0.0f, .max = 1.0f, .format = "%.3f"});
            }
            ImGui::EndCombo();
         }
      }
      ImGui::SetItemTooltip("Bloom settings: its strength. Through the game camera, the camera's own is used.");
      ImGui::SameLine(0.0f, buttonSpacing);
      toggleButton("##AmbientOcclusion", DuotoneIcons::CircleHalf, m_ImageSettings.isAmbientOcclusionEnabled, "Ambient occlusion: darken the light from the surroundings where nearby geometry hides part of them, such as under feet and in corners.");
      // Its settings, in a drop-down with no preview: just the arrow, beside the toggle.
      ImGui::SameLine(0.0f, 0.0f);
      ImGui::SetNextWindowSizeConstraints(ImVec2(220_lp, 0.0f), ImVec2(std::numeric_limits<float>::max(), std::numeric_limits<float>::max()));
      if (ImGui::BeginCombo("##AmbientOcclusionSettings", nullptr, ImGuiComboFlags_NoPreview)) {
         if (const PropertyTable table("AmbientOcclusion"); table) {
            Widgets::SetNextRowTooltip("The distance within which geometry occludes. Larger darkens wider areas, such as between objects; smaller keeps it to contact and creases.");
            Widgets::Float("Radius", m_ImageSettings.ambientOcclusionRadius, {.speed = 0.01f, .min = 0.05f, .max = 5.0f, .format = "%.2f m"});
            Widgets::SetNextRowTooltip("How strongly it darkens: 1 as computed, which is physically right; 0 not at all.");
            Widgets::Float("Strength", m_ImageSettings.ambientOcclusionStrength, {.speed = 0.005f, .min = 0.0f, .max = 1.0f, .format = "%.2f"});
         }
         ImGui::EndCombo();
      }
      ImGui::SetItemTooltip("Ambient occlusion settings: its radius and strength.");
      ImGui::SameLine(0.0f, buttonSpacing);
      {
         constexpr std::array<uint32_t, 4> sampleCounts = {1, 2, 4, 8};
         const auto label = [](const uint32_t count) {
            return count == 1 ? std::string("No MSAA") : std::format("MSAA {}x", count);
         };
         ImGui::SetNextItemWidth(84_lp);
         if (ImGui::BeginCombo("##Msaa", label(m_ImageSettings.sampleCount).c_str())) {
            for (const uint32_t count : sampleCounts) {
               if (ImGui::Selectable(label(count).c_str(), count == m_ImageSettings.sampleCount)) {
                  m_ImageSettings.sampleCount = count;
               }
            }
            ImGui::EndCombo();
         }
         ImGui::SetItemTooltip("Multisample anti-aliasing: samples per pixel. More smooth the edges of triangles, and of cut-out surfaces such as leaves, fur cards and fences, which are then drawn with alpha to coverage. Each sample costs memory and some speed.");
      }
      ImGui::SameLine(0.0f, buttonSpacing);
      toggleButton("##Grid", DuotoneIcons::GridFour, m_IsGridVisible, "Grid: show a grid on the ground plane, with the X and Z axes.");
      ImGui::SameLine(0.0f, buttonSpacing);
      toggleButton("##Icons", DuotoneIcons::MapPin, m_AreIconsVisible, "Icons: mark lights, cameras, sounds and other entities that have no mesh, so that they can be seen and clicked.");
      ImGui::SameLine(0.0f, buttonSpacing);
      toggleButton("##Cascades", DuotoneIcons::Stack, m_IsCascadeViewEnabled, "Shadow cascades: tint each shadow cascade a different color.");
      ImGui::SameLine(0.0f, buttonSpacing);
      toggleButton("##LightClusters", DuotoneIcons::Lightbulb, m_IsLightClusterViewEnabled, "Light clusters: show how many lights each part of the view is lit by, in place of the scene: black for none, then blue through green and yellow to red, for 16 or more. Lights with no range, and directional lights, light everything and are not counted.");
      ImGui::SameLine(0.0f, buttonSpacing);
      toggleButton("##AmbientOcclusionView", DuotoneIcons::CircleHalfTilt, m_IsAmbientOcclusionViewEnabled, "Ambient occlusion view: show the ambient occlusion alone, as grey, in place of the scene: white is open, darker is more occluded.");
      ImGui::SameLine(0.0f, buttonSpacing);
      toggleButton("##Skeletons", DuotoneIcons::Bone, m_IsSkeletonViewEnabled, "Skeletons: draw every skeleton's bones, and each joint's axes (x red, y green, z blue).");
      ImGui::SameLine(0.0f, buttonSpacing);
      toggleButton("##IK", DuotoneIcons::LineSegments, m_IsIKViewEnabled, "IK: draw each IK chain as solved (green if it reached its target, red if not), its target (cyan) and its pole (magenta).");
      ImGui::SameLine(0.0f, buttonSpacing);
      toggleButton("##Physics", DuotoneIcons::CubeTransparent, m_IsPhysicsViewEnabled, "Physics: draw every collider: static grey, kinematic blue, dynamic orange, and characters' capsules green. While playing, each character's ground spring: its ray (green if grounded, red if too steep, grey if not grounded) and a yellow cross where the ground would be at the spring's rest length.");
      ImGui::SameLine(0.0f, buttonSpacing);
      toggleButton("##Ai", DuotoneIcons::Brain, m_IsAiViewEnabled, "AI: draw how far and how wide each Sight sees. While playing, a line to each point it looks for on its target (green if seen, red to whatever is in the way), and a cyan cross where it last saw it. Each Steering Agent's goal (magenta) and velocity (blue), and where it looked for a way round something (green if clear, red if not).");
      ImGui::SameLine(0.0f, buttonSpacing);
      toggleButton("##Scripts", DuotoneIcons::Code, m_IsScriptViewEnabled, "Scripts: draw the lines scripts draw with DebugDraw while the game plays.");

      ImGui::SameLine(0.0f, groupSpacing);
      const ScopedColor muted(ImGuiCol_Text, Theme::TextMuted);
      ImGui::AlignTextToFramePadding();
      ImGui::Text("%.1f ms", static_cast<double>(1000.0f / ImGui::GetIO().Framerate));
   }
   ImGui::EndChild();
}

}
