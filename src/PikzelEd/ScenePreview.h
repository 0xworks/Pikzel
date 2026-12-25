#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Renderer/DebugLine.h"
#include "Pikzel/Renderer/Texture.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/EditorCamera.h"
#include "PikzelEd/ViewportGrid.h"
#include "PikzelImGui/ImGuiRenderer.h"

#include <imgui.h>

#include <rtm/matrix3x4f.h>
#include <rtm/types.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>

namespace Pikzel {

class AssetManager;
class CommandList;
class GraphicsDevice;
class SceneRenderer;
struct MaterialAsset;
struct SceneView;

// A small 3D view of a private Scene inside a panel that shows one asset: the material and ragdoll
// editors, the clip viewer and the asset viewer. An editor shows the asset here as it is being
// edited, before the edits are applied. The scene viewport shows only applied assets, so unapplied
// edits are seen here and nowhere else.
//
// It is the viewport in miniature: a Scene drawn by a SceneRenderer of its own into an image the
// panel shows, the viewport's camera controls (left drag orbits, middle drag pans, the wheel
// zooms), its ground grid, and lines drawn over the scene for what has no geometry of its own.
//
// Each frame has the viewport's two steps (see ViewportPanel): the image is placed while the UI
// is built, and rendered into once the frame has begun. Placing it is split in two, so that the
// editor can draw its own handles over the image, and claim the mouse for them, before the
// camera takes it:
//
//    if (const auto view = preview.BeginDraw(size)) {
//       // draw handles over the image, with view->viewProjection ...
//       preview.EndDraw(isMouseOverHandle);
//    }
//    ...
//    preview.Render(commandList, inFlightIndex, {.lines = lines});
//
// A SceneRenderer keeps per-frame state (its frame constants, the frame's skinned vertices, its
// shadow maps), so it can render only one view of one scene per frame. A renderer for each preview
// is the simplest way to show another scene. It costs a second copy of the previewed asset's GPU
// resources, and of the shadow maps, which an editor can afford. It is made the first time the
// preview is drawn, so a panel that is never opened never makes one.
class ScenePreview {
public:
   // Where the image was placed this frame, and what it was seen through, for drawing over it.
   struct View {
      ImVec2 position;
      ImVec2 size;
      rtm::matrix4x4f viewMatrix;
      rtm::matrix4x4f projection;
      rtm::matrix4x4f viewProjection;

      // Where a world space point lands on the image, as the renderer projects it. Nothing for a
      // point behind the camera.
      std::optional<ImVec2> Project(const rtm::vector4f& point) const;
   };

   // What Render draws over the scene this frame, and where it puts the grid.
   struct Overlays {
      std::span<const DebugLine> lines;
      // Draw the scene's skeletons (see SceneView::isSkeletonViewEnabled).
      bool areSkeletonsVisible = false;
      // Where the grid lies (see ViewportGrid::Render).
      rtm::matrix3x4f gridPlacement = rtm::matrix_identity();
   };

   // framesInFlight is the swap chain's (SwapChain::GetFramesInFlight).
   ScenePreview(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, AssetManager& assets, uint32_t framesInFlight);
   ~ScenePreview();

   ScenePreview(const ScenePreview&) = delete;
   ScenePreview& operator=(const ScenePreview&) = delete;

   // The scene shown, which may be changed in place: the camera stays where it is, and the renderer
   // keeps its copies of the assets.
   Scene& GetScene();
   const Scene& GetScene() const;
   // Shows another scene, for another asset: frames the camera on it, and lets go of the GPU copies
   // of the last one's assets, which would otherwise pile up as assets are looked at.
   void SetScene(Scene scene);

   // Points the camera at the whole of the scene, the next time it is rendered.
   void Frame();
   // The camera's exposure value at ISO 100, which the user can change. GetPreviewEv100 to begin with.
   void SetExposure(float ev100);
   // Whether there is a ground grid, and a button to show and hide it, as there is to begin with. For
   // what does not stand on the ground, there is not.
   void SetGridAvailable(bool isAvailable);

   // Places the image, size in ImGui's display units, at the cursor, inside a child window of its
   // own. Returns where it went, or nothing if there is no room, in which case EndDraw must not be
   // called.
   std::optional<View> BeginDraw(ImVec2 size);
   // Lets the camera have the mouse, unless isMouseTaken (a handle the editor drew is under it),
   // and draws the preview's settings over the top-left corner. The panel's own buttons, if it has
   // any, go either side of them: drawTools before, for what is done to the asset, and drawToggles
   // after, beside the grid's, for how it is shown.
   void EndDraw(bool isMouseTaken, const std::function<void()>& drawTools = {}, const std::function<void()>& drawToggles = {});

   // Records rendering the scene into the image, with overlays over it, if the image was placed
   // this frame.
   void Render(CommandList& commandList, uint32_t inFlightIndex, const Overlays& overlays);

   // Forgets the renderer's copies of recompiled assets. Call AssetManager::Invalidate first.
   void InvalidateAssets(std::span<const AssetId> ids);
   // Updates the renderer's copy of a material, if it has one, to show an edit to it (see
   // SceneRenderer::ReplaceMaterial). Give the asset manager the same material first.
   void ReplaceMaterial(AssetId id, const MaterialAsset& material);

private:
   void DrawSettings(const std::function<void()>& drawTools, const std::function<void()>& drawToggles);
   void FrameCamera();
   void Resize(uint32_t width, uint32_t height);
   SceneView GetSceneView() const;

   GraphicsDevice& m_Device;
   AssetManager& m_Assets;
   uint32_t m_FramesInFlight = 0;

   Scene m_Scene;
   std::unique_ptr<SceneRenderer> m_Renderer;
   Texture m_ColorTexture;
   Texture m_DepthTexture;
   ImGuiImage m_Image;
   ViewportGrid m_Grid;
   EditorCamera m_Camera;
   // Where BeginDraw placed the image, in display units, for EndDraw and Render.
   ImVec2 m_Position = {0.0f, 0.0f};
   ImVec2 m_Size = {0.0f, 0.0f};
   bool m_AreTexturesNew = true;
   bool m_IsImagePlaced = false;
   bool m_IsFramingRequested = true;
   float m_NearDistance = 0.01f;
   float m_Ev100 = 15.0f;
   bool m_IsGridAvailable = true;
   bool m_IsGridVisible = true;
};

}
