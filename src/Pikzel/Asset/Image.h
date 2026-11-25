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

// How an image's texels are stored.
//
// RGBA8 is four 8-bit channels per texel. PNG, JPEG and TGA images are always expanded to
// it, whatever the file contained: one format keeps the importers simple, at the cost of
// memory for single-channel images and of precision for 16-bit ones.
//
// The BC (block compression) formats store the image in 4x4 texel blocks of fixed size,
// which GPUs decode in hardware as they sample, so the texture stays compressed in GPU
// memory as well as on disk:
//  - BC1: RGB with optional 1-bit alpha, 8 bytes per block (4 bits per texel, 1/8 of RGBA8).
//  - BC3: RGBA, 16 bytes per block: BC1-style color plus a separately compressed alpha.
//  - BC4: one channel (red), 8 bytes per block. Suits greyscale data such as roughness.
//  - BC5: two channels (red and green), 16 bytes per block: two BC4 blocks. Suits normal
//    maps, which store only x and y; shaders rebuild z (see Model.slang).
//  - BC7: RGBA, 16 bytes per block, with a much better (and much slower to encode) encoder
//    than BC1 or BC3.
// Block-compressed images come ready-made from DDS files: encoding them is the job of an
// offline tool, which the asset compiler may later gain (through KTX-Software).
//
// Whether the colors are sRGB is not part of the format but of colorSpace, as for RGBA8.
enum class ImageFormat : uint8_t {
   RGBA8,
   BC1,
   BC3,
   BC4,
   BC5,
   BC7,
};

constexpr bool
IsBlockCompressed(const ImageFormat format) {
   return format != ImageFormat::RGBA8;
}

// The size, in bytes, of mip levels [0, mipCount) of a width x height image in the given
// format, stored one after another. A block-compressed level always occupies whole blocks,
// so a 2x2 or 1x1 level still takes one block.
std::size_t GetImageSize(ImageFormat format, uint32_t width, uint32_t height, uint32_t mipCount);

// A decoded image held in CPU memory, ready to be uploaded to a texture.
//
// texels holds every mip level one after another, largest first, each level tightly packed
// rows (of texels, or of 4x4 blocks), top row first: the layout the Texture constructor
// expects.
struct ImageData {
   std::string name;
   uint32_t width = 0;
   uint32_t height = 0;
   uint32_t mipCount = 0;
   ColorSpace colorSpace = ColorSpace::Srgb;
   ImageFormat format = ImageFormat::RGBA8;
   std::vector<std::byte> texels;
};

// Decodes an image file held in memory. The file type is detected from the data itself.
//  - PNG, JPEG and TGA (which has no signature, so is tried last) decode to RGBA8 with a
//    single mip level.
//  - DDS files are read as they are, with the mip levels they contain. Block-compressed
//    data is kept compressed (BC1, BC3, BC4, BC5 or BC7); uncompressed 8-bit RGBA and BGRA
//    become RGBA8. Only 2D images are supported, not cube maps, arrays or volumes.
// colorSpace only labels the result: decoding does not change the values. Throws
// std::runtime_error if the data cannot be decoded.
ImageData DecodeImage(std::span<const std::byte> fileData, ColorSpace colorSpace);

// Encodes the top mip level of an RGBA8 image as a PNG file, for pictures the editor saves,
// such as a project's thumbnail. The values are stored as they are: PNG has no sRGB flag that
// readers agree on, and images are assumed to be sRGB, as colorSpace usually is. Throws
// std::runtime_error for an image of any other format, or if encoding fails.
std::vector<std::byte> EncodePng(const ImageData& image);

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

// Replaces a single-level RGBA8 image with a complete mip chain, down to 1x1.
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
