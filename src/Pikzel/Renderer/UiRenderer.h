#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Renderer/Buffer.h"
#include "Pikzel/Renderer/DescriptorSet.h"
#include "Pikzel/Renderer/Format.h"
#include "Pikzel/Renderer/Pipeline.h"
#include "Pikzel/Renderer/Sampler.h"
#include "Pikzel/Renderer/Texture.h"

#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace Pikzel {

class CommandList;
class GraphicsDevice;
class RenderTarget;
class UiDrawList;
struct UiDrawCommand;

// Draws the game's UI: a UiDrawList, made on the CPU by the UI (see UI/UiContext.h), over a
// view's finished image.
//
// It draws after tone mapping, into the same target, never into the scene's HDR target: there it
// would be exposed, bloomed and tone mapped with the scene, so a white label would glow in a dark
// scene and dim in a bright one. See Ui.slang for how text is drawn.
//
// Per frame
// ---------
// The list's vertices and indices go into host-writable buffers, one pair per frame in flight,
// which grow when a frame needs more, as ImGuiRenderer's do (see PikzelImGui/ImGuiRenderer.h,
// which this follows closely).
//
// Textures
// --------
// A draw command names its texture by asset id: the list is made on the CPU, possibly with no
// graphics device, so it cannot hold GPU resources. The renderer loads each texture and font the
// first time a command uses it, through the asset manager, in the background, and skips commands
// whose texture is not on the GPU yet, as the scene renderer does with meshes. A font's atlas
// becomes a one-channel texture of its own.
class UiRenderer {
public:
   // colorFormat is the format of the targets the UI is drawn into.
   UiRenderer(GraphicsDevice& device, AssetManager& assets, Format colorFormat, uint32_t framesInFlight);
   ~UiRenderer();

   UiRenderer(const UiRenderer&) = delete;
   UiRenderer& operator=(const UiRenderer&) = delete;
   UiRenderer(UiRenderer&&) = delete;
   UiRenderer& operator=(UiRenderer&&) = delete;

   // Records commands that draw drawList over target, in a rendering pass of its own, keeping
   // what the target holds. The target must be in the ColorAttachment state.
   void Render(const UiDrawList& drawList, CommandList& commandList, const RenderTarget& target, uint32_t inFlightIndex);

   // Forgets the GPU copies of these assets, for when they have been compiled again: the next
   // frame that uses one loads it afresh. Waits for the GPU to finish with them.
   void InvalidateAssets(std::span<const AssetId> ids);

private:
   struct GpuTexture {
      Texture texture;
      DescriptorSet set;
   };

   // A texture or font, while it loads and once it is on the GPU.
   struct TextureSlot {
      AssetHandle<TextureAsset> texture;
      AssetHandle<FontAsset> font;
      std::optional<GpuTexture> gpu;
      bool isFailed = false;
   };

   struct FrameBuffers {
      Buffer vertices;
      Buffer indices;
   };

   GpuTexture CreateGpuTexture(Texture texture) const;
   // The descriptor set to draw command with, or null while its texture loads or if it failed.
   const DescriptorSet* FindSet(const UiDrawCommand& command);

   GraphicsDevice& m_Device;
   AssetManager& m_Assets;
   Pipeline m_Pipeline;
   Sampler m_Sampler;
   GpuTexture m_White;
   std::unordered_map<AssetId, TextureSlot> m_Textures;
   std::vector<FrameBuffers> m_FrameBuffers;
};

}
