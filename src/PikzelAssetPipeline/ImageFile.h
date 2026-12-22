#pragma once

#include "Pikzel/Asset/Image.h"

#include <cstddef>
#include <span>
#include <vector>

// Reading and writing image files. A running game needs none of it: its textures and environments
// are compiled assets, whose texels are stored as the GPU takes them.
namespace Pikzel {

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

// Decodes a Radiance HDR (.hdr, RGBE) file held in memory. RGBE stores each texel as three
// 8-bit mantissas sharing one 8-bit exponent, a compact format that covers a huge range
// with about 1% precision, which is why it is the usual format for environment maps.
// Throws std::runtime_error if the data is not an HDR image or cannot be decoded.
HdrImageData DecodeHdrImage(std::span<const std::byte> fileData);

}
