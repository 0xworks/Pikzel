#pragma once

#include "Pikzel/Asset/ModelData.h"
#include "Pikzel/Renderer/AutoExposure.h"
#include "Pikzel/Renderer/Buffer.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/DebugLine.h"
#include "Pikzel/Renderer/Format.h"
#include "Pikzel/Renderer/Texture.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/UI/UiContext.h"
#include "PikzelEd/EditorCamera.h"
#include "PikzelEd/EntityIcons.h"
#include "PikzelEd/EntitySelection.h"
#include "PikzelEd/Panels/Panel.h"
#include "PikzelEd/SelectionOutline.h"
#include "PikzelEd/TransformGizmo.h"
#include "PikzelEd/UndoHistory.h"
#include "PikzelEd/ViewportGrid.h"
#include "PikzelImGui/ImGuiRenderer.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Pikzel {

class CameraSystem;
class GraphicsDevice;
class JiggleSystem;
class SceneRenderer;
class Toasts;
class UiDrawList;
class UiRenderer;
struct SceneView;

// The editor camera's exposure, as set in the viewport's toolbar (see Renderer/Exposure.h and
// Renderer/AutoExposure.h). The editor remembers it from one run to the next.
struct ViewportExposure {
   // Used when isAutomatic is off.
   float ev100 = 15.0f;
   bool isAutomatic = false;
   // Stops added to the measured exposure when isAutomatic is on.
   float compensation = 0.0f;

   bool operator==(const ViewportExposure&) const = default;
};

// The rest of how the viewport's image is made, as set in its toolbar, with SceneView's defaults (see
// Renderer/SceneView.h). These apply through either camera, except bloomStrength: a game camera has
// its own. The editor remembers them from one run to the next.
struct ViewportImageSettings {
   // Off shows the image without bloom.
   bool isBloomEnabled = true;
   // From 0 to 1.
   float bloomStrength = 0.04f;
   bool isAmbientOcclusionEnabled = true;
   // In metres.
   float ambientOcclusionRadius = 0.75f;
   // From 0 to 1.
   float ambientOcclusionStrength = 1.0f;
   // Samples per pixel: 1, 2, 4 or 8.
   uint32_t sampleCount = 4;

   bool operator==(const ViewportImageSettings&) const = default;
};

// What the viewport draws over the scene to work on it with, as set in its toolbar. The editor
// remembers these too.
struct ViewportToolSettings {
   bool isGridVisible = true;
   // The icons of entities without meshes.
   bool areIconsVisible = true;
   TransformGizmo::Operation gizmoOperation = TransformGizmo::Operation::Translate;
   TransformGizmo::Space gizmoSpace = TransformGizmo::Space::World;

   bool operator==(const ViewportToolSettings&) const = default;
};

// Shows the scene, seen through the editor camera, in a panel of its own.
//
// While the scene plays, it is seen through the game's camera instead: the scene's active
// Camera entity (see CameraSystem), as the game will show it. The toolbar can switch back to
// the editor camera, to look around a scene mid-play. When the editor camera is in use, every
// Camera entity's frustum is drawn, so that cameras, which have no mesh, can be seen and placed,
// and a selected camera's view is shown in an inset in the corner (see "Camera preview" below).
//
// The scene is rendered off screen, into a texture the size of the panel, and the panel draws
// that texture as an image. This is how editors put a 3D view inside a 2D layout: the scene
// renderer neither knows nor cares that its output ends up inside a window.
//
// Each frame has two steps, because ImGui decides layout while the UI is being built, but GPU
// work is recorded only once a frame has begun:
//  1. OnImGui, while the UI is built: works out the panel's size (recreating the textures if
//     it changed), places the image, draws the transform gizmo over the active entity, and
//     handles camera input;
//  2. Render, in the frame: renders the scene into the texture, draws the ground grid (see
//     ViewportGrid), outlines the selection (see SelectionOutline), and leaves the texture
//     ready for ImGui to sample.
//
// The image texture moves between two states (see TextureState). The scene renderer draws
// into it as a ColorAttachment, then it is transitioned to ShaderResource for ImGui to sample
// later in the same frame. The barriers order those uses on the GPU, and also order this
// frame's rendering after the previous frame's sampling, so one texture serves every frame in
// flight.
//
// Picking
// -------
// Clicking the viewport selects the entity under the mouse; Ctrl+click adds it to the selection, or
// takes it out. Shift+left drag selects every entity visible in a box, and Ctrl+Shift+left drag adds
// them. A click is a box of one pixel, so both work the same way: the scene renderer draws entity ids
// into an integer texture (SceneRenderer::RenderEntityIds), only inside the box, and those pixels
// are copied into a buffer the CPU can read. The CPU cannot read it at once: the GPU runs a frame or
// two behind. Each pick has a buffer of its own, which is read when its frame's in-flight slot comes
// round again, by which time the swap chain has waited for the GPU to finish that frame. The
// selection therefore changes a couple of frames after the click, which is not noticeable, and
// nothing ever waits for the GPU.
//
// The alternative, casting a ray from the mouse against every mesh's triangles on the CPU,
// needs a CPU copy of all geometry (and an acceleration structure to be fast), and must
// repeat whatever the GPU does to vertices, such as skinning once there is animation. The id
// pass sees exactly what was drawn, cut-out holes included, for the cost of one extra pass
// on the frames that need it.
//
// Icons
// -----
// Lights, cameras and other entities that draw no mesh leave the id pass nothing to find, so each
// has an icon drawn over the image (see EntityIcons.h). Nothing hides an icon, so a click on one
// picks its entity whatever is in front of it or behind it, and a box picks the icons it touches as
// well as the ids it finds. The gizmo's handles and the colliders' dots are drawn over the icons, and
// take a click ahead of them.
//
// Camera preview
// --------------
// While a Camera entity is the active one (and the scene is not being seen through the game camera),
// the panel renders the scene a second time, through that camera, into a texture a quarter of
// the panel's size, and draws it in the bottom-right corner. It has the panel's aspect ratio,
// which is what the camera would show in a game window of the panel's shape. The second view
// is a second SceneRenderer::Render in the same frame, which the renderer allows: each view
// gets constants of its own (see "Several views per frame" in SceneRenderer.h).
//
// Jiggle colliders
// ----------------
// With the IK view on, the active character's jiggle colliders (see JiggleBones) each have a
// dot at their middle. Clicking one hands the gizmo to that collider, in place of the entity's
// Transform, until the dot is clicked again, Esc is pressed, or something else is picked (see
// TransformGizmo::DrawCollider). Colliders are placed on joints, which the scene does not hold as
// entities, so they cannot be picked by the id pass: their joints' world transforms come from the
// last jiggle update (JiggleSystem::Inspect), and the dots are drawn and hit-tested over the image
// with ImGui, as the gizmo is.
// The game's UI, which a viewport showing the game's camera draws over the scene, as the game would.
struct ViewportGameUi {
   UiRenderer& renderer;
   const UiDrawList& drawList;
};

class ViewportPanel final : public Panel {
public:
   // The formats of the viewport's color and depth textures, which the SceneRenderer must be
   // made for. sRGB, like the swap chain: the scene renderer outputs linear colors.
   static constexpr Format ColorFormat = Format::RGBA8Srgb;
   static constexpr Format DepthFormat = Format::D32Float;

   // framesInFlight is the swap chain's (SwapChain::GetFramesInFlight).
   // cameras decides which camera a playing scene is seen through, and jiggle where jiggle
   // colliders' joints are; both must outlive the panel.
   ViewportPanel(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, SceneRenderer& sceneRenderer, const CameraSystem& cameras, const JiggleSystem& jiggle, uint32_t framesInFlight);

   // Records rendering the scene into the viewport's image, if the panel was drawn this frame,
   // and the entity id pass if there was a click to pick from. Reads back the result of a
   // pick made when inFlightIndex was last used. WorldTransforms must be up to date.
   // debugLines are drawn over the scene (see SceneView::debugLines), and gameUi over that, if
   // there is one and the viewport is showing the game's camera.
   void RenderScene(const Scene& scene, std::span<const DebugLine> debugLines, CommandList& commandList, uint32_t inFlightIndex, const ViewportGameUi* gameUi = nullptr);

   // The size of the viewport's image, in pixels, as of the last OnImGui: the size of the view the
   // game is drawn in, which its UI is laid out for.
   std::pair<uint32_t, uint32_t> GetImageSize() const;
   // Where the image is in the window, in the cursor's coordinates, as of the last OnImGui: where
   // the game's UI is, for the pointer. Has a pointer; the editor decides whether the game may use
   // it.
   UiViewport GetUiViewport() const;

   // Whether the toolbar's IK toggle is on, for the editor to give Render the IK chains to draw.
   bool IsIKViewEnabled() const;
   // Whether the toolbar's physics toggle is on, for the editor to give Render the colliders to
   // draw.
   bool IsPhysicsViewEnabled() const;
   // Whether the toolbar's AI toggle is on, for the editor to give Render what the scene's AI sees
   // and where it is going.
   bool IsAiViewEnabled() const;
   // Whether the toolbar's scripts toggle is on, for the editor to give Render the lines scripts
   // drew (see ScriptSystem::GetDebugLines).
   bool IsScriptViewEnabled() const;

   // The view the scene is rendered with: the game camera's (see IsViewingGameCamera), or the
   // editor camera's, with the toolbar's rendering options. As of the last OnImGui.
   SceneView GetSceneView(const Scene& scene) const;

   // GetSceneView for rendering a single picture elsewhere, such as the project's thumbnail, as
   // bright as the panel shows it. One frame cannot measure its own exposure (see
   // Renderer/AutoExposure.h), so with automatic exposure the view is given, as a fixed
   // exposure, the one the panel has adapted to. Call it after Render.
   SceneView GetStillView(const Scene& scene) const;

   // Points the camera at a box, so that it fills the view, and suits how it moves to the box's size,
   // for when a scene is opened. F frames what is selected (see FrameSelection).
   void FrameBounds(const BoundingBox& bounds);

   const ViewportExposure& GetExposure() const;
   void SetExposure(const ViewportExposure& exposure);

   const ViewportImageSettings& GetImageSettings() const;
   void SetImageSettings(const ViewportImageSettings& settings);

   // By value: the gizmo keeps its own part of them.
   ViewportToolSettings GetToolSettings() const;
   void SetToolSettings(const ViewportToolSettings& settings);

   // Whether a playing scene is seen through its game camera (when it has one) rather than the
   // editor camera. The toolbar's Game Camera toggle, and the editor's Alt+C, change it.
   bool IsGameCameraEnabled() const;
   void SetGameCameraEnabled(bool isEnabled);

   // While set, a left click in the viewport (one that does not turn into a drag) asks for the
   // game to be given the mouse and keyboard rather than picking an entity. The editor sets it
   // while the scene plays and the game does not have them yet.
   void SetCapturesOnClick(bool isCapturing);
   // Whether such a click happened this frame. Reading it clears it.
   bool ConsumeCaptureRequest();

   // Toasts to draw over the top-left of the image, below the toolbar, or null for none. The
   // editor gives the scene's viewport its own; the prefab editor's has none. They must outlive
   // the panel.
   void SetToasts(Toasts* toasts);

protected:
   void OnImGui(EditorContext& context) override;

private:
   void Resize(uint32_t width, uint32_t height);
   // Whether the scene is seen through its active Camera rather than the editor camera.
   bool IsViewingGameCamera(const Scene& scene) const;
   // Adds the frustum of every Camera in the scene to m_DebugLines, those selected brighter.
   void AddCameraFrustums(const Scene& scene);
   // The camera the preview inset shows: the active entity, if it is a camera and the scene
   // is seen through the editor camera. Null for no preview.
   Entity GetPreviewCamera(const Scene& scene) const;
   // Makes the preview's textures width by height, if they are not already.
   void ResizePreview(uint32_t width, uint32_t height);
   // Draws the preview inset into the panel at the bottom-right of the image, whose position and
   // size are given in ImGui's display units.
   void DrawPreview(const Scene& scene, Entity camera, ImVec2 imagePosition, ImVec2 imageSize);
   // Renders the scene through camera into the preview's textures.
   void RenderPreview(const Scene& scene, Entity camera, CommandList& commandList);
   // Records the entity id pass for the requested pick, and the copy of its pixels.
   void RecordPick(const Scene& scene, CommandList& commandList, uint32_t inFlightIndex);
   // Reads the ids a pick made with this in-flight slot found, if there was one.
   void CollectPick(uint32_t inFlightIndex);
   // Starts, draws and ends a box select, over the image at position and size. Called right after the
   // button that takes the viewport's mouse. isActive is whether the button is held, and isDrag
   // whether the mouse has strayed far enough since it was pressed not to be a click.
   void UpdateBoxSelect(const EditorContext& context, bool isActive, bool isDrag, ImVec2 position, ImVec2 size);
   void HandleShortcuts(const Scene& scene);
   // Points the camera at the selected entities (see ComputeFramingBounds), or at everything in the
   // scene if nothing is selected, which is how to find it again after getting lost.
   void FrameSelection(const Scene& scene);
   // Draws a dot at the middle of each of entity's jiggle colliders, over the image at
   // position and size, and returns the one under the mouse, if any. Empty unless the IK view is
   // on and entity has colliders on joints the last jiggle update found.
   std::optional<size_t> DrawColliderHandles(const Scene& scene, Entity entity, const rtm::matrix4x4f& viewProjection, ImVec2 position, ImVec2 size);
   // Finds and draws the icons of entities without meshes, over the image at position and size, or
   // clears them if they are not shown.
   void UpdateIcons(const EditorContext& context, const rtm::matrix4x4f& viewProjection, ImVec2 position, ImVec2 size);
   void DrawOverlay(const Scene& scene);

   GraphicsDevice& m_Device;
   SceneRenderer& m_SceneRenderer;
   const CameraSystem& m_Cameras;
   const JiggleSystem& m_Jiggle;

   Texture m_ColorTexture;
   Texture m_DepthTexture;
   // The entity id under each pixel, rendered only when picking.
   Texture m_EntityIdTexture;
   ImGuiImage m_Image;
   ViewportGrid m_Grid;
   SelectionOutline m_SelectionOutline;
   // The textures have just been created, and hold nothing: their first transition comes
   // from the Undefined state.
   bool m_AreTexturesNew = true;
   // m_EntityIdTexture has not been rendered into since it was created. Otherwise it was
   // last left in the CopySource state.
   bool m_IsEntityIdTextureNew = true;
   // Whether OnImGui placed the image this frame. A hidden panel's scene is not rendered.
   bool m_IsImagePlaced = false;
   // Where OnImGui placed the image, in ImGui's display units, which are the window's cursor
   // coordinates.
   ImVec2 m_ImagePosition = {0.0f, 0.0f};
   ImVec2 m_ImageDisplaySize = {0.0f, 0.0f};
   // Whether the scene is playing, and the selection, as of OnImGui.
   bool m_IsPlaying = false;
   EntitySelection m_Selection;
   // Whether a playing scene is seen through its game camera (when it has one).
   bool m_IsGameCameraEnabled = true;
   // The lines Render draws: the editor's, and the camera frustums. Kept between frames only
   // to reuse their memory.
   std::vector<DebugLine> m_DebugLines;
   // See SetCapturesOnClick.
   bool m_CapturesOnClick = false;
   bool m_IsCaptureRequested = false;
   Toasts* m_Toasts = nullptr;

   // The camera preview's textures, made the first time a camera is selected, and the image
   // that shows them. Destroyed in reverse order, so the image goes before the textures it
   // samples.
   struct CameraPreview {
      CameraPreview(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, uint32_t width, uint32_t height);

      Texture color;
      Texture depth;
      ImGuiImage image;
      // The textures hold nothing yet: their first transition comes from Undefined.
      bool isNew = true;
   };
   const ImGuiRenderer& m_ImGuiRenderer;
   std::optional<CameraPreview> m_Preview;
   // Whether OnImGui drew the preview this frame, for Render to fill it.
   bool m_IsPreviewPlaced = false;

   EditorCamera m_Camera;
   // Whether a drag that started in the viewport was moving the camera, or selecting a box, as of
   // the end of the last frame. While it is, the gizmo ignores the mouse.
   bool m_IsCameraMoving = false;
   TransformGizmo m_Gizmo;
   EntityEditRecorder m_GizmoEditRecorder;
   // The jiggle collider the gizmo is on instead of the selection's Transforms: an index into the
   // active entity's JiggleBones colliders. Cleared when another entity becomes active.
   std::optional<size_t> m_SelectedCollider;
   Entity m_SelectedColliderEntity;
   // Each of the active entity's colliders' joints, as of the last jiggle update (see
   // JiggleDebug::colliderJoints). Kept between frames only to reuse their memory.
   std::vector<Transform> m_ColliderJoints;

   // What a pick does to the selection with the entities it finds.
   enum class PickMode {
      // A click or box: selects them alone, or nothing if there are none.
      Replace,
      // Ctrl+click: adds the entity, or takes it out.
      Toggle,
      // Ctrl+Shift+drag: adds them.
      Add,
   };
   // A click, or a box dragged, to be picked from in the next Render.
   struct PickRequest {
      // Opposite corners, the same for a click, in pixels of the image.
      std::array<float, 2> from = {0.0f, 0.0f};
      std::array<float, 2> to = {0.0f, 0.0f};
      PickMode mode = PickMode::Replace;
      // The entities whose icons are in the box, to be picked with those the id pass finds.
      std::unordered_set<uint32_t> iconIds;
   };
   std::optional<PickRequest> m_PickRequest;
   // A pick that has been recorded and awaits reading, with the buffer its ids are copied into. The
   // buffer is made for the pick, since a box over a 4K viewport needs 32 MB, which would be a waste
   // to keep for each frame in flight.
   struct PendingPick {
      Buffer buffer;
      ScissorRect region;
      // The bytes between rows in the buffer.
      uint32_t rowPitch = 0;
      PickMode mode = PickMode::Replace;
      std::unordered_set<uint32_t> iconIds;
   };
   // One per frame in flight.
   std::vector<std::optional<PendingPick>> m_PendingPicks;
   // A finished pick's result, for OnImGui to make the selection.
   struct PickResult {
      std::unordered_set<uint32_t> ids;
      PickMode mode = PickMode::Replace;
   };
   std::optional<PickResult> m_PickResult;
   // A left drag that began with Shift held, until the button is released or Esc cancels it. It is a
   // click until the mouse strays far enough.
   struct BoxSelect {
      // Where it began, relative to the image, in ImGui's display units.
      ImVec2 start = {0.0f, 0.0f};
      // Whether Ctrl was held then. Kept, like Shift, as the keys may be up before the button is.
      bool isAdding = false;
   };
   std::optional<BoxSelect> m_BoxSelect;
   // The icons drawn this frame, relative to the image, in ImGui's display units.
   std::vector<EntityIcon> m_Icons;
   // The active entity and its descendants, as of OnImGui, for Render to outline, and the other
   // selected entities and theirs, which are outlined more faintly. Selecting a model's root
   // outlines the whole model.
   std::vector<Entity> m_OutlinedEntities;
   std::vector<Entity> m_FaintlyOutlinedEntities;
   // The outline's width in pixels of the texture, from the UI and display scales.
   float m_OutlineWidth = 2.0f;
   float m_NearDistance = 0.01f;
   // The editor camera's. A game camera has its own.
   ViewportExposure m_Exposure;
   ViewportImageSettings m_ImageSettings;
   bool m_IsAmbientOcclusionViewEnabled = false;
   bool m_IsCascadeViewEnabled = false;
   bool m_IsLightClusterViewEnabled = false;
   bool m_IsSkeletonViewEnabled = false;
   bool m_IsIKViewEnabled = false;
   bool m_IsPhysicsViewEnabled = false;
   bool m_IsAiViewEnabled = false;
   // On by default, unlike the other views: scripts only draw lines someone asked them to.
   bool m_IsScriptViewEnabled = true;
   bool m_IsGridVisible = true;
   bool m_AreIconsVisible = true;

   // Automatic exposure (see Renderer/AutoExposure.h): what the main view and the camera
   // preview have adapted to.
   // Each is reset when the camera it is seen through changes, so that the new view starts
   // from its own measurement rather than adapting from the last camera's.
   AutoExposure m_AutoExposure;
   AutoExposure m_PreviewAutoExposure;
   // The camera each was last used for: the game camera's entity, or null for the editor camera.
   Entity m_AutoExposureCamera;
   Entity m_PreviewAutoExposureCamera;
};

}
