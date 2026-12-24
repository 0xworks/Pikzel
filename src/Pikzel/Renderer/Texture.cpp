#include "Pikzel/Renderer/Texture.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/Nri.h"

#include <algorithm>
#include <bit>
#include <format>
#include <stdexcept>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

nri::TextureUsageBits
ToNri(const TextureUsage usage) {
   auto bits = nri::TextureUsageBits::NONE;
   if (HasFlag(usage, TextureUsage::ShaderResource)) {
      bits |= nri::TextureUsageBits::SHADER_RESOURCE;
   }
   if (HasFlag(usage, TextureUsage::ColorAttachment)) {
      bits |= nri::TextureUsageBits::COLOR_ATTACHMENT;
   }
   if (HasFlag(usage, TextureUsage::DepthAttachment)) {
      bits |= nri::TextureUsageBits::DEPTH_STENCIL_ATTACHMENT;
   }
   if (HasFlag(usage, TextureUsage::Storage)) {
      bits |= nri::TextureUsageBits::SHADER_RESOURCE_STORAGE;
   }
   return bits;
}

}


uint32_t
GetFullMipCount(const uint32_t width, const uint32_t height) {
   // The number of times the larger dimension can be halved before reaching 1, plus one for
   // the full-size level: floor(log2(max)) + 1, which is the bit width of max.
   return static_cast<uint32_t>(std::bit_width(std::max({width, height, 1u})));
}


Texture::Texture(GraphicsDevice& device, const TextureSettings& settings)
: m_Device(&device)
, m_Settings(settings) {
   if (settings.width == 0 || settings.height == 0) {
      throw std::invalid_argument("TextureSettings::width and height must be non-zero");
   }
   if (settings.format == Format::Unknown) {
      throw std::invalid_argument("TextureSettings::format must be set");
   }
   if (HasFlag(settings.usage, TextureUsage::DepthAttachment) != IsDepthFormat(settings.format)) {
      throw std::invalid_argument("TextureUsage::DepthAttachment requires a depth format, and depth formats require DepthAttachment usage");
   }
   if (settings.mipCount == 0 || settings.mipCount > GetFullMipCount(settings.width, settings.height)) {
      throw std::invalid_argument(std::format("A {}x{} texture can have 1 to {} mip levels, not {}", settings.width, settings.height, GetFullMipCount(settings.width, settings.height), settings.mipCount));
   }
   if (settings.isCube && settings.width != settings.height) {
      throw std::invalid_argument(std::format("Cube map faces must be square, not {}x{}", settings.width, settings.height));
   }
   if (settings.layerCount == 0) {
      throw std::invalid_argument("TextureSettings::layerCount must be at least 1");
   }
   if (settings.layerCount > 1 && !settings.isArray) {
      throw std::invalid_argument(std::format("A texture with {} layers must have TextureSettings::isArray set", settings.layerCount));
   }
   if (settings.sampleCount != 1 && settings.sampleCount != 2 && settings.sampleCount != 4 && settings.sampleCount != 8) {
      throw std::invalid_argument(std::format("TextureSettings::sampleCount must be 1, 2, 4 or 8, not {}", settings.sampleCount));
   }
   if (settings.sampleCount > 1) {
      const bool isAttachmentOnly = settings.usage == TextureUsage::ColorAttachment || settings.usage == TextureUsage::DepthAttachment;
      if (!isAttachmentOnly || settings.mipCount != 1 || settings.layerCount != 1 || settings.isCube) {
         throw std::invalid_argument("A multisampled texture must be a single-level, single-layer color or depth attachment");
      }
   }

   const auto& nri = device.GetNri();

   if (IsBlockCompressedFormat(settings.format)) {
      // GPUs decode blocks as they sample, but cannot write them.
      if (settings.usage != TextureUsage::ShaderResource) {
         throw std::invalid_argument("Block-compressed textures can only have TextureUsage::ShaderResource");
      }
      // D3D12 requires it; Vulkan does not, but matching the stricter API keeps assets
      // portable.
      if (settings.width % 4 != 0 || settings.height % 4 != 0) {
         throw std::invalid_argument(std::format("A block-compressed texture must be a multiple of 4 texels in size, not {}x{}", settings.width, settings.height));
      }
      if (!nri.GetDeviceDesc(device.GetDevice()).features.textureCompressionBC) {
         throw std::runtime_error("The graphics device does not support block-compressed (BC) textures");
      }
   }

   nri::TextureDesc desc = {};
   desc.type = nri::TextureType::TEXTURE_2D;
   desc.usage = ToNri(settings.usage);
   desc.format = ToNri(settings.format);
   desc.width = ToNriDim(settings.width);
   desc.height = ToNriDim(settings.height);
   desc.depth = 1;
   desc.mipNum = static_cast<nri::Dim_t>(settings.mipCount);
   // A cube map is a 2D texture with six array layers per cube; only its views make it a
   // cube.
   const uint32_t layerNum = settings.isCube ? 6 * settings.layerCount : settings.layerCount;
   desc.layerNum = static_cast<nri::Dim_t>(layerNum);
   desc.sampleNum = static_cast<nri::Sample_t>(settings.sampleCount);
   CheckNri(nri.CreateTexture(device.GetDevice(), desc, m_Texture), "CreateTexture");

   // As in Buffer, release what has been created so far if a later step throws.
   try {
      nri::ResourceGroupDesc resourceGroupDesc = {};
      resourceGroupDesc.memoryLocation = nri::MemoryLocation::DEVICE;
      resourceGroupDesc.textures = &m_Texture;
      resourceGroupDesc.textureNum = 1;

      m_Memory.resize(nri.CalculateAllocationNumber(device.GetDevice(), resourceGroupDesc), nullptr);
      CheckNri(nri.AllocateAndBindMemory(device.GetDevice(), resourceGroupDesc, m_Memory.data()), "AllocateAndBindMemory");

      // A depth texture's shader resource view keeps its depth format. NRI translates it for
      // each API: D3D12 creates such textures typeless and views their depth as R32_FLOAT,
      // and Vulkan views the depth aspect.
      //
      // mipNum and layerNum of REMAINING (zero) mean "all of them". The shader resource view
      // covers every mip level and layer; the attachment views one layer of the first mip
      // level each, as rendering writes one level of one layer at a time.
      const auto cubeType = settings.isArray ? nri::TextureView::TEXTURE_CUBE_ARRAY : nri::TextureView::TEXTURE_CUBE;
      const auto flatType = settings.isArray ? nri::TextureView::TEXTURE_ARRAY : nri::TextureView::TEXTURE;
      const auto shaderResourceType = settings.isCube ? cubeType : flatType;
      if (HasFlag(settings.usage, TextureUsage::ShaderResource)) {
         const nri::TextureViewDesc viewDesc = {.texture = m_Texture, .type = shaderResourceType, .format = desc.format};
         CheckNri(nri.CreateTextureView(viewDesc, m_ShaderResourceView), "CreateTextureView");
      }
      // Single-level views for compute passes (see "Storage textures and mip levels" in the
      // header). A cube's storage view is a 2D array of its six faces: storage textures
      // are written by texel coordinates, which cube views do not have.
      if (HasFlag(settings.usage, TextureUsage::Storage)) {
         const auto storageType = (settings.isCube || settings.isArray) ? nri::TextureView::STORAGE_TEXTURE_ARRAY : nri::TextureView::STORAGE_TEXTURE;
         for (uint32_t mipLevel = 0; mipLevel < settings.mipCount; ++mipLevel) {
            const auto mip = static_cast<nri::Dim_t>(mipLevel);
            const nri::TextureViewDesc storageDesc = {.texture = m_Texture, .type = storageType, .format = desc.format, .mipOffset = mip, .mipNum = 1};
            CheckNri(nri.CreateTextureView(storageDesc, m_StorageViews.emplace_back()), "CreateTextureView");
            if (HasFlag(settings.usage, TextureUsage::ShaderResource)) {
               const nri::TextureViewDesc mipDesc = {.texture = m_Texture, .type = shaderResourceType, .format = desc.format, .mipOffset = mip, .mipNum = 1};
               CheckNri(nri.CreateTextureView(mipDesc, m_MipShaderResourceViews.emplace_back()), "CreateTextureView");
            }
         }
      }
      const bool isColorAttachment = HasFlag(settings.usage, TextureUsage::ColorAttachment);
      if (isColorAttachment || HasFlag(settings.usage, TextureUsage::DepthAttachment)) {
         const auto attachmentType = isColorAttachment ? nri::TextureView::COLOR_ATTACHMENT : nri::TextureView::DEPTH_STENCIL_ATTACHMENT;
         for (uint32_t layer = 0; layer < layerNum; ++layer) {
            const nri::TextureViewDesc viewDesc = {.texture = m_Texture, .type = attachmentType, .format = desc.format, .mipNum = 1, .layerOffset = static_cast<nri::Dim_t>(layer), .layerNum = 1};
            CheckNri(nri.CreateTextureView(viewDesc, m_AttachmentViews.emplace_back()), "CreateTextureView");
         }
      }
   } catch (...) {
      Release();
      throw;
   }
}


Texture::Texture(GraphicsDevice& device, const TextureSettings& settings, const std::span<const std::byte> data)
: Texture(device, settings) {
   // From here on the object is fully constructed (the delegated constructor finished), so
   // if anything throws, the destructor releases the texture. A brand new texture is not in
   // use by the GPU, so uploading straight away is safe.
   Upload(data);
}


void
Texture::Upload(const std::span<const std::byte> data) {
   if (!HasFlag(m_Settings.usage, TextureUsage::ShaderResource)) {
      throw std::invalid_argument("Uploading to a texture requires TextureUsage::ShaderResource");
   }
   if (m_Settings.isCube || m_Settings.isArray) {
      throw std::invalid_argument("Cube maps and texture arrays cannot be uploaded to yet");
   }

   // NRI takes one subresource description per mip level, each pointing at that level's
   // texels. It copies the rows into a staging buffer with whatever row alignment the
   // graphics API requires, so the source rows can be tightly packed.
   //
   // For a block-compressed format a "row" is a row of blocks, each block covering
   // blockWidth x blockHeight texels in stride bytes. Plain formats are the case of 1x1
   // blocks. A level smaller than a block (the last levels of a mip chain) still takes a
   // whole block, hence rounding up.
   const auto* formatProps = nri::nriGetFormatProps(ToNri(m_Settings.format));
   std::vector<nri::TextureSubresourceUploadDesc> subresources;
   subresources.reserve(m_Settings.mipCount);
   std::size_t offset = 0;
   for (uint32_t mipLevel = 0; mipLevel < m_Settings.mipCount; ++mipLevel) {
      const uint32_t blocksWide = (GetMipDimension(m_Settings.width, mipLevel) + formatProps->blockWidth - 1) / formatProps->blockWidth;
      const uint32_t blocksHigh = (GetMipDimension(m_Settings.height, mipLevel) + formatProps->blockHeight - 1) / formatProps->blockHeight;
      const uint32_t rowPitch = blocksWide * formatProps->stride;
      const uint32_t slicePitch = rowPitch * blocksHigh;
      if (offset + slicePitch <= data.size()) {
         subresources.push_back({.slices = data.data() + offset, .sliceNum = 1, .rowPitch = rowPitch, .slicePitch = slicePitch});
      }
      offset += slicePitch;
   }
   if (data.size() != offset) {
      throw std::invalid_argument(std::format("Texture data is {} bytes, but a {}x{} {} texture with {} mip level(s) needs {}", data.size(), m_Settings.width, m_Settings.height, formatProps->name, m_Settings.mipCount, offset));
   }

   // NRI's upload starts with a barrier from "undefined", which neither waits for earlier
   // work nor keeps the old contents. That is why Upload is only safe while the GPU is not
   // using the texture: see the header.
   nri::TextureUploadDesc uploadDesc = {};
   uploadDesc.subresources = subresources.data();
   uploadDesc.texture = m_Texture;
   uploadDesc.after = {nri::AccessBits::SHADER_RESOURCE, nri::Layout::SHADER_RESOURCE, nri::StageBits::VERTEX_SHADER | nri::StageBits::FRAGMENT_SHADER | nri::StageBits::COMPUTE_SHADER};
   CheckNri(m_Device->GetNri().UploadData(m_Device->GetGraphicsQueue(), &uploadDesc, 1, nullptr, 0), "UploadData");
}


Texture::~Texture() {
   Release();
}


Texture::Texture(Texture&& other) noexcept
: m_Device(std::exchange(other.m_Device, nullptr))
, m_Texture(std::exchange(other.m_Texture, nullptr))
, m_ShaderResourceView(std::exchange(other.m_ShaderResourceView, nullptr))
, m_AttachmentViews(std::exchange(other.m_AttachmentViews, {}))
, m_MipShaderResourceViews(std::exchange(other.m_MipShaderResourceViews, {}))
, m_StorageViews(std::exchange(other.m_StorageViews, {}))
, m_Memory(std::exchange(other.m_Memory, {}))
, m_Settings(std::exchange(other.m_Settings, {})) {}


Texture&
Texture::operator=(Texture&& other) noexcept {
   if (this != &other) {
      Release();
      m_Device = std::exchange(other.m_Device, nullptr);
      m_Texture = std::exchange(other.m_Texture, nullptr);
      m_ShaderResourceView = std::exchange(other.m_ShaderResourceView, nullptr);
      m_AttachmentViews = std::exchange(other.m_AttachmentViews, {});
      m_MipShaderResourceViews = std::exchange(other.m_MipShaderResourceViews, {});
      m_StorageViews = std::exchange(other.m_StorageViews, {});
      m_Memory = std::exchange(other.m_Memory, {});
      m_Settings = std::exchange(other.m_Settings, {});
   }
   return *this;
}


uint32_t
Texture::GetWidth() const {
   return m_Settings.width;
}


uint32_t
Texture::GetHeight() const {
   return m_Settings.height;
}


Format
Texture::GetFormat() const {
   return m_Settings.format;
}


TextureUsage
Texture::GetUsage() const {
   return m_Settings.usage;
}


uint32_t
Texture::GetMipCount() const {
   return m_Settings.mipCount;
}


uint32_t
Texture::GetLayerCount() const {
   return m_Settings.layerCount;
}


uint32_t
Texture::GetSampleCount() const {
   return m_Settings.sampleCount;
}


bool
Texture::IsCube() const {
   return m_Settings.isCube;
}


RenderTarget
Texture::GetRenderTarget(const uint32_t layer) const {
   PKZL_CORE_ASSERT(!m_AttachmentViews.empty(), "Only textures with ColorAttachment or DepthAttachment usage can be rendered into");
   PKZL_CORE_ASSERT(layer < m_AttachmentViews.size(), "The texture has no such layer");
   return RenderTarget(*m_AttachmentViews[layer], m_Settings.width, m_Settings.height);
}


nri::Texture&
Texture::GetNriTexture() const {
   return *m_Texture;
}


nri::Descriptor&
Texture::GetNriShaderResourceView() const {
   PKZL_CORE_ASSERT(m_ShaderResourceView, "Only textures with ShaderResource usage can be read by shaders");
   return *m_ShaderResourceView;
}


nri::Descriptor&
Texture::GetNriShaderResourceView(const uint32_t mipLevel) const {
   PKZL_CORE_ASSERT(mipLevel < m_MipShaderResourceViews.size(), "Single-level shader resource views need ShaderResource and Storage usage, and an existing mip level");
   return *m_MipShaderResourceViews[mipLevel];
}


nri::Descriptor&
Texture::GetNriStorageView(const uint32_t mipLevel) const {
   PKZL_CORE_ASSERT(mipLevel < m_StorageViews.size(), "Storage views need Storage usage, and an existing mip level");
   return *m_StorageViews[mipLevel];
}


// The caller is responsible for making sure the GPU is no longer using the texture.
void
Texture::Release() {
   if (!m_Device) {
      return;
   }
   const auto& nri = m_Device->GetNri();
   nri.DestroyDescriptor(m_ShaderResourceView);
   for (nri::Descriptor* view : m_AttachmentViews) {
      nri.DestroyDescriptor(view);
   }
   for (nri::Descriptor* view : m_MipShaderResourceViews) {
      nri.DestroyDescriptor(view);
   }
   for (nri::Descriptor* view : m_StorageViews) {
      nri.DestroyDescriptor(view);
   }
   nri.DestroyTexture(m_Texture);
   for (nri::Memory* memory : m_Memory) {
      nri.FreeMemory(memory);
   }
   m_ShaderResourceView = nullptr;
   m_AttachmentViews.clear();
   m_MipShaderResourceViews.clear();
   m_StorageViews.clear();
   m_Texture = nullptr;
   m_Memory.clear();
   m_Device = nullptr;
}

}
