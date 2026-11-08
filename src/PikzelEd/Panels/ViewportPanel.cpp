#include "PikzelEd/Panels/ViewportPanel.h"
#include "Pikzel/Renderer/Camera.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/SceneRenderer.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/UI/LogicalPixels.h"
#include "PikzelEd/UI/Scoped.h"
#include "PikzelEd/UI/Theme.h"

#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>

namespace Pikzel {

namespace {

// The textures start small; the first frame resizes them to the panel.
constexpr uint32_t s_InitialSize = 64;


Texture CreateColorTexture(GraphicsDevice& device, const uint32_t width, const uint32_t height) {
   return Texture(device, {.width = width, .height = height, .format = ViewportPanel::ColorFormat, .usage = TextureUsage::ColorAttachment | TextureUsage::ShaderResource});
}


Texture CreateDepthTexture(GraphicsDevice& device, const uint32_t width, const uint32_t height) {
   return Texture(device, {.width = width, .height = height, .format = ViewportPanel::DepthFormat, .usage = TextureUsage::DepthAttachment});
}

}


ViewportPanel::ViewportPanel(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, SceneRenderer& sceneRenderer)
: Panel("Viewport", ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse, false), m_Device(device), m_SceneRenderer(sceneRenderer), m_ColorTexture(CreateColorTexture(device, s_InitialSize, s_InitialSize)), m_DepthTexture(CreateDepthTexture(device, s_InitialSize, s_InitialSize)), m_Image(imGuiRenderer, m_ColorTexture) {}


void ViewportPanel::Render(const Scene& scene, CommandList& commandList, const uint32_t inFlightIndex) {
   if (!m_IsImagePlaced) {
      return;
   }
   m_IsImagePlaced = false;

   // Depth goes from DepthAttachment to DepthAttachment: no change of layout, but the barrier
   // makes this frame's depth writes wait for the previous frame's.
   commandList.TransitionTexture(m_ColorTexture, m_AreTexturesNew ? TextureState::Undefined : TextureState::ShaderResource, TextureState::ColorAttachment);
   commandList.TransitionTexture(m_DepthTexture, m_AreTexturesNew ? TextureState::Undefined : TextureState::DepthAttachment, TextureState::DepthAttachment);
   m_AreTexturesNew = false;

   m_SceneRenderer.Render(
      scene,
      {
         .viewMatrix = m_Camera.GetViewMatrix(),
         .position = m_Camera.GetPosition(),
         .forward = m_Camera.GetForward(),
         .verticalFov = m_Camera.GetVerticalFov(),
         .nearDistance = m_NearDistance,
         .ev100 = m_Ev100,
         .isCascadeViewEnabled = m_IsCascadeViewEnabled,
      },
      commandList,
      m_ColorTexture.GetRenderTarget(),
      m_DepthTexture.GetRenderTarget(),
      inFlightIndex
   );

   commandList.TransitionTexture(m_ColorTexture, TextureState::ColorAttachment, TextureState::ShaderResource);
}


void ViewportPanel::FrameBounds(const BoundingBox& bounds) {
   const rtm::vector4f center = rtm::vector_mul(rtm::vector_add(bounds.min, bounds.max), 0.5f);
   const float radius = std::max(0.5f * static_cast<float>(rtm::vector_length3(rtm::vector_sub(bounds.max, bounds.min))), 1e-3f);
   m_Camera.FrameSphere(center, radius);
   // With reversed-Z and an infinite far plane, the near plane can be very close without
   // hurting depth precision much. Scaling it with the scene keeps tiny and huge scenes alike
   // usable.
   m_NearDistance = radius * 1e-3f;
}


float ViewportPanel::GetEv100() const {
   return m_Ev100;
}


void ViewportPanel::SetEv100(const float ev100) {
   m_Ev100 = ev100;
}


void ViewportPanel::OnImGui(EditorContext& context) {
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

   const ImVec2 position = ImGui::GetCursorScreenPos();
   ImGui::GetWindowDrawList()->AddImage(m_Image.GetId(), position, {position.x + size.x, position.y + size.y});
   m_IsImagePlaced = true;

   // The gizmo is drawn over the image, with the projection the scene is rendered with, so its
   // handles sit exactly on the entity.
   HandleGizmoShortcuts();
   const bool hasSelection = context.scene.IsValid(context.selection);
   if (hasSelection) {
      const rtm::matrix4x4f projection = CreatePerspectiveMatrix(m_Camera.GetVerticalFov(), size.x / size.y, m_NearDistance);
      m_Gizmo.SetSnapping(ImGui::GetIO().KeyCtrl);
      m_Gizmo.Draw(context.scene, context.selection, m_Camera.GetViewMatrix(), projection, position, size, !m_IsCameraMoving);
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
   const bool isGizmoUnderMouse = hasSelection && !m_IsCameraMoving && TransformGizmo::IsOver();
   bool isHovered = false;
   bool isActive = false;
   if (isGizmoUnderMouse) {
      isHovered = ImGui::IsWindowHovered();
      ImGui::Dummy(size);
   } else {
      ImGui::InvisibleButton("##Viewport", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
      isHovered = ImGui::IsItemHovered();
      isActive = ImGui::IsItemActive();
   }
   m_IsCameraMoving = isActive;

   // Left drag orbits, middle drag pans, and the wheel zooms. Holding the right button flies:
   // the mouse looks around, WASD moves, Q and E go down and up, Shift goes faster, and the
   // wheel sets the speed. The keys only count while the right button is held, so they stay
   // free for other uses.
   const ImGuiIO& io = ImGui::GetIO();
   const bool isFlying = isActive && ImGui::IsMouseDown(ImGuiMouseButton_Right);
   const auto axis = [isFlying](const ImGuiKey negative, const ImGuiKey positive) {
      if (!isFlying) {
         return 0.0f;
      }
      return (ImGui::IsKeyDown(positive) ? 1.0f : 0.0f) - (ImGui::IsKeyDown(negative) ? 1.0f : 0.0f);
   };
   m_Camera.Update({
      .deltaX = isActive ? io.MouseDelta.x : 0.0f,
      .deltaY = isActive ? io.MouseDelta.y : 0.0f,
      .scroll = isHovered || isFlying ? io.MouseWheel : 0.0f,
      .isOrbiting = isActive && !isFlying && ImGui::IsMouseDown(ImGuiMouseButton_Left),
      .isPanning = isActive && !isFlying && ImGui::IsMouseDown(ImGuiMouseButton_Middle),
      .isFlying = isFlying,
      .moveRight = axis(ImGuiKey_A, ImGuiKey_D),
      .moveUp = axis(ImGuiKey_Q, ImGuiKey_E),
      .moveForward = axis(ImGuiKey_S, ImGuiKey_W),
      .isMovingFast = isFlying && io.KeyShift,
      .deltaTime = io.DeltaTime,
      .viewportHeight = size.y,
   });

   ImGui::SetCursorScreenPos({position.x + 8_lp, position.y + 8_lp});
   DrawOverlay();
}


void ViewportPanel::Resize(const uint32_t width, const uint32_t height) {
   // The old textures may still be in use by frames in flight, so the GPU is drained before
   // they are destroyed. That stalls the CPU, but only while the panel is being resized. A
   // queue of resources to destroy once their frames complete would avoid the stall, at the
   // cost of more machinery than the editor needs yet.
   m_Device.WaitIdle();
   m_ColorTexture = CreateColorTexture(m_Device, width, height);
   m_DepthTexture = CreateDepthTexture(m_Device, width, height);
   m_Image.SetTexture(m_ColorTexture);
   m_AreTexturesNew = true;
}


// W, E and R pick the gizmo's operation, as in most 3D editors, while the viewport is hovered
// or focused. They are left alone while the right button is held, when W and E fly the camera,
// with Ctrl held, and while text is being typed anywhere.
void ViewportPanel::HandleGizmoShortcuts() {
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
}


// Viewport settings, floating over the top-left corner of the image. It is a child window,
// so that it takes the mouse ahead of the viewport underneath.
void ViewportPanel::DrawOverlay() {
   const ScopedColor background(ImGuiCol_ChildBg, Theme::WithAlpha(Theme::Background0, 0.75f));
   const ScopedStyle padding(ImGuiStyleVar_WindowPadding, ImVec2(6_lp, 4_lp));
   const ScopedStyle rounding(ImGuiStyleVar_ChildRounding, 4_lp);
   if (ImGui::BeginChild("##Overlay", {0.0f, 0.0f}, ImGuiChildFlags_AutoResizeX | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar)) {
      // The gizmo's operation, as three buttons with the current one highlighted, and the
      // space its handles follow.
      const auto operationButton = [this](const char* label, const TransformGizmo::Operation operation, const char* tooltip) {
         const bool isCurrent = m_Gizmo.GetOperation() == operation;
         const ScopedColor color(ImGuiCol_Button, isCurrent ? Theme::Accent : Theme::Background3);
         if (ImGui::Button(label)) {
            m_Gizmo.SetOperation(operation);
         }
         ImGui::SetItemTooltip("%s", tooltip);
         ImGui::SameLine(0.0f, 2_lp);
      };
      operationButton("Move", TransformGizmo::Operation::Translate, "Move the selection (W). Hold Ctrl to snap.");
      operationButton("Rotate", TransformGizmo::Operation::Rotate, "Rotate the selection (E). Hold Ctrl to snap.");
      operationButton("Scale", TransformGizmo::Operation::Scale, "Scale the selection (R). Hold Ctrl to snap.");

      ImGui::SameLine();
      {
         const bool isLocal = m_Gizmo.GetSpace() == TransformGizmo::Space::Local;
         const ScopedDisabled disabled(m_Gizmo.GetOperation() == TransformGizmo::Operation::Scale);
         if (ImGui::Button(isLocal ? "Local" : "World")) {
            m_Gizmo.SetSpace(isLocal ? TransformGizmo::Space::World : TransformGizmo::Space::Local);
         }
         ImGui::SetItemTooltip("Whether the handles follow the world's axes or the selection's own. Scaling always uses the selection's own.");
      }

      ImGui::SameLine();
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted("EV100");
      ImGui::SameLine();
      ImGui::SetNextItemWidth(60_lp);
      ImGui::DragFloat("##Ev100", &m_Ev100, 0.05f, -6.0f, 24.0f, "%.1f");
      ImGui::SetItemTooltip("Exposure value at ISO 100. Higher is darker.");

      ImGui::SameLine();
      ImGui::Checkbox("Cascades", &m_IsCascadeViewEnabled);
      ImGui::SetItemTooltip("Tint each shadow cascade a different color.");

      ImGui::SameLine();
      const ScopedColor muted(ImGuiCol_Text, Theme::TextMuted);
      ImGui::AlignTextToFramePadding();
      ImGui::Text("%.1f ms", static_cast<double>(1000.0f / ImGui::GetIO().Framerate));
   }
   ImGui::EndChild();
}

}
