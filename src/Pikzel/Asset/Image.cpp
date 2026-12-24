#include "Pikzel/Asset/Image.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Renderer/Color.h"
#include "Pikzel/Renderer/Texture.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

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
   PKZL_CORE_ASSERT(false, "Not a block-compressed format");
   return 0;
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


void
ShrinkHdrImage(HdrImageData& image, const uint32_t maxWidth) {
   PKZL_CORE_ASSERT(maxWidth > 0);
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
   PKZL_CORE_ASSERT(image.mipCount == 1, "GenerateMipChain() expects an image with a single mip level");
   PKZL_CORE_ASSERT(image.format == ImageFormat::RGBA8, "GenerateMipChain() cannot filter block-compressed images");
   PKZL_CORE_ASSERT(image.texels.size() == static_cast<std::size_t>(image.width) * image.height * s_Channels);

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
