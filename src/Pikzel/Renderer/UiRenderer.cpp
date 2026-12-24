#include "Pikzel/Renderer/UiRenderer.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/GpuAssets.h"
#include "Pikzel/Renderer/GpuProfiler.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/Shader.h"
#include "Pikzel/UI/UiDrawList.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <utility>

namespace Pikzel {

namespace {

// Must match Constants in Ui.slang.
struct Constants {
   float scale[2];
   float translate[2];
   float outlineColor[4];
   uint32_t mode;
   float outlineEdge;
   float padding[2];
};

static_assert(sizeof(Constants) == 48, "Constants must match Ui.slang's layout");

constexpr uint32_t s_ModeImage = 0;
constexpr uint32_t s_ModeDistanceField = 1;

constexpr uint32_t s_TextureSetIndex = 0;
constexpr uint32_t s_TextureRange = 0;
constexpr uint32_t s_SamplerRange = 1;

// Enough for a busy HUD without growing. Buffers grow if a frame needs more.
constexpr uint64_t s_InitialVertexCount = 1 << 12;
constexpr uint64_t s_InitialIndexCount = 1 << 13;


Pipeline
CreatePipeline(GraphicsDevice& device, const Format colorFormat) {
   const Shader vertexShader(device, "Ui", "VertexMain");
   const Shader fragmentShader(device, "Ui", "FragmentMain");
   return Pipeline(
      device,
      {
         .vertexShader = &vertexShader,
         .fragmentShader = &fragmentShader,
         // UiVertex's colour is packed red in the lowest byte: in memory R, G, B, A.
         .vertexAttributes = {
            {.location = 0, .semanticName = "POSITION", .format = Format::RG32Float, .offset = offsetof(UiVertex, x)},
            {.location = 1, .semanticName = "TEXCOORD", .semanticIndex = 0, .format = Format::RG32Float, .offset = offsetof(UiVertex, u)},
            {.location = 2, .semanticName = "COLOR", .format = Format::RGBA8Unorm, .offset = offsetof(UiVertex, color)},
         },
         .vertexStride = sizeof(UiVertex),
         .descriptorSets = {
            {.registerSpace = 1, .ranges = {{.type = DescriptorType::Texture, .baseRegister = 0}, {.type = DescriptorType::Sampler, .baseRegister = 0}}},
         },
         .pushConstantsSize = sizeof(Constants),
         .cullMode = CullMode::None,
         .blendMode = BlendMode::Alpha,
         .colorFormat = colorFormat,
      }
   );
}


Buffer
CreateFrameBuffer(GraphicsDevice& device, const BufferUsage usage, const uint64_t size) {
   return Buffer(device, {.size = size, .usage = usage, .isHostWritable = true});
}


// Replaces buffer with a larger one if it is smaller than requiredSize, at least doubling it.
void
EnsureSize(GraphicsDevice& device, Buffer& buffer, const BufferUsage usage, const uint64_t requiredSize) {
   if (buffer.GetSize() < requiredSize) {
      buffer = CreateFrameBuffer(device, usage, std::max(requiredSize, buffer.GetSize() * 2));
   }
}


Texture
CreateWhiteTexture(GraphicsDevice& device) {
   const std::array white = {std::byte{255}, std::byte{255}, std::byte{255}, std::byte{255}};
   return Texture(device, {.width = 1, .height = 1, .format = Format::RGBA8Unorm}, white);
}


// A font's atlas as a texture: one channel, with its mip levels. The field is data, not colour,
// so it is Unorm, read as it is.
Texture
UploadFontAtlas(GraphicsDevice& device, const Font& font) {
   return Texture(device, {.width = font.atlasWidth, .height = font.atlasHeight, .format = Format::R8Unorm, .mipCount = font.atlasMipCount}, font.atlas);
}

}


UiRenderer::UiRenderer(GraphicsDevice& device, AssetManager& assets, const Format colorFormat, const uint32_t framesInFlight)
: m_Device(device)
, m_Assets(assets)
, m_Pipeline(CreatePipeline(device, colorFormat))
, m_Sampler(device, {.filter = Filter::Linear, .addressMode = AddressMode::ClampToEdge})
, m_White(CreateGpuTexture(CreateWhiteTexture(device))) {
   for (uint32_t i = 0; i < framesInFlight; ++i) {
      m_FrameBuffers.push_back({
         .vertices = CreateFrameBuffer(device, BufferUsage::Vertex, s_InitialVertexCount * sizeof(UiVertex)),
         .indices = CreateFrameBuffer(device, BufferUsage::Index, s_InitialIndexCount * sizeof(uint32_t)),
      });
   }
}


UiRenderer::~UiRenderer() {
   // The textures may still be in use by frames in flight.
   m_Device.WaitIdle();
}


void
UiRenderer::Render(const UiDrawList& drawList, CommandList& commandList, const RenderTarget& target, const uint32_t inFlightIndex) {
   PKZL_PROFILE_FUNCTION();
   PKZL_CORE_ASSERT(inFlightIndex < m_FrameBuffers.size(), "inFlightIndex is beyond the frames in flight the renderer was made for");
   if (drawList.IsEmpty() || target.GetWidth() == 0 || target.GetHeight() == 0) {
      return;
   }
   PKZL_PROFILE_GPU_SCOPE(commandList, "UI");

   FrameBuffers& buffers = m_FrameBuffers[inFlightIndex];
   const auto vertices = std::as_bytes(drawList.GetVertices());
   const auto indices = std::as_bytes(drawList.GetIndices());
   EnsureSize(m_Device, buffers.vertices, BufferUsage::Vertex, vertices.size());
   EnsureSize(m_Device, buffers.indices, BufferUsage::Index, indices.size());
   buffers.vertices.Write(vertices, 0);
   buffers.indices.Write(indices, 0);

   // Pixels to clip space: x from 0..width to -1..+1, and y from 0..height to +1..-1, as clip
   // space's y grows upwards.
   const float width = static_cast<float>(target.GetWidth());
   const float height = static_cast<float>(target.GetHeight());
   Constants constants = {
      .scale = {2.0f / width, -2.0f / height},
      .translate = {-1.0f, 1.0f},
      .outlineColor = {0.0f, 0.0f, 0.0f, 0.0f},
      .mode = s_ModeImage,
      .outlineEdge = 0.5f,
   };

   commandList.BeginRendering({.colorTarget = &target});
   commandList.BindPipeline(m_Pipeline);
   commandList.BindVertexBuffer(buffers.vertices);
   commandList.BindIndexBuffer(buffers.indices, IndexType::UInt32);
   const DescriptorSet* boundSet = nullptr;
   for (const UiDrawCommand& command : drawList.GetCommands()) {
      const DescriptorSet* set = FindSet(command);
      if (set == nullptr || command.indexCount == 0) {
         continue;
      }
      if (set != boundSet) {
         commandList.BindDescriptorSet(s_TextureSetIndex, *set);
         boundSet = set;
      }
      if (command.source == UiTextureSource::Font) {
         constants.mode = s_ModeDistanceField;
         // The field falls from 0.5 at the outline to 0 at distanceRange ems outside it, so an
         // outline width ems wide ends where the field is 0.5 less width's share of that.
         constants.outlineEdge = command.outline.width > 0.0f && command.distanceRange > 0.0f ? 0.5f - 0.5f * command.outline.width / command.distanceRange : 0.5f;
         const Color& color = command.outline.color;
         std::ranges::copy(std::array{color.r, color.g, color.b, color.a}, constants.outlineColor);
      } else {
         constants.mode = s_ModeImage;
         constants.outlineEdge = 0.5f;
      }
      commandList.PushConstants(constants);
      commandList.DrawIndexed(command.indexCount, 1, command.firstIndex, 0);
   }
   commandList.EndRendering();
}


void
UiRenderer::InvalidateAssets(const std::span<const AssetId> ids) {
   const bool isAnyKnown = std::ranges::any_of(ids, [&](const AssetId id) {
      return m_Textures.contains(id);
   });
   if (!isAnyKnown) {
      return;
   }
   m_Device.WaitIdle();
   for (const AssetId id : ids) {
      m_Textures.erase(id);
   }
}


UiRenderer::GpuTexture
UiRenderer::CreateGpuTexture(Texture texture) const {
   DescriptorSet set(m_Device, m_Pipeline, s_TextureSetIndex);
   set.SetTexture(s_TextureRange, texture);
   set.SetSampler(s_SamplerRange, m_Sampler);
   return {.texture = std::move(texture), .set = std::move(set)};
}


const DescriptorSet*
UiRenderer::FindSet(const UiDrawCommand& command) {
   if (command.source == UiTextureSource::White) {
      return &m_White.set;
   }

   auto found = m_Textures.find(command.asset);
   if (found == m_Textures.end()) {
      TextureSlot slot;
      if (command.source == UiTextureSource::Font) {
         slot.font = m_Assets.Load<FontAsset>(command.asset);
      } else {
         slot.texture = m_Assets.Load<TextureAsset>(command.asset);
      }
      found = m_Textures.emplace(command.asset, std::move(slot)).first;
   }

   TextureSlot& slot = found->second;
   if (slot.gpu) {
      return &slot.gpu->set;
   }
   if (slot.isFailed) {
      return nullptr;
   }
   // Uploaded the first frame it has loaded: a texture is uploaded whole, and waited for, which is
   // fine for the few a UI uses (see Texture's constructor).
   try {
      if (const FontAsset* font = slot.font.Get()) {
         slot.gpu = CreateGpuTexture(UploadFontAtlas(m_Device, font->font));
      } else if (const TextureAsset* texture = slot.texture.Get()) {
         slot.gpu = CreateGpuTexture(UploadTexture(m_Device, *texture));
      } else if (slot.font.IsFailed() || slot.texture.IsFailed()) {
         slot.isFailed = true;
         const std::string& error = slot.font.IsFailed() ? slot.font.GetError() : slot.texture.GetError();
         PKZL_CORE_LOG_ERROR("The UI could not load {} {}: {}", command.source == UiTextureSource::Font ? "font" : "texture", command.asset, error);
      }
   } catch (const DeviceLostError&) {
      // Not the asset's fault, and nothing after it can succeed.
      throw;
   } catch (const std::exception& e) {
      slot.isFailed = true;
      PKZL_CORE_LOG_ERROR("The UI could not upload {}: {}", command.asset, e.what());
   }
   return slot.gpu ? &slot.gpu->set : nullptr;
}

}
