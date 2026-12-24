#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Renderer/DescriptorSet.h"
#include "Pikzel/Renderer/Pipeline.h"
#include "Pikzel/Renderer/Sampler.h"
#include "Pikzel/Renderer/Texture.h"
#include "PikzelImGui/ImGuiRenderer.h"

#include <imgui.h>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Pikzel {

class AssetDatabase;
class AssetManager;
class CommandList;
class GraphicsDevice;
class Scene;
class SceneRenderer;

// Small pictures of assets, for the asset browser to show in place of icons: a texture's image,
// a material on a sphere, a mesh or a model as it looks in the scene.
//
// The atlas
// ---------
// Every thumbnail is a cell of one large texture, the atlas, which ImGui draws with texture
// coordinates picking out the cell. One texture for all of them, rather than one each, matters
// because each texture ImGui draws needs a descriptor set, and the device's pool of those has
// a fixed size (see GraphicsDevice): a project's few thousand assets would use it up. The atlas also keeps the memory fixed: 256 cells of 128 pixels in a 2048 pixel square of
// 8-bit color, 16 MB. When every cell is taken, the one shown least recently is given to the
// next asset, so scrolling through a large folder reuses the cells of what scrolled away.
//
// Making a thumbnail
// ------------------
// A texture is read from its compiled file, starting from the largest mip no more than twice a
// cell's size (the larger ones are never read onto the GPU), and copied into its cell by a small
// pass (AssetThumbnails.slang) that fits it inside, keeping its proportions.
//
// Anything else is rendered: a Scene with a sun and a sky, the asset placed in it (see
// AssetPreviewScene.h), drawn by a SceneRenderer of its own into an image four times a cell's
// size, from a camera fitted to the asset's bounds, then filtered down into its cell by the same
// pass. Rendering larger smooths edges, and stops a model from coming out dark: at a cell's size
// the renderer would sample its textures' smallest mips, in which a texture atlas's islands are
// averaged with the (usually black) space between them. A material is shown on a sphere, a mesh on its own, and a model whole.
// A skinned mesh is shown in its skeleton's rest pose, as there is nothing playing on it.
//
// Rendering waits for the asset's files to load (SceneRenderer::LoadAssets), so only one
// thumbnail is made each frame, which keeps the pause that loading a large model takes to one
// frame at a time. Thumbnails are made in the order they are asked for, and only while they are
// still being shown: one scrolled out of view before its turn is skipped.
//
// The renderer keeps the GPU copies only of what one source file holds, letting go of them when a
// thumbnail from another is made. A model's own thumbnail, and those of its meshes and materials,
// then share one upload, but a folder of models does not leave them all on the GPU: every material
// takes room in the device's pool of descriptors (see GraphicsDevice), which they would use up.
//
// A thumbnail is made again when its asset is recompiled (Invalidate). The old picture is shown
// until the new one is ready, rather than an icon, so recompiling does not make the browser
// flicker.
class AssetThumbnails {
public:
   // Where a thumbnail is: ImGui::Image(texture, size, uv0, uv1).
   struct Thumbnail {
      ImTextureID texture;
      ImVec2 uv0;
      ImVec2 uv1;
   };

   // A thumbnail's size in pixels. The browser may draw it larger or smaller.
   static constexpr uint32_t CellSize = 128;

   // Whether assets of type can have a thumbnail. The rest are shown with icons.
   static bool CanHaveThumbnail(AssetType type);

   // framesInFlight is the swap chain's (SwapChain::GetFramesInFlight).
   AssetThumbnails(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, AssetManager& assets, const AssetDatabase& database, uint32_t framesInFlight);
   ~AssetThumbnails();

   AssetThumbnails(const AssetThumbnails&) = delete;
   AssetThumbnails& operator=(const AssetThumbnails&) = delete;

   // The asset's thumbnail, if it has been made. Asks for it to be made otherwise, unless it
   // could not be. Call it every frame the asset is shown: that is how the atlas knows which
   // cells are in use.
   std::optional<Thumbnail> Find(AssetId id, AssetType type);

   // Makes the next thumbnail asked for, if any, recording the work into commandList. Call it
   // once per frame, after the UI, before ImGui's draw data is rendered.
   void Render(CommandList& commandList, uint32_t inFlightIndex);

   // Has the thumbnails of these assets made again, as they were recompiled, and forgets the
   // renderer's copies of them. Call AssetManager::Invalidate first.
   void Invalidate(std::span<const AssetId> ids);

private:
   struct Cell {
      AssetId id;
      AssetType type = AssetType::Texture;
      // The ImGui frame (ImGui::GetFrameCount) it was last shown in.
      int lastShownFrame = -1;
      // Whether it holds the asset's picture, and whether that picture is out of date.
      bool isReady = false;
      bool isStale = false;
      bool isQueued = false;
   };

   // Takes a cell for an asset: a free one, or the one shown least recently, if that was not
   // this frame. Nothing if every cell was shown this frame.
   std::optional<std::size_t> TakeCell();
   void ClearAtlas(CommandList& commandList);
   void RenderTexture(CommandList& commandList, uint32_t inFlightIndex, std::size_t cellIndex);
   void RenderScene(CommandList& commandList, uint32_t inFlightIndex, std::size_t cellIndex);
   // Copies the image the set binds into the cell, fitted inside it.
   void Blit(CommandList& commandList, const DescriptorSet& imageSet, std::size_t cellIndex, uint32_t imageWidth, uint32_t imageHeight, bool isAlphaKept);
   Thumbnail GetThumbnail(std::size_t cellIndex) const;

   GraphicsDevice& m_Device;
   AssetManager& m_Assets;
   const AssetDatabase& m_Database;

   Pipeline m_BlitPipeline;
   Sampler m_Sampler;

   Texture m_Atlas;
   ImGuiImage m_AtlasImage;
   bool m_IsAtlasNew = true;
   std::vector<Cell> m_Cells;
   std::unordered_map<AssetId, std::size_t> m_CellIndices;
   // Assets that could not be shown, which keep their icons rather than being tried again every
   // frame, until they are recompiled.
   std::unordered_set<AssetId> m_Failed;
   // Cells waiting for their pictures, in the order they were asked for.
   std::deque<std::size_t> m_Queue;

   // A texture being copied into the atlas, kept for each frame in flight until the GPU has
   // finished with it, and the set binding it. A frame in flight's slot is only reused once the
   // GPU is done with its last frame, so its set can be rewritten then.
   std::vector<std::optional<Texture>> m_SourceTextures;
   std::vector<DescriptorSet> m_SourceSets;

   // What draws the preview scenes, made the first time something other than a texture needs a
   // thumbnail. Each thumbnail gets a scene of its own, which is cheap: the renderer keeps the
   // GPU copies of assets by id, not by entity, so nothing is lost by throwing the scene away.
   std::unique_ptr<SceneRenderer> m_Renderer;
   // The source file of the last asset rendered, whose GPU copies the renderer still has.
   AssetId m_RenderedSource;
   Texture m_SceneColor;
   Texture m_SceneDepth;
   DescriptorSet m_SceneColorSet;
   bool m_AreSceneTexturesNew = true;
   uint32_t m_FramesInFlight = 0;
};

}
