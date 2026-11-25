#include "Pikzel/Asset/Image.h"
#include "Pikzel/Renderer/Color.h"
#include "Pikzel/Renderer/Texture.h"

// stb_image is a single-header library: exactly one source file defines
// STB_IMAGE_IMPLEMENTATION before including it, which compiles the implementation there.
// Only the decoders the engine needs are built (PNG and JPEG for glTF, TGA as well for FBX,
// Radiance HDR for environment maps), and only decoding from memory.
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_TGA
#define STBI_ONLY_HDR
#define STBI_NO_STDIO
#include <stb_image.h>

// stb_image_write, its encoding counterpart, likewise compiled here once. Only PNG is used, for
// pictures the editor saves (see EncodePng), written to memory rather than to a file so that
// files are written the engine's way (Filesystem::WriteFile), with its handling of paths.
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include <stb_image_write.h>

// Likewise dds-ktx, compiled here once. It asserts when a file is shorter than its header
// says, before reporting the missing data as a null pointer. A malformed file is bad input
// rather than a programming error, so the assertion is disabled and DecodeDds checks every
// level itself.
#define DDSKTX_IMPLEMENT
#define ddsktx_assert(condition) ((void)0)
#include <dds-ktx.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <memory>
#include <stdexcept>
#include <utility>

namespace Pikzel {

namespace {

constexpr uint32_t s_Channels = 4;


// One source texel contributing to a destination texel, along one axis.
struct Tap {
   uint32_t index = 0;
   float weight = 0.0f;
};


// For each texel of a destination row (or column) of size destinationSize, lists the source
// texels it covers and how much of each. Destination texel i covers the source interval
// [i * scale, (i + 1) * scale), where scale = sourceSize / destinationSize. When halving an
// even size that is exactly two texels, each weighted 1/2. When halving an odd size, for
// example 5 -> 2, each destination texel covers 2.5 source texels, so the middle source
// texel is shared between both.
std::vector<std::vector<Tap>>
ComputeTaps(const uint32_t sourceSize, const uint32_t destinationSize) {
   const double scale = static_cast<double>(sourceSize) / destinationSize;
   std::vector<std::vector<Tap>> taps(destinationSize);
   for (uint32_t i = 0; i < destinationSize; ++i) {
      const double begin = i * scale;
      const double end = (i + 1) * scale;
      const auto last = std::min(static_cast<uint32_t>(std::ceil(end)), sourceSize);
      for (auto j = static_cast<uint32_t>(begin); j < last; ++j) {
         const double overlap = std::min(end, j + 1.0) - std::max(begin, static_cast<double>(j));
         if (overlap > 0.0) {
            taps[i].push_back({j, static_cast<float>(overlap / scale)});
         }
      }
   }
   return taps;
}


// Averages one mip level (linear RGBA floats) down to the next.
std::vector<float>
Downsample(const std::vector<float>& source, const uint32_t sourceWidth, const uint32_t sourceHeight, const uint32_t width, const uint32_t height) {
   const auto tapsX = ComputeTaps(sourceWidth, width);
   const auto tapsY = ComputeTaps(sourceHeight, height);

   std::vector<float> result(static_cast<std::size_t>(width) * height * s_Channels);
   for (uint32_t y = 0; y < height; ++y) {
      for (uint32_t x = 0; x < width; ++x) {
         // Color is accumulated premultiplied by alpha, then divided by the total alpha, so
         // that each source texel contributes color in proportion to how visible it is.
         float color[3] = {};
         float plainColor[3] = {};
         float alpha = 0.0f;
         for (const Tap& tapY : tapsY[y]) {
            for (const Tap& tapX : tapsX[x]) {
               const float weight = tapX.weight * tapY.weight;
               const float* texel = &source[(static_cast<std::size_t>(tapY.index) * sourceWidth + tapX.index) * s_Channels];
               for (int c = 0; c < 3; ++c) {
                  color[c] += weight * texel[3] * texel[c];
                  plainColor[c] += weight * texel[c];
               }
               alpha += weight * texel[3];
            }
         }

         float* out = &result[(static_cast<std::size_t>(y) * width + x) * s_Channels];
         for (int c = 0; c < 3; ++c) {
            // Where everything covered is fully transparent there is no visible color to
            // preserve, so fall back to the plain average.
            out[c] = alpha > 0.0f ? color[c] / alpha : plainColor[c];
         }
         out[3] = alpha;
      }
   }
   return result;
}


uint8_t
Quantize(const float value) {
   return static_cast<uint8_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
}


// The bytes in one 4x4 block of a block-compressed format.
uint32_t
GetBlockSize(const ImageFormat format) {
   switch (format) {
      case ImageFormat::BC1:
      case ImageFormat::BC4:
         return 8;
      case ImageFormat::BC3:
      case ImageFormat::BC5:
      case ImageFormat::BC7:
         return 16;
      case ImageFormat::RGBA8:
         break;
   }
   assert(false && "Not a block-compressed format");
   return 0;
}


bool
IsDds(const std::span<const std::byte> fileData) {
   return fileData.size() >= 4 && std::memcmp(fileData.data(), "DDS ", 4) == 0;
}


// Reads a DDS file's mip levels as they are stored. The texel data is copied, not decoded:
// the GPU decodes block-compressed formats itself (see ImageFormat).
ImageData
DecodeDds(const std::span<const std::byte> fileData, const ColorSpace colorSpace) {
   const int fileSize = static_cast<int>(fileData.size());
   ddsktx_texture_info info = {};
   ddsktx_error error = {};
   if (!ddsktx_parse(&info, fileData.data(), fileSize, &error)) {
      throw std::runtime_error(std::format("Failed to read DDS file: {}", error.msg));
   }
   if ((info.flags & DDSKTX_TEXTURE_FLAG_CUBEMAP) || (info.flags & DDSKTX_TEXTURE_FLAG_VOLUME) || info.num_layers > 1) {
      throw std::runtime_error("Only 2D DDS images are supported, not cube maps, arrays or volumes");
   }

   ImageData image;
   image.colorSpace = colorSpace;
   bool isBgra = false;
   switch (info.format) {
      case DDSKTX_FORMAT_BC1:
         image.format = ImageFormat::BC1;
         break;
      case DDSKTX_FORMAT_BC3:
         image.format = ImageFormat::BC3;
         break;
      case DDSKTX_FORMAT_BC4:
         image.format = ImageFormat::BC4;
         break;
      case DDSKTX_FORMAT_BC5:
         image.format = ImageFormat::BC5;
         break;
      case DDSKTX_FORMAT_BC7:
         image.format = ImageFormat::BC7;
         break;
      case DDSKTX_FORMAT_RGBA8:
         image.format = ImageFormat::RGBA8;
         break;
      case DDSKTX_FORMAT_BGRA8:
         image.format = ImageFormat::RGBA8;
         isBgra = true;
         break;
      default:
         throw std::runtime_error(std::format("DDS format {} is not supported", ddsktx_format_str(info.format)));
   }
   image.width = static_cast<uint32_t>(info.width);
   image.height = static_cast<uint32_t>(info.height);
   image.mipCount = std::min(static_cast<uint32_t>(info.num_mips), GetFullMipCount(image.width, image.height));

   if (IsBlockCompressed(image.format) && (image.width % 4 != 0 || image.height % 4 != 0)) {
      // D3D12 requires the full-size level of a block-compressed texture to be whole blocks.
      // An image of at most 4x4 texels with no smaller levels is a single block either way,
      // so it can simply be treated as 4x4: such images are placeholders (a flat normal map,
      // a constant color), and sampling the block's padding instead of stretching its used
      // texels makes no difference to them. Anything larger cannot be fixed without
      // decompressing it.
      if (image.width > 4 || image.height > 4 || image.mipCount > 1) {
         throw std::runtime_error(std::format("A {}x{} block-compressed DDS image is not a multiple of 4 texels in size, which GPUs do not all support", image.width, image.height));
      }
      image.width = 4;
      image.height = 4;
   }

   // Every level is checked to lie within the file: the header's claims cannot be trusted
   // more than the file's actual size.
   image.texels.reserve(GetImageSize(image.format, image.width, image.height, image.mipCount));
   for (uint32_t mip = 0; mip < image.mipCount; ++mip) {
      ddsktx_sub_data sub = {};
      ddsktx_get_sub(&info, &sub, fileData.data(), fileSize, 0, 0, static_cast<int>(mip));
      const std::size_t expectedSize = GetImageSize(image.format, GetMipDimension(image.width, mip), GetMipDimension(image.height, mip), 1);
      // Compared as addresses, since a pointer outside the file cannot be compared with one
      // inside it.
      const auto fileBegin = reinterpret_cast<std::uintptr_t>(fileData.data());
      const auto levelBegin = reinterpret_cast<std::uintptr_t>(sub.buff);
      if (static_cast<std::size_t>(sub.size_bytes) != expectedSize || levelBegin < fileBegin || levelBegin - fileBegin > fileData.size() || fileData.size() - (levelBegin - fileBegin) < expectedSize) {
         throw std::runtime_error(std::format("DDS mip level {} is missing or truncated", mip));
      }
      const auto level = fileData.subspan(levelBegin - fileBegin, expectedSize);
      image.texels.insert(image.texels.end(), level.begin(), level.end());
   }

   if (isBgra) {
      for (std::size_t i = 0; i < image.texels.size(); i += s_Channels) {
         std::swap(image.texels[i], image.texels[i + 2]);
      }
   }
   return image;
}

}


std::size_t
GetImageSize(const ImageFormat format, const uint32_t width, const uint32_t height, const uint32_t mipCount) {
   std::size_t size = 0;
   for (uint32_t mip = 0; mip < mipCount; ++mip) {
      const uint32_t mipWidth = GetMipDimension(width, mip);
      const uint32_t mipHeight = GetMipDimension(height, mip);
      if (IsBlockCompressed(format)) {
         size += std::size_t{(mipWidth + 3) / 4} * ((mipHeight + 3) / 4) * GetBlockSize(format);
      } else {
         size += std::size_t{mipWidth} * mipHeight * s_Channels;
      }
   }
   return size;
}


ImageData
DecodeImage(const std::span<const std::byte> fileData, const ColorSpace colorSpace) {
   if (fileData.size() > INT_MAX) {
      throw std::runtime_error(std::format("Image file is too large to decode ({} bytes)", fileData.size()));
   }
   if (IsDds(fileData)) {
      return DecodeDds(fileData, colorSpace);
   }

   int width = 0;
   int height = 0;
   int fileChannels = 0;
   // Asking for 4 channels makes stb_image expand grey and RGB images to RGBA (with alpha
   // 255), and reduce 16-bit PNGs to 8 bits.
   stbi_uc* pixels = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(fileData.data()), static_cast<int>(fileData.size()), &width, &height, &fileChannels, static_cast<int>(s_Channels));
   if (!pixels) {
      throw std::runtime_error(std::format("Failed to decode image: {}", stbi_failure_reason()));
   }
   const std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> owner(pixels, &stbi_image_free);

   ImageData image;
   image.width = static_cast<uint32_t>(width);
   image.height = static_cast<uint32_t>(height);
   image.mipCount = 1;
   image.colorSpace = colorSpace;
   const auto* bytes = reinterpret_cast<const std::byte*>(pixels);
   image.texels.assign(bytes, bytes + static_cast<std::size_t>(width) * height * s_Channels);
   return image;
}


std::vector<std::byte>
EncodePng(const ImageData& image) {
   if (image.format != ImageFormat::RGBA8 || image.width == 0 || image.height == 0 || image.width > INT_MAX / s_Channels || image.height > INT_MAX) {
      throw std::runtime_error("Only RGBA8 images can be saved as PNG");
   }
   const std::size_t levelSize = static_cast<std::size_t>(image.width) * image.height * s_Channels;
   if (image.texels.size() < levelSize) {
      throw std::runtime_error("The image has fewer texels than its size says");
   }

   // stb_image_write hands the encoded file over in pieces, to a callback.
   std::vector<std::byte> file;
   const auto append = [](void* context, void* data, const int size) {
      auto& output = *static_cast<std::vector<std::byte>*>(context);
      const auto* bytes = static_cast<const std::byte*>(data);
      output.insert(output.end(), bytes, bytes + size);
   };
   const int width = static_cast<int>(image.width);
   const int height = static_cast<int>(image.height);
   const int rowPitch = width * static_cast<int>(s_Channels);
   if (stbi_write_png_to_func(append, &file, width, height, static_cast<int>(s_Channels), image.texels.data(), rowPitch) == 0) {
      throw std::runtime_error("Failed to encode PNG image");
   }
   return file;
}


HdrImageData
DecodeHdrImage(const std::span<const std::byte> fileData) {
   if (fileData.size() > INT_MAX) {
      throw std::runtime_error(std::format("Image file is too large to decode ({} bytes)", fileData.size()));
   }
   const auto* data = reinterpret_cast<const stbi_uc*>(fileData.data());
   const auto size = static_cast<int>(fileData.size());

   // stb_image would also convert an ordinary image to floats, by undoing an assumed gamma,
   // but an 8-bit image cannot hold the range of light an environment map needs.
   if (!stbi_is_hdr_from_memory(data, size)) {
      throw std::runtime_error("Not a Radiance HDR image");
   }

   int width = 0;
   int height = 0;
   int fileChannels = 0;
   float* pixels = stbi_loadf_from_memory(data, size, &width, &height, &fileChannels, static_cast<int>(s_Channels));
   if (!pixels) {
      throw std::runtime_error(std::format("Failed to decode HDR image: {}", stbi_failure_reason()));
   }
   const std::unique_ptr<float, decltype(&stbi_image_free)> owner(pixels, &stbi_image_free);

   HdrImageData image;
   image.width = static_cast<uint32_t>(width);
   image.height = static_cast<uint32_t>(height);
   image.texels.assign(pixels, pixels + static_cast<std::size_t>(width) * height * s_Channels);
   return image;
}


void
ShrinkHdrImage(HdrImageData& image, const uint32_t maxWidth) {
   assert(maxWidth > 0);
   if (image.width <= maxWidth) {
      return;
   }
   // The height keeps the image's proportions, rounded to the nearest texel. Alpha is always
   // 1, so Downsample's alpha weighting leaves this a plain box filter.
   const uint32_t width = maxWidth;
   const auto height = std::max(static_cast<uint32_t>((static_cast<uint64_t>(image.height) * maxWidth + image.width / 2) / image.width), 1u);
   image.texels = Downsample(image.texels, image.width, image.height, width, height);
   image.width = width;
   image.height = height;
}


void
GenerateMipChain(ImageData& image) {
   assert(image.mipCount == 1 && "GenerateMipChain() expects an image with a single mip level");
   assert(image.format == ImageFormat::RGBA8 && "GenerateMipChain() cannot filter block-compressed images");
   assert(image.texels.size() == static_cast<std::size_t>(image.width) * image.height * s_Channels);

   const uint32_t mipCount = GetFullMipCount(image.width, image.height);
   if (mipCount == 1) {
      return;
   }

   // Decoding sRGB through a table is exact (there are only 256 possible inputs) and much
   // faster than evaluating the transfer function per channel.
   std::array<float, 256> toLinear = {};
   for (uint32_t i = 0; i < 256; ++i) {
      const float value = static_cast<float>(i) / 255.0f;
      toLinear[i] = image.colorSpace == ColorSpace::Srgb ? SrgbToLinear(value) : value;
   }

   std::vector<float> level(image.texels.size());
   for (std::size_t i = 0; i < image.texels.size(); ++i) {
      const auto byte = static_cast<uint8_t>(image.texels[i]);
      // Alpha is never sRGB encoded.
      level[i] = i % s_Channels == 3 ? static_cast<float>(byte) / 255.0f : toLinear[byte];
   }

   uint32_t levelWidth = image.width;
   uint32_t levelHeight = image.height;
   for (uint32_t mipLevel = 1; mipLevel < mipCount; ++mipLevel) {
      const uint32_t width = GetMipDimension(image.width, mipLevel);
      const uint32_t height = GetMipDimension(image.height, mipLevel);
      level = Downsample(level, levelWidth, levelHeight, width, height);
      levelWidth = width;
      levelHeight = height;

      const std::size_t offset = image.texels.size();
      image.texels.resize(offset + level.size());
      for (std::size_t i = 0; i < level.size(); ++i) {
         // Averages of values in [0, 1] stay in [0, 1], but rounding can nudge them just
         // outside, which LinearToSrgb() rejects.
         const float value = std::clamp(level[i], 0.0f, 1.0f);
         const bool isColor = i % s_Channels != 3;
         image.texels[offset + i] = static_cast<std::byte>(Quantize(isColor && image.colorSpace == ColorSpace::Srgb ? LinearToSrgb(value) : value));
      }
   }
   image.mipCount = mipCount;
}

}
