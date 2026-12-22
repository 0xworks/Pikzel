#pragma once

#include "Pikzel/Asset/Image.h"

#include <cstdint>

namespace Pikzel {

// How a texture is block-compressed when it is compiled (see ImageFormat for what that means).
// Both formats take 16 bytes per 4x4 block, a quarter of RGBA8.
enum class TextureCompression : uint8_t {
   // Normal map for a linear image that is named as one and holds one, and Standard for any other.
   Automatic,
   // Left as RGBA8, exact. For images whose errors would show, such as gradients and lookup
   // tables.
   None,
   // BC7: colors and packed data, with alpha.
   Standard,
   // BC5: the x and y of a tangent-space normal map, which its shader rebuilds z from. Each has a
   // block's 8 bytes to itself, so they come out much closer than in BC7, which fits all four
   // channels into 16. Blue and alpha are dropped, so it suits nothing else.
   NormalMap,
};

// Whether an image can be block-compressed: it is not already, and its size is a multiple of 4
// each way, which D3D12 requires of the full-size level.
bool CanCompress(const ImageData& image);

// Whether an image holds a tangent-space normal map: linear and opaque, with each texel's blue
// the z that its red and green give a unit normal. This is what NormalMap compression can drop.
// Looks at the largest mip level only.
bool IsNormalMap(const ImageData& image);

// Compresses every mip level of image, which must satisfy CanCompress, to BC7 or BC5. compression
// is Standard or NormalMap: choosing between them takes more than the image (see
// AssetDatabase.cpp).
//
// Slow, at up to half a second per million texels, so it belongs in the asset compiler, not in
// a running game. It can run on any number of threads at once, each with its own image.
void CompressImage(ImageData& image, TextureCompression compression);

}
