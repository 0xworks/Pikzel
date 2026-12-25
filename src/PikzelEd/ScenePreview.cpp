#include "PikzelEd/ScenePreview.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Renderer/Camera.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/SceneRenderer.h"
#include "Pikzel/Renderer/SceneView.h"
#include "PikzelEd/AssetPreviewScene.h"
#include "PikzelEd/Panels/ViewportPanel.h"
#include "PikzelImGui/DuotoneIcons.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/LogicalPixels.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"
#include "PikzelImGui/Widgets.h"

#include <rtm/matrix4x4f.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace Pikzel {

namespace {

// The textures start small; the first frame resizes them to the image.
constexpr uint32_t s_InitialSize = 64;

}


std::optional<ImVec2>
ScenePreview::View::Project(const rtm::vector4f& point) const {
   const rtm::vector4f clip = rtm::matrix_mul_vector(rtm::vector_set(rtm::vector_get_x(point), rtm::vector_get_y(point), rtm::vector_get_z(point), 1.0f), viewProjection);
   // w is the distance in front of the camera.
   const float w = rtm::vector_get_w(clip);
   if (!(w > 0.0f)) {
      return std::nullopt;
   }
   return ImVec2(position.x + (0.5f + 0.5f * rtm::vector_get_x(clip) / w) * size.x, position.y + (0.5f - 0.5f * rtm::vector_get_y(clip) / w) * size.y);
}


ScenePreview::ScenePreview(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, AssetManager& assets, const uint32_t framesInFlight)
: m_Device(device)
, m_Assets(assets)
, m_FramesInFlight(framesInFlight)
, m_ColorTexture(device, {.width = s_InitialSize, .height = s_InitialSize, .format = ViewportPanel::ColorFormat, .usage = TextureUsage::ColorAttachment | TextureUsage::ShaderResource})
, m_DepthTexture(device, {.width = s_InitialSize, .height = s_InitialSize, .format = ViewportPanel::DepthFormat, .usage = TextureUsage::DepthAttachment})
, m_Image(imGuiRenderer, m_ColorTexture)
, m_Grid(device, ViewportPanel::ColorFormat, ViewportPanel::DepthFormat)
, m_Ev100(GetPreviewEv100()) {}


// The textures and the renderer's GPU resources may still be in use by frames in flight.
ScenePreview::~ScenePreview() {
   m_Device.WaitIdle();
}


Scene&
ScenePreview::GetScene() {
   return m_Scene;
}


const Scene&
ScenePreview::GetScene() const {
   return m_Scene;
}


void
ScenePreview::SetScene(Scene scene) {
   m_Scene = std::move(scene);
   Frame();
   if (m_Renderer) {
      m_Renderer->ReleaseAssets();
   }
}


void
ScenePreview::Frame() {
   m_IsFramingRequested = true;
}


void
ScenePreview::SetExposure(const float ev100) {
   m_Ev100 = ev100;
}


void
ScenePreview::SetGridAvailable(const bool isAvailable) {
   m_IsGridAvailable = isAvailable;
}


std::optional<ScenePreview::View>
ScenePreview::BeginDraw(const ImVec2 previewSize) {
   const ScopedStyle padding(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
   if (!ImGui::BeginChild("ScenePreview", previewSize, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
      ImGui::EndChild();
      return std::nullopt;
   }
   const ImVec2 size = ImGui::GetContentRegionAvail();
   if (size.x < 1.0f || size.y < 1.0f) {
      ImGui::EndChild();
      return std::nullopt;
   }
   if (!m_Renderer) {
      m_Renderer = std::make_unique<SceneRenderer>(m_Device, m_Assets, SceneRendererSettings{.colorFormat = ViewportPanel::ColorFormat, .depthFormat = ViewportPanel::DepthFormat, .framesInFlight = m_FramesInFlight});
   }

   // As in the viewport: one texel per pixel, the image placed for Render to fill.
   const ImVec2 framebufferScale = ImGui::GetIO().DisplayFramebufferScale;
   const auto width = static_cast<uint32_t>(std::lround(size.x * framebufferScale.x));
   const auto height = static_cast<uint32_t>(std::lround(size.y * framebufferScale.y));
   if (width != m_ColorTexture.GetWidth() || height != m_ColorTexture.GetHeight()) {
      Resize(width, height);
   }

   const ImVec2 position = ImGui::GetCursorScreenPos();
   ImGui::GetWindowDrawList()->AddImage(m_Image.GetId(), position, {position.x + size.x, position.y + size.y});
   m_IsImagePlaced = true;
   m_Position = position;
   m_Size = size;

   const rtm::matrix4x4f viewMatrix = m_Camera.GetViewMatrix();
   const rtm::matrix4x4f projection = CreatePerspectiveMatrix(m_Camera.GetVerticalFov(), size.x / size.y, m_NearDistance);
   return View{.position = position, .size = size, .viewMatrix = viewMatrix, .projection = projection, .viewProjection = rtm::matrix_mul(viewMatrix, projection)};
}


void
ScenePreview::EndDraw(const bool isMouseTaken, const std::function<void()>& drawTools, const std::function<void()>& drawToggles) {
   const ImVec2 position = m_Position;
   ImGui::SetCursorScreenPos(position);
   // As in the viewport: while the editor's handles have the mouse, the camera's button is left
   // out, so that a click there reaches the handles alone.
   bool isHovered = false;
   bool isActive = false;
   if (isMouseTaken) {
      ImGui::Dummy(m_Size);
   } else {
      ImGui::InvisibleButton("##Camera", m_Size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
      isHovered = ImGui::IsItemHovered();
      isActive = ImGui::IsItemActive();
   }
   const ImGuiIO& io = ImGui::GetIO();
   m_Camera.Update({
      .deltaX = isActive ? io.MouseDelta.x : 0.0f,
      .deltaY = isActive ? io.MouseDelta.y : 0.0f,
      .scroll = isHovered ? io.MouseWheel : 0.0f,
      .isOrbiting = isActive && ImGui::IsMouseDown(ImGuiMouseButton_Left),
      .isPanning = isActive && ImGui::IsMouseDown(ImGuiMouseButton_Middle),
      .deltaTime = io.DeltaTime,
      .viewportHeight = m_Size.y,
   });

   DrawSettings(drawTools, drawToggles);
   ImGui::EndChild();
}


// Settings, floating over the top-left corner, as the viewport's. The styles are scoped to this
// function, so that they are popped before EndDraw ends the preview's child window.
void
ScenePreview::DrawSettings(const std::function<void()>& drawTools, const std::function<void()>& drawToggles) {
   ImGui::SetCursorScreenPos({m_Position.x + 8_lp, m_Position.y + 8_lp});
   const ScopedColor background(ImGuiCol_ChildBg, Theme::WithAlpha(Theme::Background0, 0.75f));
   const ScopedStyle overlayPadding(ImGuiStyleVar_WindowPadding, ImVec2(6_lp, 4_lp));
   const ScopedStyle rounding(ImGuiStyleVar_ChildRounding, 4_lp);
   if (ImGui::BeginChild("##Overlay", {0.0f, 0.0f}, ImGuiChildFlags_AutoResizeX | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar)) {
      const float buttonSpacing = 2_lp;
      const float groupSpacing = 12_lp;
      if (drawTools) {
         drawTools();
         ImGui::SameLine(0.0f, groupSpacing);
      }
      if (Widgets::IconButton("##Frame", DuotoneIcons::FrameCorners, "Frame: point the camera at the whole of what is shown.")) {
         Frame();
      }
      ImGui::SameLine(0.0f, groupSpacing);
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted(PKZL_ICON_APERTURE);
      ImGui::SameLine(0.0f, buttonSpacing);
      ImGui::SetNextItemWidth(70_lp);
      Widgets::FloatValue("##Ev100", m_Ev100, {.speed = 0.05f, .min = -6.0f, .max = 24.0f, .format = "EV %.1f"});
      ImGui::SetItemTooltip("Exposure: the camera's exposure value at ISO 100. Higher lets in less light, so the image is darker.");
      if (m_IsGridAvailable) {
         ImGui::SameLine(0.0f, groupSpacing);
         if (Widgets::IconButton("##Grid", DuotoneIcons::GridFour, "Grid: draw the ground's grid, as in the viewport: one line a metre, the X and Z axes in their colors.", m_IsGridVisible)) {
            m_IsGridVisible = !m_IsGridVisible;
         }
      }
      if (drawToggles) {
         ImGui::SameLine(0.0f, m_IsGridAvailable ? buttonSpacing : groupSpacing);
         drawToggles();
      }
   }
   ImGui::EndChild();
}


void
ScenePreview::Render(CommandList& commandList, const uint32_t inFlightIndex, const Overlays& overlays) {
   PKZL_PROFILE_FUNCTION();
   if (!m_IsImagePlaced || !m_Renderer) {
      return;
   }
   m_IsImagePlaced = false;

   // As the viewport renders the scene (see ViewportPanel::RenderScene). The assets are asked for
   // every frame, as the editor asks for its scene's, so that what was recompiled or replaced is
   // loaded again.
   m_Renderer->LoadAssets(m_Scene);
   // Here rather than when the image is placed, because the bounds are known only once the meshes
   // are on the GPU: a scene is framed the first time it is seen.
   if (m_IsFramingRequested) {
      FrameCamera();
   }
   commandList.TransitionTexture(m_ColorTexture, m_AreTexturesNew ? TextureState::Undefined : TextureState::ShaderResource, TextureState::ColorAttachment);
   commandList.TransitionTexture(m_DepthTexture, m_AreTexturesNew ? TextureState::Undefined : TextureState::DepthAttachment, TextureState::DepthAttachment);
   m_AreTexturesNew = false;
   m_Renderer->BeginFrame(m_Scene, commandList, inFlightIndex);
   SceneView view = GetSceneView();
   view.debugLines = overlays.lines;
   view.isSkeletonViewEnabled = overlays.areSkeletonsVisible;
   m_Renderer->Render(m_Scene, view, commandList, m_ColorTexture.GetRenderTarget(), m_DepthTexture.GetRenderTarget());
   if (m_IsGridAvailable && m_IsGridVisible) {
      // A barrier between the scene writing depth and the grid testing it.
      commandList.TransitionTexture(m_DepthTexture, TextureState::DepthAttachment, TextureState::DepthAttachment);
      m_Grid.Render(view, commandList, m_ColorTexture.GetRenderTarget(), m_DepthTexture.GetRenderTarget(), ViewportGrid::GetThemeColors(), overlays.gridPlacement);
   }
   commandList.TransitionTexture(m_ColorTexture, TextureState::ColorAttachment, TextureState::ShaderResource);
}


void
ScenePreview::InvalidateAssets(const std::span<const AssetId> ids) {
   if (m_Renderer) {
      m_Renderer->InvalidateAssets(ids);
   }
}


void
ScenePreview::ReplaceMaterial(const AssetId id, const MaterialAsset& material) {
   if (m_Renderer) {
      m_Renderer->ReplaceMaterial(id, material);
   }
}


// FrameSphere fits the scene to the view's height. In a preview narrower than it is tall, the width
// is the tighter fit, so the scene is framed as if it were larger by the difference. (The fit is
// through the tangents of the half angles; scaling the radius by the aspect ratio is close enough,
// given the margin FrameSphere leaves.)
void
ScenePreview::FrameCamera() {
   const std::optional<BoundingBox> bounds = m_Renderer->ComputeBounds(m_Scene);
   if (!bounds) {
      return;
   }
   m_IsFramingRequested = false;
   const rtm::vector4f center = rtm::vector_mul(rtm::vector_add(bounds->min, bounds->max), 0.5f);
   const float radius = std::max(0.5f * static_cast<float>(rtm::vector_length3(rtm::vector_sub(bounds->max, bounds->min))), 1e-3f);
   m_Camera.FrameSphere(center, radius / std::min(m_Size.x / m_Size.y, 1.0f));
   m_NearDistance = radius * 1e-3f;
}


void
ScenePreview::Resize(const uint32_t width, const uint32_t height) {
   // As the viewport: the old textures may be in use by frames in flight.
   m_Device.WaitIdle();
   m_ColorTexture = Texture(m_Device, {.width = width, .height = height, .format = ViewportPanel::ColorFormat, .usage = TextureUsage::ColorAttachment | TextureUsage::ShaderResource});
   m_DepthTexture = Texture(m_Device, {.width = width, .height = height, .format = ViewportPanel::DepthFormat, .usage = TextureUsage::DepthAttachment});
   m_Image.SetTexture(m_ColorTexture);
   m_AreTexturesNew = true;
}


SceneView
ScenePreview::GetSceneView() const {
   return {
      .viewMatrix = m_Camera.GetViewMatrix(),
      .position = m_Camera.GetPosition(),
      .forward = m_Camera.GetForward(),
      .verticalFov = m_Camera.GetVerticalFov(),
      .nearDistance = m_NearDistance,
      .ev100 = m_Ev100,
   };
}

}
