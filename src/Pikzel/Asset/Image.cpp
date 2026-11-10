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

#include <algorithm>
#include <array>
#include <cassert>
#include <climits>
#include <cmath>
#include <format>
#include <memory>
#include <stdexcept>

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
std::vector<std::vector<Tap>> ComputeTaps(const uint32_t sourceSize, const uint32_t destinationSize) {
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
std::vector<float> Downsample(const std::vector<float>& source, const uint32_t sourceWidth, const uint32_t sourceHeight, const uint32_t width, const uint32_t height) {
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


uint8_t Quantize(const float value) {
   return static_cast<uint8_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
}

}


ImageData DecodeImage(const std::span<const std::byte> fileData, const ColorSpace colorSpace) {
   if (fileData.size() > INT_MAX) {
      throw std::runtime_error(std::format("Image file is too large to decode ({} bytes)", fileData.size()));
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


HdrImageData DecodeHdrImage(const std::span<const std::byte> fileData) {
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


void ShrinkHdrImage(HdrImageData& image, const uint32_t maxWidth) {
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


void GenerateMipChain(ImageData& image) {
   assert(image.mipCount == 1 && "GenerateMipChain() expects an image with a single mip level");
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
