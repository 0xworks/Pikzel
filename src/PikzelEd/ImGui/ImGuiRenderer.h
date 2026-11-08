#pragma once

#include "Pikzel/Renderer/Buffer.h"
#include "Pikzel/Renderer/Color.h"
#include "Pikzel/Renderer/DescriptorSet.h"
#include "Pikzel/Renderer/Format.h"
#include "Pikzel/Renderer/Pipeline.h"
#include "Pikzel/Renderer/Sampler.h"
#include "Pikzel/Renderer/Texture.h"

#include <imgui.h>

#include <cstdint>
#include <optional>
#include <vector>

namespace Pikzel {

class CommandList;
class GraphicsDevice;
class RenderTarget;

// Draws Dear ImGui's output with the engine's renderer.
//
// Dear ImGui does not draw anything itself. Each frame it produces ImDrawData: lists of
// vertices, indices and draw commands, each command a range of triangles with a texture and a
// clip rectangle. A renderer backend turns that into GPU work. ImGui ships backends for each
// graphics API, but this one is written against the engine's own Pipeline, Buffer, Texture
// and CommandList rather than NRI or Vulkan. That keeps graphics API details inside the
// engine's renderer, makes it one more client of the renderer's public interface, and is
// short enough to read in one sitting.
//
// Per frame
// ---------
// Vertices and indices change every frame, so they go into host-writable buffers, one pair
// per frame in flight (see SwapChain): the CPU fills the pair for this frame while the GPU
// may still be drawing from another. A buffer that is too small is replaced by a larger one;
// the old one belongs to this frame-in-flight slot, which the GPU has finished with.
//
// Textures
// --------
// ImGui's font atlas is not fixed: glyphs are rasterised on demand, at whatever sizes are
// used, so the atlas grows and gains glyphs while the program runs. ImGui asks the backend to
// create, update and destroy textures through ImTextureData requests
// (ImGuiBackendFlags_RendererHasTextures). Updates are rare, so they take the simple route of
// waiting for the GPU to go idle and uploading the whole texture again, rather than
// streaming in just the changed rectangles.
//
// A draw command names its texture with an ImTextureID, which here is the address of the
// DescriptorSet that binds it. ImGuiImage makes any engine texture, such as the image of an
// editor viewport, drawable with ImGui::Image in the same way.
class ImGuiRenderer {
public:
   // colorFormat is the format of the target ImGui is drawn into (SwapChain::GetFormat()).
   // An ImGui context must exist: the renderer registers itself with it.
   ImGuiRenderer(GraphicsDevice& device, Format colorFormat, uint32_t framesInFlight);
   ~ImGuiRenderer();

   ImGuiRenderer(const ImGuiRenderer&) = delete;
   ImGuiRenderer& operator=(const ImGuiRenderer&) = delete;
   ImGuiRenderer(ImGuiRenderer&&) = delete;
   ImGuiRenderer& operator=(ImGuiRenderer&&) = delete;

   // Records commands that draw drawData into target, in a rendering pass of its own. The
   // target is cleared to clearColor first if one is given, and otherwise keeps its contents.
   // Call after ImGui::Render(), once per frame.
   void Render(ImDrawData& drawData, CommandList& commandList, const RenderTarget& target, uint32_t inFlightIndex, std::optional<Color> clearColor = std::nullopt);

   // A descriptor set binding texture for ImGui's pipeline. See ImGuiImage.
   DescriptorSet CreateTextureSet(const Texture& texture) const;

private:
   // A texture ImGui asked for, such as the font atlas. ImTextureData::BackendUserData
   // points to it.
   struct ManagedTexture {
      Texture texture;
      DescriptorSet set;
   };

   struct FrameBuffers {
      Buffer vertices;
      Buffer indices;
   };

   void UpdateTexture(ImTextureData& textureData);
   void DestroyTexture(ImTextureData& textureData);

   GraphicsDevice& m_Device;
   Pipeline m_Pipeline;
   Sampler m_Sampler;
   uint32_t m_FramesInFlight = 0;
   std::vector<FrameBuffers> m_FrameBuffers;

   // Descriptor sets are never returned to the device's pool (see DescriptorSet), so those of
   // destroyed textures are kept here and reused.
   std::vector<DescriptorSet> m_FreeSets;
};

// An engine texture made drawable by Dear ImGui: ImGui::Image(image.GetId(), size).
//
// It holds the descriptor set that binds the texture for ImGuiRenderer. ImGui keeps the ID
// (the set's address) in its draw lists until they are drawn, so an ImGuiImage stays in
// place: it can be neither copied nor moved. The texture must outlive it, or be replaced with
// SetTexture first.
class ImGuiImage {
public:
   ImGuiImage(const ImGuiRenderer& renderer, const Texture& texture);

   ImGuiImage(const ImGuiImage&) = delete;
   ImGuiImage& operator=(const ImGuiImage&) = delete;
   ImGuiImage(ImGuiImage&&) = delete;
   ImGuiImage& operator=(ImGuiImage&&) = delete;

   // Points the image at another texture. This rewrites the descriptor set immediately, so the
   // GPU must not be using it: no frame in flight may still be drawing this image
   // (GraphicsDevice::WaitIdle makes sure of that).
   void SetTexture(const Texture& texture);

   ImTextureID GetId() const;

private:
   DescriptorSet m_Set;
};

}
