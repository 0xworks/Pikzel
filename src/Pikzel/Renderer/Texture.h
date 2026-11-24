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
   // Used as a depth buffer. Combined with ShaderResource, the depth can also be sampled
   // afterwards, as a shadow map is: shaders see one float channel, the stored depth.
   DepthAttachment = 1 << 2,
   // Written (and read) by compute shaders as a storage texture (RWTexture2D, an unordered
   // access view in D3D12 terms), one mip level at a time.
   Storage = 1 << 3,
};

constexpr TextureUsage
operator|(const TextureUsage lhs, const TextureUsage rhs) {
   return static_cast<TextureUsage>(static_cast<uint32_t>(lhs) | static_cast<uint32_t>(rhs));
}

constexpr bool
HasFlag(const TextureUsage usage, const TextureUsage flag) {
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

   // The number of array layers: images of the same size and format, stored together and
   // selected by index in shaders. For a cube map, the number of cubes, each of six faces.
   // More than one requires isArray. See "Texture arrays".
   uint32_t layerCount = 1;

   // Whether shaders see the texture as an array (Texture2DArray, or TextureCubeArray for
   // cube maps). The shader's declaration must match, so this is explicit rather than
   // following from layerCount: an array can have a single layer, for example when the
   // number of layers depends on the scene and happens to be one.
   bool isArray = false;

   // A cube map: six square faces, sampled by direction rather than by coordinates (see
   // Texture). width and height must be equal.
   bool isCube = false;

   // Samples per texel: 1, or 2, 4 or 8 for a multisampled render target (see
   // "Multisampling"). A multisampled texture can only be rendered into and resolved, so it
   // must have a single mip level and layer and only attachment usage.
   uint32_t sampleCount = 1;
};

// The number of mip levels in a complete chain for a width x height texture: each level
// halves the previous one (rounding down, never below 1) until both dimensions reach 1.
// For example 256x64 has 9 levels: 256x64, 128x32, ... 2x1, 1x1.
uint32_t GetFullMipCount(uint32_t width, uint32_t height);

// The size of one dimension of mip level mipLevel, given the full-size dimension.
constexpr uint32_t
GetMipDimension(const uint32_t dimension, const uint32_t mipLevel) {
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
// Texture does not generate mip levels itself. The caller uploads them all (asset images
// get theirs on the CPU when imported, see Asset/Image.h), or writes them with compute
// shaders.
//
// Cube maps
// ---------
// A cube map is six square faces (array layers, in the order +X, -X, +Y, -Y, +Z, -Z) that
// together surround a point. Shaders sample it with a direction instead of texture
// coordinates (TextureCube in Slang), and the GPU picks the face and filters across face
// edges. That makes cube maps the usual way of storing everything visible from a point, such
// as the environment used for image-based lighting.
//
// Texture arrays
// --------------
// A texture with several layers holds one image per layer, all of the same size. Shaders see
// it as one Texture2DArray and pick a layer with a third texture coordinate, so a single
// descriptor binds them all. Filtering never crosses from one layer into the next. Shadow
// cascades are the first use: one depth map per cascade (see ShadowCascades.h).
//
// Each layer can be rendered into on its own: GetRenderTarget(layer) is a view of just that
// layer. Transitions (CommandList::TransitionTexture) cover every layer at once.
//
// Cube maps can be arrays too, of whole cubes. Each face is still a layer of the underlying
// texture, so face f of cube c is layer 6 * c + f, and that is the layer GetRenderTarget
// takes. Rendering into a cube map one face at a time is how point light shadow maps are
// made.
//
// Storage textures and mip levels
// -------------------------------
// Compute shaders write a storage texture one mip level at a time: GetNriStorageView(mip)
// is a view of a single level (all six faces, as an RWTexture2DArray, for a cube). Building
// a mip chain on the GPU also means reading level N - 1 while writing level N. The two
// levels are then in different states (see CommandList::TransitionTexture), and a view must
// only cover subresources in the state it is used in, so storage textures also get a
// shader resource view of each single mip level.
//
// Multisampling
// -------------
// A multisampled texture stores several samples per texel, at different positions inside
// it. The rasteriser tests each triangle's coverage and depth at every sample, but runs the
// fragment shader once per pixel and writes its result to every covered sample, so edges
// get several samples' worth of anti-aliasing for little more than the cost of the extra
// memory. Before the image can be sampled or shown, it is resolved into an ordinary
// texture: each texel's samples are combined into one value (see
// RenderPassSettings::colorResolveTarget). Shaders could read individual samples
// (Texture2DMS), but nothing needs that yet, so multisampled textures are attachments only.
class Texture {
public:
   // Creates a texture with undefined contents, for example a render target or depth
   // buffer that will be cleared before use.
   Texture(GraphicsDevice& device, const TextureSettings& settings);

   // Creates a texture and uploads data into it. data holds every mip level one after
   // another, largest first; each level is tightly packed rows of texels (or of 4x4 blocks,
   // for a block-compressed format), top row first, in the texture's format. The texture
   // is left ready to be sampled by shaders, so settings.usage must include
   // ShaderResource. Like Buffer's initial upload, this waits for the GPU to finish. Not
   // available for cube maps yet.
   Texture(GraphicsDevice& device, const TextureSettings& settings, std::span<const std::byte> data);

   ~Texture();

   // Replaces the texture's contents, every mip level, laid out as for the constructor
   // above, and leaves it ready to be sampled. It waits for the GPU to finish the upload,
   // and does not wait for earlier work: the caller must make sure no frame still in flight
   // uses the texture (GraphicsDevice::WaitIdle does). Meant for rare updates, such as a
   // UI font atlas gaining glyphs; not for streaming data every frame.
   void Upload(std::span<const std::byte> data);

   Texture(const Texture&) = delete;
   Texture& operator=(const Texture&) = delete;
   Texture(Texture&& other) noexcept;
   Texture& operator=(Texture&& other) noexcept;

   uint32_t GetWidth() const;
   uint32_t GetHeight() const;
   Format GetFormat() const;
   TextureUsage GetUsage() const;
   uint32_t GetMipCount() const;
   uint32_t GetLayerCount() const;
   uint32_t GetSampleCount() const;
   bool IsCube() const;

   // One layer of the texture (its first mip level) as a target for rendering. Requires
   // ColorAttachment or DepthAttachment usage. For a cube map, layer 6 * cube + face.
   RenderTarget GetRenderTarget(uint32_t layer = 0) const;

   // Renderer internal.
   nri::Texture& GetNriTexture() const;
   // All mip levels. Requires ShaderResource usage.
   nri::Descriptor& GetNriShaderResourceView() const;
   // A single mip level. Requires ShaderResource and Storage usage.
   nri::Descriptor& GetNriShaderResourceView(uint32_t mipLevel) const;
   // A single mip level. Requires Storage usage.
   nri::Descriptor& GetNriStorageView(uint32_t mipLevel) const;

private:
   void Release();

   GraphicsDevice* m_Device = nullptr;
   nri::Texture* m_Texture = nullptr;
   nri::Descriptor* m_ShaderResourceView = nullptr;
   // One per layer.
   std::vector<nri::Descriptor*> m_AttachmentViews;
   std::vector<nri::Descriptor*> m_MipShaderResourceViews;
   std::vector<nri::Descriptor*> m_StorageViews;
   std::vector<nri::Memory*> m_Memory;
   TextureSettings m_Settings;
};

}
