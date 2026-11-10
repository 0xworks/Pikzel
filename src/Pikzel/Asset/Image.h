#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace Pikzel {

// How an image's color values are encoded.
//
// Color images (base color, emissive) are authored in sRGB: their stored values are
// perceptually spaced, not proportional to light. Data images (normal maps, roughness,
// occlusion) store values that are used directly in shading maths, so they are linear.
// glTF does not label images either way; the importer decides from what each image is used
// for (see GltfImporter.h and FbxImporter.h). The distinction matters twice: when mip levels are generated
// (averaging must happen on linear values), and when the GPU texture format is chosen
// (*Srgb formats decode sRGB to linear as shaders sample them).
enum class ColorSpace : uint8_t {
   Linear,
   Srgb,
};

// A decoded image held in CPU memory, ready to be uploaded to a texture.
//
// Texels are always 8-bit RGBA, whatever the source file contained: one format keeps the
// importer and renderer simple, at the cost of memory for single-channel images and of
// precision for 16-bit ones. GPU-compressed formats (BC7 and friends, through KTX) are
// where texture storage will eventually go, and will replace this choice.
//
// texels holds every mip level one after another, largest first, each level tightly packed
// rows, top row first: the layout the Texture constructor expects.
struct ImageData {
   std::string name;
   uint32_t width = 0;
   uint32_t height = 0;
   uint32_t mipCount = 0;
   ColorSpace colorSpace = ColorSpace::Srgb;
   std::vector<std::byte> texels;
};

// Decodes a PNG, JPEG or TGA file held in memory into an RGBA8 image with a single mip
// level. The format is detected from the data itself (TGA, which has no signature, is tried
// last). colorSpace only labels the result: decoding
// does not change the values. Throws std::runtime_error if the data cannot be decoded.
ImageData DecodeImage(std::span<const std::byte> fileData, ColorSpace colorSpace);

// A decoded high dynamic range image, such as an environment map for image-based lighting.
//
// Ordinary images store values between 0 and 1. Light in the real world spans many orders
// of magnitude: the sun is hundreds of thousands of times brighter than a shadowed wall.
// HDR images store linear light values without an upper limit, here as 32-bit floats in
// RGBA order (alpha always 1), tightly packed rows, top row first, with a single mip level.
struct HdrImageData {
   uint32_t width = 0;
   uint32_t height = 0;
   std::vector<float> texels;
};

// Decodes a Radiance HDR (.hdr, RGBE) file held in memory. RGBE stores each texel as three
// 8-bit mantissas sharing one 8-bit exponent, a compact format that covers a huge range
// with about 1% precision, which is why it is the usual format for environment maps.
// Throws std::runtime_error if the data is not an HDR image or cannot be decoded.
HdrImageData DecodeHdrImage(std::span<const std::byte> fileData);

// Scales an HDR image down, keeping its proportions, so that it is no wider than maxWidth.
// Narrower images are left as they are. Each new texel is the average of the texels it
// covers (a box filter, as GenerateMipChain uses), which keeps the image's total light: a
// small, very bright sun becomes a larger, dimmer spot rather than disappearing.
void ShrinkHdrImage(HdrImageData& image, uint32_t maxWidth);

// Replaces a single-level image with a complete mip chain, down to 1x1.
//
// Each level is a box filter of the level above: every texel of the smaller level is the
// average of the texels it covers in the larger one. When a dimension is odd, a smaller
// texel covers fractional texels, which are weighted by how much of them it covers. The
// filtering is done in floating point on linear values (sRGB images are decoded first and
// re-encoded afterwards), and each level is built from the unrounded level above, so
// rounding errors do not accumulate down the chain.
//
// Colors are averaged weighted by alpha. Fully transparent texels often contain arbitrary
// color (commonly black), which would otherwise bleed into the visible edges of cut-out
// textures such as foliage as they are minified.
void GenerateMipChain(ImageData& image);

}
