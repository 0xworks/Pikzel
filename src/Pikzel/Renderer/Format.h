#pragma once

#include <cstdint>

namespace Pikzel {

// Data formats for textures, render targets and vertex attributes.
//
// This is deliberately a small subset of what GPUs support: formats are added when the
// engine needs them. Names follow the usual graphics convention of channels, then bits
// per channel, then how the bits are interpreted:
//  - Float: IEEE floating point
//  - Unorm: unsigned integer mapped to [0, 1]
//  - Srgb:  as Unorm, but the GPU converts from sRGB to linear when reading and back
//           when writing
//  - Uint:  unsigned integer, read and written as it is
enum class Format : uint8_t {
   Unknown,

   // Typically vertex attributes
   R32Float,
   RG32Float,
   RGB32Float,
   RGBA32Float,

   // Typically textures and render targets
   RGBA8Unorm,
   RGBA8Srgb,
   BGRA8Unorm,
   BGRA8Srgb,
   RGB10A2Unorm,
   RGBA16Float,
   // One channel: ambient occlusion.
   R8Unorm,

   // Integer render targets, holding values that are not colors: the editor's entity ids,
   // for picking. Integer targets cannot be blended or filtered.
   R32Uint,

   // Depth buffers
   D32Float,

   // Block-compressed textures, which can only be sampled (see ImageFormat in
   // Asset/Image.h for what each holds). They store 4x4 texel blocks, so the full-size
   // level must be a whole number of blocks.
   BC1Unorm,
   BC1Srgb,
   BC3Unorm,
   BC3Srgb,
   BC4Unorm,
   BC5Unorm,
   BC7Unorm,
   BC7Srgb,
};

constexpr bool
IsDepthFormat(const Format format) {
   return format == Format::D32Float;
}

constexpr bool
IsBlockCompressedFormat(const Format format) {
   return format >= Format::BC1Unorm && format <= Format::BC7Srgb;
}

}
