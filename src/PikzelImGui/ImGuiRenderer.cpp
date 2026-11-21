#include "PikzelImGui/ImGuiRenderer.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Renderer/GpuProfiler.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/Shader.h"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <utility>

namespace Pikzel {

namespace {

// Must match Constants in ImGui.slang.
struct Constants {
   float scale[2];
   float translate[2];
};

constexpr uint32_t s_TextureSetIndex = 0;
constexpr uint32_t s_TextureRange = 0;
constexpr uint32_t s_SamplerRange = 1;

// Enough for a typical editor frame without growing. Buffers grow if a frame needs more.
constexpr uint64_t s_InitialVertexCount = 1 << 16;
constexpr uint64_t s_InitialIndexCount = 1 << 17;

static_assert(sizeof(ImDrawIdx) == 2 || sizeof(ImDrawIdx) == 4, "ImDrawIdx must be 16 or 32 bits");
constexpr IndexType s_IndexType = sizeof(ImDrawIdx) == 2 ? IndexType::UInt16 : IndexType::UInt32;


Pipeline CreatePipeline(GraphicsDevice& device, const Format colorFormat) {
   const Shader vertexShader(device, "ImGui", "VertexMain");
   const Shader fragmentShader(device, "ImGui", "FragmentMain");
   return Pipeline(
      device,
      {
         .vertexShader = &vertexShader,
         .fragmentShader = &fragmentShader,
         // ImDrawVert's color is a 32-bit value built with IM_COL32, red in the lowest byte:
         // in memory that is R, G, B, A, one byte each.
         .vertexAttributes = {
            {.location = 0, .semanticName = "POSITION", .format = Format::RG32Float, .offset = offsetof(ImDrawVert, pos)},
            {.location = 1, .semanticName = "TEXCOORD", .semanticIndex = 0, .format = Format::RG32Float, .offset = offsetof(ImDrawVert, uv)},
            {.location = 2, .semanticName = "COLOR", .format = Format::RGBA8Unorm, .offset = offsetof(ImDrawVert, col)},
         },
         .vertexStride = sizeof(ImDrawVert),
         .descriptorSets = {
            {.registerSpace = 1, .ranges = {{.type = DescriptorType::Texture, .baseRegister = 0}, {.type = DescriptorType::Sampler, .baseRegister = 0}}},
         },
         .pushConstantsSize = sizeof(Constants),
         // ImGui does not keep a consistent winding order, and draws no 3D geometry.
         .cullMode = CullMode::None,
         .blendMode = BlendMode::Alpha,
         .colorFormat = colorFormat,
      }
   );
}


Buffer CreateFrameBuffer(GraphicsDevice& device, const BufferUsage usage, const uint64_t size) {
   return Buffer(device, {.size = size, .usage = usage, .isHostWritable = true});
}


// Replaces buffer with a larger one if it is smaller than requiredSize. Doubling (at least)
// means a growing UI reallocates a handful of times, not every frame.
void EnsureSize(GraphicsDevice& device, Buffer& buffer, const BufferUsage usage, const uint64_t requiredSize) {
   if (buffer.GetSize() < requiredSize) {
      buffer = CreateFrameBuffer(device, usage, std::max(requiredSize, buffer.GetSize() * 2));
   }
}


ImTextureID ToTextureId(const DescriptorSet& set) {
   return static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(&set));
}


const DescriptorSet& FromTextureId(const ImTextureID id) {
   assert(id != ImTextureID_Invalid && "Draw command has no texture");
   return *reinterpret_cast<const DescriptorSet*>(static_cast<std::uintptr_t>(id));
}


std::span<const std::byte> GetPixels(ImTextureData& textureData) {
   return std::as_bytes(std::span(static_cast<const unsigned char*>(textureData.GetPixels()), static_cast<std::size_t>(textureData.GetSizeInBytes())));
}

}


ImGuiRenderer::ImGuiRenderer(GraphicsDevice& device, const Format colorFormat, const uint32_t framesInFlight)
: m_Device(device)
, m_Pipeline(CreatePipeline(device, colorFormat))
, m_Sampler(device, {.filter = Filter::Linear, .addressMode = AddressMode::ClampToEdge})
, m_FramesInFlight(framesInFlight) {
   ImGuiIO& io = ImGui::GetIO();
   assert(io.BackendRendererUserData == nullptr && "An ImGui renderer backend is already installed");
   io.BackendRendererUserData = this;
   io.BackendRendererName = "Pikzel";
   // VtxOffset lets ImGui draw meshes of more than 64K vertices with 16-bit indices: each
   // command says where its vertices start. HasTextures: see "Textures" in the header.
   io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures;

   for (uint32_t i = 0; i < framesInFlight; ++i) {
      m_FrameBuffers.push_back({
         .vertices = CreateFrameBuffer(device, BufferUsage::Vertex, s_InitialVertexCount * sizeof(ImDrawVert)),
         .indices = CreateFrameBuffer(device, BufferUsage::Index, s_InitialIndexCount * sizeof(ImDrawIdx)),
      });
   }
}


ImGuiRenderer::~ImGuiRenderer() {
   // The textures may still be in use by frames in flight.
   m_Device.WaitIdle();

   // RefCount counts the ImGui contexts sharing a texture. Only one context uses this
   // renderer, so every texture it created has a count of 1.
   for (ImTextureData* textureData : ImGui::GetPlatformIO().Textures) {
      if (textureData->RefCount == 1 && textureData->BackendUserData != nullptr) {
         DestroyTexture(*textureData);
      }
   }

   ImGuiIO& io = ImGui::GetIO();
   io.BackendRendererUserData = nullptr;
   io.BackendRendererName = nullptr;
   io.BackendFlags &= ~(ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures);
}


void ImGuiRenderer::Render(ImDrawData& drawData, CommandList& commandList, const RenderTarget& target, const uint32_t inFlightIndex, const std::optional<Color> clearColor) {
   PKZL_PROFILE_FUNCTION();
   PKZL_PROFILE_GPU_SCOPE(commandList, "ImGui");
   assert(inFlightIndex < m_FrameBuffers.size() && "inFlightIndex is beyond the frames in flight the renderer was made for");

   // Texture requests come first: this frame's draw commands may refer to new textures.
   if (drawData.Textures != nullptr) {
      for (ImTextureData* textureData : *drawData.Textures) {
         if (textureData->Status != ImTextureStatus_OK) {
            UpdateTexture(*textureData);
         }
      }
   }

   if (drawData.DisplaySize.x <= 0.0f || drawData.DisplaySize.y <= 0.0f || drawData.TotalVtxCount == 0) {
      if (clearColor) {
         commandList.BeginRendering({.colorTarget = &target, .clearColor = clearColor});
         commandList.EndRendering();
      }
      return;
   }

   // All the draw lists go into one vertex and one index buffer, one after another. Each draw
   // command's offsets are relative to its own list, so the list's starting offsets are added
   // when drawing.
   FrameBuffers& buffers = m_FrameBuffers[inFlightIndex];
   EnsureSize(m_Device, buffers.vertices, BufferUsage::Vertex, static_cast<uint64_t>(drawData.TotalVtxCount) * sizeof(ImDrawVert));
   EnsureSize(m_Device, buffers.indices, BufferUsage::Index, static_cast<uint64_t>(drawData.TotalIdxCount) * sizeof(ImDrawIdx));
   uint64_t vertexOffset = 0;
   uint64_t indexOffset = 0;
   for (const ImDrawList* drawList : drawData.CmdLists) {
      const auto vertices = std::as_bytes(std::span(drawList->VtxBuffer.Data, static_cast<std::size_t>(drawList->VtxBuffer.Size)));
      const auto indices = std::as_bytes(std::span(drawList->IdxBuffer.Data, static_cast<std::size_t>(drawList->IdxBuffer.Size)));
      buffers.vertices.Write(vertices, vertexOffset);
      buffers.indices.Write(indices, indexOffset);
      vertexOffset += vertices.size();
      indexOffset += indices.size();
   }

   // ImGui works in "display" coordinates; on high-DPI displays the framebuffer may have more
   // pixels than that, by FramebufferScale. Positions are mapped to clip space with the
   // display rectangle, clip rectangles to pixels with the scale.
   const ImVec2 displayPos = drawData.DisplayPos;
   const ImVec2 displaySize = drawData.DisplaySize;
   const ImVec2 framebufferScale = drawData.FramebufferScale;
   const Constants constants = {
      .scale = {2.0f / displaySize.x, -2.0f / displaySize.y},
      .translate = {-1.0f - displayPos.x * 2.0f / displaySize.x, 1.0f + displayPos.y * 2.0f / displaySize.y},
   };

   const auto setRenderState = [&] {
      commandList.BindPipeline(m_Pipeline);
      commandList.BindVertexBuffer(buffers.vertices);
      commandList.BindIndexBuffer(buffers.indices, s_IndexType);
      commandList.PushConstants(constants);
   };

   commandList.BeginRendering({.colorTarget = &target, .clearColor = clearColor});
   setRenderState();

   const float targetWidth = static_cast<float>(target.GetWidth());
   const float targetHeight = static_cast<float>(target.GetHeight());
   const DescriptorSet* boundSet = nullptr;
   uint32_t listVertexStart = 0;
   uint32_t listIndexStart = 0;
   for (const ImDrawList* drawList : drawData.CmdLists) {
      for (const ImDrawCmd& command : drawList->CmdBuffer) {
         if (command.UserCallback != nullptr) {
            // A callback may change any state, so ImGui offers a special one that asks the
            // backend to set its own state up again.
            if (command.UserCallback == ImGui::GetPlatformIO().DrawCallback_ResetRenderState) {
               setRenderState();
               boundSet = nullptr;
            } else {
               command.UserCallback(drawList, &command);
            }
            continue;
         }

         // The clip rectangle, in framebuffer pixels and inside the target. Commands clipped
         // away entirely are skipped.
         const float minX = std::clamp((command.ClipRect.x - displayPos.x) * framebufferScale.x, 0.0f, targetWidth);
         const float minY = std::clamp((command.ClipRect.y - displayPos.y) * framebufferScale.y, 0.0f, targetHeight);
         const float maxX = std::clamp((command.ClipRect.z - displayPos.x) * framebufferScale.x, 0.0f, targetWidth);
         const float maxY = std::clamp((command.ClipRect.w - displayPos.y) * framebufferScale.y, 0.0f, targetHeight);
         if (maxX <= minX || maxY <= minY) {
            continue;
         }
         commandList.SetScissor({
            .x = static_cast<int32_t>(minX),
            .y = static_cast<int32_t>(minY),
            .width = static_cast<uint32_t>(maxX - minX),
            .height = static_cast<uint32_t>(maxY - minY),
         });

         const DescriptorSet& set = FromTextureId(command.GetTexID());
         if (&set != boundSet) {
            commandList.BindDescriptorSet(s_TextureSetIndex, set);
            boundSet = &set;
         }

         commandList.DrawIndexed(command.ElemCount, 1, listIndexStart + command.IdxOffset, static_cast<int32_t>(listVertexStart + command.VtxOffset));
      }
      listVertexStart += static_cast<uint32_t>(drawList->VtxBuffer.Size);
      listIndexStart += static_cast<uint32_t>(drawList->IdxBuffer.Size);
   }

   commandList.EndRendering();
}


DescriptorSet ImGuiRenderer::CreateTextureSet(const Texture& texture) const {
   DescriptorSet set(m_Device, m_Pipeline, s_TextureSetIndex);
   set.SetTexture(s_TextureRange, texture);
   set.SetSampler(s_SamplerRange, m_Sampler);
   return set;
}


void ImGuiRenderer::UpdateTexture(ImTextureData& textureData) {
   if (textureData.Status == ImTextureStatus_WantCreate) {
      // ImGui keeps the pixels in RGBA32 unless a backend asks for Alpha8, so only that is
      // handled. The atlas holds coverage, not color, so it is a Unorm texture: its values
      // are used as they are, not decoded from sRGB.
      if (textureData.Format != ImTextureFormat_RGBA32) {
         throw std::runtime_error("The ImGui renderer only supports RGBA32 textures");
      }
      Texture texture(m_Device, {.width = static_cast<uint32_t>(textureData.Width), .height = static_cast<uint32_t>(textureData.Height), .format = Format::RGBA8Unorm}, GetPixels(textureData));

      // A recycled set belonged to a texture unused for at least m_FramesInFlight frames
      // (see below), so the GPU has finished with it and it can be rewritten.
      std::unique_ptr<ManagedTexture> managed;
      if (!m_FreeSets.empty()) {
         DescriptorSet set = std::move(m_FreeSets.back());
         m_FreeSets.pop_back();
         set.SetTexture(s_TextureRange, texture);
         managed = std::make_unique<ManagedTexture>(std::move(texture), std::move(set));
      } else {
         DescriptorSet set = CreateTextureSet(texture);
         managed = std::make_unique<ManagedTexture>(std::move(texture), std::move(set));
      }

      textureData.SetTexID(ToTextureId(managed->set));
      textureData.BackendUserData = managed.release();
      textureData.SetStatus(ImTextureStatus_OK);
   } else if (textureData.Status == ImTextureStatus_WantUpdates) {
      // ImGui lists just the rectangles that changed, and promises they are areas no earlier
      // draw has used. Uploading only those would need a copy into part of a texture that is
      // in use by frames in flight; instead, the GPU is drained and the whole texture uploaded.
      // Updates happen when new glyphs are first needed, so this costs a stall now and then,
      // typically while the UI is first being shown.
      auto& managed = *static_cast<ManagedTexture*>(textureData.BackendUserData);
      m_Device.WaitIdle();
      managed.texture.Upload(GetPixels(textureData));
      textureData.SetStatus(ImTextureStatus_OK);
   } else if (textureData.Status == ImTextureStatus_WantDestroy) {
      // ImGui counts the frames since the texture was last drawn. Once that covers every frame
      // in flight, no submitted frame can still be sampling it.
      if (textureData.UnusedFrames >= static_cast<int>(m_FramesInFlight)) {
         DestroyTexture(textureData);
      }
   }
}


void ImGuiRenderer::DestroyTexture(ImTextureData& textureData) {
   std::unique_ptr<ManagedTexture> managed(static_cast<ManagedTexture*>(textureData.BackendUserData));
   m_FreeSets.push_back(std::move(managed->set));
   textureData.BackendUserData = nullptr;
   textureData.SetTexID(ImTextureID_Invalid);
   textureData.SetStatus(ImTextureStatus_Destroyed);
}


ImGuiImage::ImGuiImage(const ImGuiRenderer& renderer, const Texture& texture)
: m_Set(renderer.CreateTextureSet(texture)) {}


void ImGuiImage::SetTexture(const Texture& texture) {
   m_Set.SetTexture(s_TextureRange, texture);
}


ImTextureID ImGuiImage::GetId() const {
   return ToTextureId(m_Set);
}

}
