#pragma once

#include "Pikzel/Renderer/CompareOp.h"

#include <cstdint>
#include <optional>

namespace nri {
struct Descriptor;
}

namespace Pikzel {

class GraphicsDevice;

// How texels are combined when a texture is sampled between texel centres, or at a
// different size from the one it is displayed at.
enum class Filter : uint8_t {
   // The closest texel: blocky when magnified, but exact. Suits pixel art and lookup tables.
   Nearest,
   // A weighted average of the nearest texels (bilinear, and trilinear between mip levels).
   Linear,
};

// What texture coordinates outside [0, 1] read.
enum class AddressMode : uint8_t {
   // The texture tiles.
   Repeat,
   // The texture tiles, flipping every other copy.
   MirroredRepeat,
   // The edge texels extend outwards.
   ClampToEdge,
   // Everything outside the texture reads SamplerSettings::borderColor.
   ClampToBorder,
};

// The value read outside a texture with AddressMode::ClampToBorder. Only these three are
// offered because every API supports them without extensions (arbitrary colors need
// VK_EXT_custom_border_color on Vulkan). For a depth texture, black reads as depth 0 and
// white as depth 1.
enum class BorderColor : uint8_t {
   TransparentBlack,
   OpaqueBlack,
   OpaqueWhite,
};

struct SamplerSettings {
   Filter filter = Filter::Linear;
   AddressMode addressMode = AddressMode::Repeat;
   BorderColor borderColor = BorderColor::TransparentBlack;

   // Anisotropic filtering keeps textures sharp when seen at a glancing angle, by taking up
   // to this many samples along the direction the texture is stretched. 1 disables it; 16 is
   // the usual hardware maximum.
   uint32_t maxAnisotropy = 1;

   // Makes this a comparison sampler, for depth textures. Instead of returning texels, a
   // comparison sampler compares a reference value given by the shader with each texel it
   // reads ("reference <op> texel"), and returns the fraction of comparisons that pass. In
   // Slang it is a SamplerComparisonState, used with Texture2D::SampleCmp().
   //
   // This is how shadow maps are usually sampled: the reference is the depth of the point
   // being shaded, as seen from the light, and the result says how lit it is. With
   // Filter::Linear the GPU compares the four nearest texels and blends the results
   // bilinearly, which softens the stair-stepped edges a single comparison would give.
   // Note that it filters the results, not the depths: averaging depths across a shadow
   // edge and then comparing would give a depth that belongs to neither surface.
   //
   // With reversed-Z (near is greater), a point is lit when it is at least as near to the
   // light as the shadow map's depth, so shadow map comparisons use CompareOp::GreaterEqual.
   std::optional<CompareOp> compareOp;
};

// The state that controls how shaders read textures: filtering and addressing.
//
// Samplers are separate objects from textures, in Slang (SamplerState) as in Vulkan and
// D3D12, so a handful of samplers can serve every texture in a scene. Like a texture view,
// a sampler is a descriptor, and shaders reach it through a DescriptorSet.
class Sampler {
public:
   Sampler(GraphicsDevice& device, const SamplerSettings& settings = {});
   ~Sampler();

   Sampler(const Sampler&) = delete;
   Sampler& operator=(const Sampler&) = delete;
   Sampler(Sampler&& other) noexcept;
   Sampler& operator=(Sampler&& other) noexcept;

   // Renderer internal.
   nri::Descriptor& GetNriSampler() const;

private:
   void Release();

   GraphicsDevice* m_Device = nullptr;
   nri::Descriptor* m_Sampler = nullptr;
};

}
