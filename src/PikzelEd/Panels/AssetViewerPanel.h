#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Renderer/Texture.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/EditorCamera.h"
#include "PikzelEd/Panels/Panel.h"
#include "PikzelEd/ViewportGrid.h"
#include "PikzelImGui/ImGuiRenderer.h"

#include <imgui.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace Pikzel {

class AssetDatabase;
class AssetManager;
class CommandList;
class GraphicsDevice;
class SceneRenderer;
struct SceneView;

// Shows one of the assets a model or panorama compiles to, which have nothing to edit (they are
// changed by changing their source, and its import settings in the asset browser) but are worth
// looking at closely: a mesh, a model, a skeleton, a texture or an environment. Double-clicking
// one in the asset browser opens it here.
//
// Beside the picture are the facts about the asset that the browser has no room for: a mesh's
// vertices, triangles and submeshes with their materials; a model's nodes, meshes and skeletons;
// a skeleton's joints, as a tree; a texture's size, format and mips.
//
// Two kinds of picture
// --------------------
// A texture is shown flat, as it is, drawn by ImGui straight from a GPU copy of its compiled
// file, which can be zoomed (the wheel, about the cursor) and panned (dragging).
//
// Everything else is shown in a scene of its own, as the material editor's preview is (see
// MaterialEditorPanel): the asset placed in a Scene with a sun and a sky (see
// AssetPreviewScene.h), drawn by a SceneRenderer of the panel's own into an image the panel
// shows, with the viewport's camera controls and its grid. A mesh is shown as its model places it, a skeleton
// as lines over its model in its rest pose, and an environment as the sky around a plain sphere
// it lights. The renderer is made the first time something is opened that needs it.
//
// The asset is read again when it is recompiled (InvalidateAssets), so the viewer follows a
// model being re-exported or reimported with other settings.
class AssetViewerPanel final : public Panel {
public:
   // framesInFlight is the swap chain's (SwapChain::GetFramesInFlight).
   AssetViewerPanel(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, AssetManager& assets, const AssetDatabase& database, uint32_t framesInFlight);
   ~AssetViewerPanel() override;

   // Whether assets of type can be shown here.
   static bool CanView(AssetType type);

   // Shows the asset, and opens the panel.
   void Open(AssetId id, AssetType type);

   // Records rendering the scene into the panel's image, if the panel showed it this frame.
   void Render(CommandList& commandList, uint32_t inFlightIndex) override;

   // Reads the asset again if it was recompiled, and forgets the renderer's copies of what was.
   // Call AssetManager::Invalidate first.
   void InvalidateAssets(std::span<const AssetId> ids) override;

protected:
   void OnImGui(EditorContext& context) override;

private:
   // A labelled fact about the asset, for the details beside the picture.
   struct Fact {
      std::string label;
      std::string value;
   };

   // A joint of a skeleton being shown, and how deep it is.
   struct Joint {
      std::string name;
      uint32_t depth = 0;
   };

   // Reads the asset: its facts, and its scene or texture.
   void Load();
   void LoadFacts();
   void DrawDetails();
   void DrawScene(const ImVec2& size);
   void DrawTexture(const ImVec2& size);
   void ResizeScene(uint32_t width, uint32_t height);
   SceneView GetSceneView() const;
   bool IsTexture() const;
   bool IsGridAvailable() const;

   GraphicsDevice& m_Device;
   const ImGuiRenderer& m_ImGuiRenderer;
   AssetManager& m_Assets;
   const AssetDatabase& m_Database;
   uint32_t m_FramesInFlight = 0;

   AssetId m_Id;
   AssetType m_Type = AssetType::Model;
   std::string m_Name;
   // Why the asset could not be shown, if it could not.
   std::string m_Error;
   std::vector<Fact> m_Facts;
   std::vector<Joint> m_Joints;
   bool m_IsReloadRequested = false;

   // The scene, for everything but a texture.
   Scene m_Scene;
   std::unique_ptr<SceneRenderer> m_Renderer;
   Texture m_ColorTexture;
   Texture m_DepthTexture;
   ImGuiImage m_SceneImage;
   bool m_AreSceneTexturesNew = true;
   bool m_IsSceneImagePlaced = false;
   bool m_IsFramingRequested = true;
   EditorCamera m_Camera;
   float m_NearDistance = 0.01f;
   float m_Ev100 = 15.0f;
   bool m_IsSkeletonShown = false;
   ViewportGrid m_Grid;
   bool m_IsGridVisible = true;

   // The texture, and the image ImGui draws it with, made the first time a texture is shown.
   // Zoom is screen pixels per texel; pan is the texel at the view's centre.
   std::optional<Texture> m_Texture;
   std::unique_ptr<ImGuiImage> m_TextureImage;
   uint32_t m_TextureWidth = 0;
   uint32_t m_TextureHeight = 0;
   float m_Zoom = 1.0f;
   ImVec2 m_Pan = {0.0f, 0.0f};
   bool m_IsFitRequested = true;
};

}
