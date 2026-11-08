#pragma once

#include "Pikzel/Asset/ModelData.h"
#include "Pikzel/Renderer/Format.h"
#include "Pikzel/Renderer/Texture.h"
#include "PikzelEd/EditorCamera.h"
#include "PikzelEd/ImGui/ImGuiRenderer.h"
#include "PikzelEd/Panels/Panel.h"
#include "PikzelEd/TransformGizmo.h"

#include <cstdint>

namespace Pikzel {

class CommandList;
class GraphicsDevice;
class SceneRenderer;

// Shows the scene, seen through the editor camera, in a panel of its own.
//
// The scene is rendered off screen, into a texture the size of the panel, and the panel draws
// that texture as an image. This is how editors put a 3D view inside a 2D layout: the scene
// renderer neither knows nor cares that its output ends up inside a window.
//
// Each frame has two steps, because ImGui decides layout while the UI is being built, but GPU
// work is recorded only once a frame has begun:
//  1. OnImGui, while the UI is built: works out the panel's size (recreating the textures if
//     it changed), places the image, draws the transform gizmo over the selected entity, and
//     handles camera input;
//  2. Render, in the frame: renders the scene into the texture, ready for ImGui to sample.
//
// The image texture moves between two states (see TextureState). The scene renderer draws
// into it as a ColorAttachment, then it is transitioned to ShaderResource for ImGui to sample
// later in the same frame. The barriers order those uses on the GPU, and also order this
// frame's rendering after the previous frame's sampling, so one texture serves every frame in
// flight.
class ViewportPanel final : public Panel {
public:
   // The formats of the viewport's color and depth textures, which the SceneRenderer must be
   // made for. sRGB, like the swap chain: the scene renderer outputs linear colors.
   static constexpr Format ColorFormat = Format::RGBA8Srgb;
   static constexpr Format DepthFormat = Format::D32Float;

   ViewportPanel(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, SceneRenderer& sceneRenderer);

   // Records rendering the scene into the viewport's image, if the panel was drawn this frame.
   // WorldTransforms must be up to date.
   void Render(const Scene& scene, CommandList& commandList, uint32_t inFlightIndex);

   // Points the camera at a box, so that it fills the view.
   void FrameBounds(const BoundingBox& bounds);

   float GetEv100() const;
   void SetEv100(float ev100);

protected:
   void OnImGui(EditorContext& context) override;

private:
   void Resize(uint32_t width, uint32_t height);
   void HandleGizmoShortcuts();
   void DrawOverlay();

   GraphicsDevice& m_Device;
   SceneRenderer& m_SceneRenderer;

   Texture m_ColorTexture;
   Texture m_DepthTexture;
   ImGuiImage m_Image;
   // The textures have just been created, and hold nothing: their first transition comes
   // from the Undefined state.
   bool m_AreTexturesNew = true;
   // Whether OnImGui placed the image this frame. A hidden panel's scene is not rendered.
   bool m_IsImagePlaced = false;

   EditorCamera m_Camera;
   // Whether the camera was being moved by a drag that started in the viewport, as of the end
   // of the last frame. While it is, the gizmo ignores the mouse.
   bool m_IsCameraMoving = false;
   TransformGizmo m_Gizmo;
   float m_NearDistance = 0.01f;
   float m_Ev100 = 15.0f;
   bool m_IsCascadeViewEnabled = false;
};

}
