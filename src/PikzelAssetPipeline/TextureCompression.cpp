#include "PikzelAssetPipeline/TextureCompression.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Renderer/Texture.h"

#include <bc7enc.h>

// stb_dxt is a single-header library, like stb_image: its implementation is compiled here.
#define STB_DXT_IMPLEMENTATION
#include <stb_dxt.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <span>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

constexpr uint32_t s_Channels = 4;
constexpr uint32_t s_BlockDimension = 4;
constexpr uint32_t s_BlockTexels = s_BlockDimension * s_BlockDimension;
// Both BC5 and BC7.
constexpr std::size_t s_BlockBytes = 16;

// How many of BC7's 64 ways of splitting a block between two pairs of colors are tried. Trying all
// 64 takes about 40% longer, for at most 0.3 dB on the textures measured (see
// docs/AssetSystem.md).
constexpr uint32_t s_MaxPartitions = 16;

using BlockTexels = std::array<uint8_t, s_BlockTexels * s_Channels>;


// Copies a 4x4 block out of a mip level. Levels smaller than a block, or not a multiple of one,
// repeat their last column and row, so that the padding, which is never sampled, costs the real
// texels no precision.
BlockTexels
ReadBlock(const std::span<const std::byte> level, const uint32_t width, const uint32_t height, const uint32_t blockX, const uint32_t blockY) {
   BlockTexels block = {};
   for (uint32_t y = 0; y < s_BlockDimension; ++y) {
      const uint32_t sourceY = std::min(blockY * s_BlockDimension + y, height - 1);
      for (uint32_t x = 0; x < s_BlockDimension; ++x) {
         const uint32_t sourceX = std::min(blockX * s_BlockDimension + x, width - 1);
         const std::size_t source = (static_cast<std::size_t>(sourceY) * width + sourceX) * s_Channels;
         std::memcpy(&block[(y * s_BlockDimension + x) * s_Channels], &level[source], s_Channels);
      }
   }
   return block;
}


void
CompressBC5Block(std::byte* destination, const BlockTexels& block) {
   std::array<uint8_t, s_BlockTexels * 2> redGreen = {};
   for (uint32_t i = 0; i < s_BlockTexels; ++i) {
      redGreen[i * 2] = block[i * s_Channels];
      redGreen[i * 2 + 1] = block[i * s_Channels + 1];
   }
   stb_compress_bc5_block(reinterpret_cast<unsigned char*>(destination), redGreen.data());
}


bc7enc_compress_block_params
MakeBC7Settings() {
   // The encoder's tables are global. A function-local static builds them once, on whichever
   // thread comes first, while any others wait.
   [[maybe_unused]] static const bool isInitialized = [] {
      bc7enc_compress_block_init();
      return true;
   }();

   bc7enc_compress_block_params settings;
   bc7enc_compress_block_params_init(&settings);
   // Every channel counts the same. The encoder's perceptual weights favour green over blue, which
   // suits photographs but not data packed into channels.
   bc7enc_compress_block_params_init_linear_weights(&settings);
   settings.m_max_partitions = s_MaxPartitions;
   return settings;
}

}


bool
CanCompress(const ImageData& image) {
   return !IsBlockCompressed(image.format) && image.width > 0 && image.height > 0 && image.width % s_BlockDimension == 0 && image.height % s_BlockDimension == 0;
}


bool
IsNormalMap(const ImageData& image) {
   if (image.format != ImageFormat::RGBA8 || image.colorSpace != ColorSpace::Linear) {
      return false;
   }
   const std::size_t texelCount = static_cast<std::size_t>(image.width) * image.height;
   if (texelCount == 0) {
      return false;
   }

   double error = 0.0;
   for (std::size_t i = 0; i < texelCount; ++i) {
      const std::byte* texel = &image.texels[i * s_Channels];
      if (texel[3] != std::byte{255}) {
         return false;
      }
      const auto decode = [](const std::byte value) {
         return static_cast<float>(value) / 255.0f * 2.0f - 1.0f;
      };
      const float x = decode(texel[0]);
      const float y = decode(texel[1]);
      error += std::abs(decode(texel[2]) - std::sqrt(std::max(1.0f - x * x - y * y, 0.0f)));
   }
   // On average, as rounding, filtering and JPEG artefacts leave few texels exactly unit length.
   constexpr double maxMeanError = 0.1;
   return error / static_cast<double>(texelCount) < maxMeanError;
}


void
CompressImage(ImageData& image, const TextureCompression compression) {
   PKZL_CORE_ASSERT(CanCompress(image));
   PKZL_CORE_ASSERT(compression == TextureCompression::Standard || compression == TextureCompression::NormalMap);
   const bool isNormalMap = compression == TextureCompression::NormalMap;
   const ImageFormat format = isNormalMap ? ImageFormat::BC5 : ImageFormat::BC7;
   const bc7enc_compress_block_params settings = MakeBC7Settings();

   std::vector<std::byte> blocks(GetImageSize(format, image.width, image.height, image.mipCount));
   std::byte* destination = blocks.data();
   std::size_t levelOffset = 0;
   for (uint32_t mip = 0; mip < image.mipCount; ++mip) {
      const uint32_t width = GetMipDimension(image.width, mip);
      const uint32_t height = GetMipDimension(image.height, mip);
      const std::size_t levelSize = GetImageSize(ImageFormat::RGBA8, width, height, 1);
      const auto level = std::span<const std::byte>(image.texels).subspan(levelOffset, levelSize);
      levelOffset += levelSize;

      for (uint32_t blockY = 0; blockY * s_BlockDimension < height; ++blockY) {
         for (uint32_t blockX = 0; blockX * s_BlockDimension < width; ++blockX) {
            const BlockTexels block = ReadBlock(level, width, height, blockX, blockY);
            if (isNormalMap) {
               CompressBC5Block(destination, block);
            } else {
               bc7enc_compress_block(destination, block.data(), &settings);
            }
            destination += s_BlockBytes;
         }
      }
   }
   PKZL_CORE_ASSERT(destination == blocks.data() + blocks.size());

   image.texels = std::move(blocks);
   image.format = format;
}

}
