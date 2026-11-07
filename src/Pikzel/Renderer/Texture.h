#pragma once

#include "Pikzel/Renderer/Format.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace nri {
struct Descriptor;
struct Memory;
struct Texture;
}

namespace Pikzel {

class GraphicsDevice;
class RenderTarget;

// How a texture will be used. Flags can be combined, e.g. ColorAttachment | ShaderResource
// for a texture that is rendered into and later sampled.
enum class TextureUsage : uint32_t {
   None = 0,
   // Sampled (read) by shaders.
   ShaderResource = 1 << 0,
   // Rendered into as a color target.
   ColorAttachment = 1 << 1,
   // Used as a depth buffer.
   DepthAttachment = 1 << 2,
};

constexpr TextureUsage operator|(const TextureUsage lhs, const TextureUsage rhs) {
   return static_cast<TextureUsage>(static_cast<uint32_t>(lhs) | static_cast<uint32_t>(rhs));
}

constexpr bool HasFlag(const TextureUsage usage, const TextureUsage flag) {
   return (static_cast<uint32_t>(usage) & static_cast<uint32_t>(flag)) != 0;
}

struct TextureSettings {
   uint32_t width = 0;
   uint32_t height = 0;
   Format format = Format::Unknown;
   TextureUsage usage = TextureUsage::ShaderResource;

   // Number of mip levels: 1 for just the full-size image, up to GetFullMipCount() for a
   // complete chain down to 1x1.
   uint32_t mipCount = 1;
};

// The number of mip levels in a complete chain for a width x height texture: each level
// halves the previous one (rounding down, never below 1) until both dimensions reach 1.
// For example 256x64 has 9 levels: 256x64, 128x32, ... 2x1, 1x1.
uint32_t GetFullMipCount(uint32_t width, uint32_t height);

// The size of one dimension of mip level mipLevel, given the full-size dimension.
constexpr uint32_t GetMipDimension(const uint32_t dimension, const uint32_t mipLevel) {
   const uint32_t mipDimension = dimension >> mipLevel;
   return mipDimension > 0 ? mipDimension : 1;
}

// A 2D GPU texture, the memory backing it, and the views (descriptors) through which it is
// used.
//
// A GPU never accesses a texture directly: shaders read it through a shader resource view,
// and rendering writes it through an attachment view. Views also fix how the texels are
// interpreted, which is how an sRGB texture is decoded to linear values when sampled.
// Texture creates the views its usage needs.
//
// Color textures (albedo, UI) should use an *Srgb format, so that shaders receive linear
// values and filtering happens in linear space. Data textures (normal maps, roughness)
// hold values that are already linear and use *Unorm formats.
//
// Mip levels
// ----------
// A texture can have a chain of mip levels, each half the size of the one before. When a
// texture is drawn smaller than its full size, the GPU samples the level whose texels best
// match the size of a pixel on screen. Without mips, a minified texture is sampled sparsely
// and shimmers (aliases) as the camera moves; mips also improve cache use, because nearby
// pixels read nearby texels. The chain costs a third more memory.
//
// Texture does not generate mip levels itself: the caller uploads them all. They are
// generated on the CPU when assets are imported (see Asset/Image.h), as an asset compiler
// would do offline. Textures have no array layers yet.
class Texture {
public:
   // Creates a texture with undefined contents, for example a render target or depth
   // buffer that will be cleared before use.
   Texture(GraphicsDevice& device, const TextureSettings& settings);

   // Creates a texture and uploads data into it. data holds every mip level one after
   // another, largest first; each level is tightly packed rows of texels, top row first, in
   // the texture's format. The texture is left ready to be sampled by shaders, so
   // settings.usage must include ShaderResource. Like Buffer's initial upload, this waits
   // for the GPU to finish.
   Texture(GraphicsDevice& device, const TextureSettings& settings, std::span<const std::byte> data);

   ~Texture();

   Texture(const Texture&) = delete;
   Texture& operator=(const Texture&) = delete;
   Texture(Texture&& other) noexcept;
   Texture& operator=(Texture&& other) noexcept;

   uint32_t GetWidth() const;
   uint32_t GetHeight() const;
   Format GetFormat() const;
   TextureUsage GetUsage() const;
   uint32_t GetMipCount() const;

   // The texture as a target for rendering. Requires ColorAttachment or DepthAttachment usage.
   RenderTarget GetRenderTarget() const;

   // Renderer internal.
   nri::Texture& GetNriTexture() const;
   nri::Descriptor& GetNriShaderResourceView() const;

private:
   void Release();

   GraphicsDevice* m_Device = nullptr;
   nri::Texture* m_Texture = nullptr;
   nri::Descriptor* m_ShaderResourceView = nullptr;
   nri::Descriptor* m_AttachmentView = nullptr;
   std::vector<nri::Memory*> m_Memory;
   TextureSettings m_Settings;
};

}
