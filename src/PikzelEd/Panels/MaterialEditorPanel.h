#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Asset/PrimitiveMeshes.h"
#include "Pikzel/Renderer/Texture.h"
#include "Pikzel/Scene/Entity.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/EditorCamera.h"
#include "PikzelEd/Panels/AssetEditorPanel.h"
#include "PikzelEd/HistoryControls.h"
#include "PikzelEd/SnapshotHistory.h"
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
class Toasts;
struct SceneView;

// Edits a material file (.pkmat, see PikzelAssetPipeline/MaterialFile.h), with a preview of the material on a
// primitive shape. Double-clicking a material in the asset browser opens it here. A material
// compiled from a model is opened here too, read only, to see how it was imported: it has no
// file to save edits to.
//
// Editing
// -------
// The material being edited is a copy, saved to its file and compiled only when applied, as the
// asset browser applies import settings. Each change is shown at once in the preview, and only
// there: the scene shows the compiled material until the edit is applied, so it never shows
// edits that no file holds. The preview draws the edited copy under an id of its own (see
// m_PreviewMaterial), which nothing in the scene refers to, so giving it to the asset manager and
// the preview's renderer (see SceneRenderer::ReplaceMaterial) cannot reach the scene's renderer.
// Closing the panel stops editing. Doing that, or opening another material, with edits not applied
// asks what to do with them first (see AssetEditorPanel).
//
// The copy has an undo history of its own, as the ragdoll editor's has (see SnapshotHistory and
// RecordEdit), which Ctrl+Z and Ctrl+Y step through while the panel has the focus.
//
// Applying asks the editor, through onCompile, to compile the material, which it does in the
// background. While the material is being compiled, its file is being read, so it cannot be
// applied until the compile is done.
//
// The preview
// -----------
// As the clip viewer does (see ClipViewerPanel), the panel builds a private Scene: a primitive
// shape, a sun and a sky, drawn by a SceneRenderer of its own into an image the panel shows. The
// shape is the built-in primitive's mesh, with the material as its MeshInstance's override, so
// the preview draws the material exactly as the scene does, through the same shader, and needs
// no mesh of its own. The renderer is made the first time a material is opened.
//
// Textures
// --------
// A material's textures are chosen from those imported with models, which are often named after
// nothing in particular ("file3"). The picker names them after what they are for instead, from the
// model's own materials ("Bodymat Base Color"), groups them by model, and offers only those in
// the color space the slot reads (see DrawTextureRow).
class MaterialEditorPanel final : public AssetEditorPanel {
public:
   // A texture offered for a material's texture slot (see DrawTextureRow).
   struct TextureChoice {
      AssetId id;
      // What it is for: the material and slot that use it in its model ("Body Base Color"), or
      // its own name if no material does.
      std::string label;
      // Its own name, size and color space, and every use, for its tooltip.
      std::string details;
      ColorSpace colorSpace = ColorSpace::Srgb;
   };

   // The textures of one model, under its file's name, or the image files of one folder, under
   // the folder's path.
   struct TextureGroup {
      std::string file;
      std::vector<TextureChoice> textures;
   };

   // framesInFlight is the swap chain's (SwapChain::GetFramesInFlight).
   MaterialEditorPanel(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, AssetManager& assets, AssetDatabase& database, uint32_t framesInFlight, Toasts& toasts, CompileCallback onCompile);
   ~MaterialEditorPanel() override;

   // Edits the material file with this source id, or shows, read only, the material compiled
   // from a model with this asset id, and opens the panel. If another material has edits not
   // applied, the panel asks about them first.
   void Open(AssetId material);

   // Stops editing if the panel has been closed. With edits not applied, opens it again to ask
   // about them first. Call it every frame after the UI.
   void StopEditingIfClosed();

   // Records rendering the preview into the panel's image, if the panel was drawn this frame.
   void Render(CommandList& commandList, uint32_t inFlightIndex) override;

   // Forgets the preview's GPU copies of assets that were recompiled, and the texture list, which
   // may have changed. Call AssetManager::Invalidate first.
   void InvalidateAssets(std::span<const AssetId> ids) override;

   bool HasUnappliedEdits() const override;
   const std::string& GetAssetName() const override;

protected:
   void OnImGui(EditorContext& context) override;
   void SaveEdits(const AssetSource& source) override;

private:
   // Reads the material from its file into the saved and edited copies.
   void Load();
   // Whether the material's file, or its name, is no longer what Load read.
   bool HasFileChanged() const;
   // Stops editing, dropping the edited copy.
   void Close();
   // Shows material in the preview.
   void Preview(const MaterialAsset& material);
   // Records the edited copy as an undo step, if it changed and no edit is under way.
   void RecordEdit();
   void Undo();
   void Redo();
   void OnHistoryAction(HistoryAction action);
   void DrawPreview(const ImVec2& previewSize);
   void DrawProperties();
   void Resize(uint32_t width, uint32_t height);
   SceneView GetSceneView() const;

   // A row choosing one of a material's textures, from those of colorSpace, the space the slot
   // reads its texture in. Returns whether the texture changed.
   bool DrawTextureRow(const char* label, std::optional<AssetId>& texture, ColorSpace colorSpace);
   // Lists the project's textures in m_TextureChoices, reading each model's materials to say
   // what each texture is for, and each texture's description for its color space.
   void LoadTextureChoices();
   // The choice for a texture, and the group it is in, or nulls if the project has no such texture.
   std::pair<const TextureChoice*, const TextureGroup*> FindTextureChoice(AssetId id) const;

   GraphicsDevice& m_Device;
   AssetManager& m_Assets;
   uint32_t m_FramesInFlight = 0;

   // The name of the material being edited, its file's stem, as compiling names it. m_Source is
   // its file's source id, which is also the material's asset id.
   std::string m_Name;
   // A material compiled from a model, rather than a file of its own, which is shown but not
   // edited, and the name of the model's file.
   bool m_IsReadOnly = false;
   std::string m_ModelFile;
   // The material as being edited, and as saved.
   MaterialAsset m_EditedMaterial;
   MaterialAsset m_SavedMaterial;
   // The id the preview draws the edited material under: random, made once per panel, and named
   // by nothing but the preview's shape.
   AssetId m_PreviewMaterial;
   // The edited copy's undo history, and the name of the step the next RecordEdit records, if a
   // control gave it one this frame.
   SnapshotHistory<MaterialAsset> m_History;
   std::string m_EditDescription;
   // Why the material could not be read, if it could not.
   std::string m_Error;
   bool m_IsApplyRequested = false;

   Scene m_Scene;
   std::unique_ptr<SceneRenderer> m_Renderer;
   Entity m_Shape;
   PrimitiveShape m_ShapeType = PrimitiveShape::Sphere;
   // Whether the camera should be fitted to the shape once its mesh is on the GPU.
   bool m_IsFramingRequested = true;

   Texture m_ColorTexture;
   Texture m_DepthTexture;
   ImGuiImage m_Image;
   bool m_AreTexturesNew = true;
   bool m_IsImagePlaced = false;
   EditorCamera m_Camera;
   float m_NearDistance = 0.01f;
   float m_Ev100 = 15.0f;

   // The textures a material can choose from, read again after anything is compiled, and what
   // is typed into the texture picker's search box.
   std::vector<TextureGroup> m_TextureChoices;
   bool m_AreTextureChoicesStale = true;
   std::string m_TextureSearch;
};

}
