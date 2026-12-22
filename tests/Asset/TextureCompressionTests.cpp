#include "PikzelAssetPipeline/TextureCompression.h"

#include <bc7decomp.h>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>

namespace pk = Pikzel;

namespace {

using Texel = std::array<uint8_t, 4>;


pk::ImageData
MakeImage(const uint32_t width, const uint32_t height, const pk::ColorSpace colorSpace, const std::function<Texel(uint32_t, uint32_t)>& getTexel) {
   pk::ImageData image{.width = width, .height = height, .mipCount = 1, .colorSpace = colorSpace};
   for (uint32_t y = 0; y < height; ++y) {
      for (uint32_t x = 0; x < width; ++x) {
         for (const uint8_t value : getTexel(x, y)) {
            image.texels.push_back(static_cast<std::byte>(value));
         }
      }
   }
   return image;
}


uint8_t
Encode(const float value) {
   return static_cast<uint8_t>(std::lround((value * 0.5f + 0.5f) * 255.0f));
}


// A normal map of gentle bumps.
Texel
GetBumpTexel(const uint32_t x, const uint32_t y) {
   const float normalX = 0.4f * std::sin(static_cast<float>(x) * 0.3f);
   const float normalY = 0.4f * std::cos(static_cast<float>(y) * 0.2f);
   return {Encode(normalX), Encode(normalY), Encode(std::sqrt(1.0f - normalX * normalX - normalY * normalY)), 255};
}


// Decodes one BC4 block (half of a BC5 one), as the format defines it: two 8-bit endpoints, then a
// 3-bit index for each texel into a palette of them and the values between.
std::array<uint8_t, 16>
DecodeBC4(const std::byte* block) {
   const int first = static_cast<int>(block[0]);
   const int second = static_cast<int>(block[1]);
   std::array<int, 8> palette = {first, second};
   if (first > second) {
      for (int i = 1; i < 7; ++i) {
         palette[i + 1] = ((7 - i) * first + i * second) / 7;
      }
   } else {
      for (int i = 1; i < 5; ++i) {
         palette[i + 1] = ((5 - i) * first + i * second) / 5;
      }
      palette[6] = 0;
      palette[7] = 255;
   }
   uint64_t indices = 0;
   for (int i = 0; i < 6; ++i) {
      indices |= static_cast<uint64_t>(block[2 + i]) << (8 * i);
   }
   std::array<uint8_t, 16> texels = {};
   for (int i = 0; i < 16; ++i) {
      texels[i] = static_cast<uint8_t>(palette[(indices >> (3 * i)) & 7]);
   }
   return texels;
}


// The largest difference, in any of the channels the format keeps, between the full-size level of
// an image and its compressed form.
int
GetMaxError(const pk::ImageData& original, const pk::ImageData& compressed) {
   const bool isBC5 = compressed.format == pk::ImageFormat::BC5;
   int maxError = 0;
   for (uint32_t y = 0; y < original.height; ++y) {
      for (uint32_t x = 0; x < original.width; ++x) {
         const std::byte* block = &compressed.texels[(y / 4 * (original.width / 4) + x / 4) * std::size_t{16}];
         const uint32_t texel = y % 4 * 4 + x % 4;
         Texel decoded = {};
         if (isBC5) {
            decoded = {DecodeBC4(block)[texel], DecodeBC4(block + 8)[texel]};
         } else {
            std::array<bc7decomp::color_rgba, 16> texels;
            REQUIRE(bc7decomp::unpack_bc7(block, texels.data()));
            decoded = {texels[texel].r, texels[texel].g, texels[texel].b, texels[texel].a};
         }
         for (std::size_t channel = 0; channel < (isBC5 ? 2 : 4); ++channel) {
            const int expected = static_cast<int>(original.texels[(std::size_t{y} * original.width + x) * 4 + channel]);
            maxError = std::max(maxError, std::abs(expected - decoded[channel]));
         }
      }
   }
   return maxError;
}

}


TEST_CASE("Standard compression is BC7, close to the original in all four channels", "[asset][texture]") {
   const pk::ImageData original = MakeImage(32, 16, pk::ColorSpace::Srgb, [](const uint32_t x, const uint32_t y) {
      return Texel{static_cast<uint8_t>(x * 8), static_cast<uint8_t>(y * 8), static_cast<uint8_t>(255 - x * 4), static_cast<uint8_t>(255 - y * 4)};
   });
   pk::ImageData image = original;
   pk::CompressImage(image, pk::TextureCompression::Standard);

   CHECK(image.format == pk::ImageFormat::BC7);
   CHECK(image.width == 32);
   CHECK(image.height == 16);
   CHECK(image.colorSpace == pk::ColorSpace::Srgb);
   CHECK(image.texels.size() == original.texels.size() / 4);
   CHECK(GetMaxError(original, image) <= 8);
}


TEST_CASE("Normal map compression is BC5, close to the original in red and green", "[asset][texture]") {
   const pk::ImageData original = MakeImage(64, 64, pk::ColorSpace::Linear, GetBumpTexel);
   pk::ImageData image = original;
   pk::CompressImage(image, pk::TextureCompression::NormalMap);

   CHECK(image.format == pk::ImageFormat::BC5);
   CHECK(image.texels.size() == original.texels.size() / 4);
   CHECK(GetMaxError(original, image) <= 4);
}


TEST_CASE("Every mip level is compressed, down to those smaller than a block", "[asset][texture]") {
   // Each level is one color, so that each can be recognised.
   pk::ImageData image = MakeImage(12, 8, pk::ColorSpace::Srgb, [](uint32_t, uint32_t) {
      return Texel{200, 100, 50, 255};
   });
   pk::GenerateMipChain(image);
   REQUIRE(image.mipCount == 4); // 12x8, 6x4, 3x2, 1x1
   pk::CompressImage(image, pk::TextureCompression::Standard);

   REQUIRE(image.texels.size() == (6 + 2 + 1 + 1) * 16);
   for (std::size_t block = 0; block < 10; ++block) {
      std::array<bc7decomp::color_rgba, 16> texels;
      REQUIRE(bc7decomp::unpack_bc7(&image.texels[block * 16], texels.data()));
      // The padding repeats the level's edge, so it is the same color too.
      for (const bc7decomp::color_rgba& texel : texels) {
         CHECK(std::abs(texel.r - 200) <= 1);
         CHECK(std::abs(texel.g - 100) <= 1);
         CHECK(std::abs(texel.b - 50) <= 1);
         // A block's endpoints share their lowest bits between channels, so opaque can come out as
         // 254 where that fits the colors better.
         CHECK(texel.a >= 254);
      }
   }
}


TEST_CASE("Only uncompressed images of whole blocks can be compressed", "[asset][texture]") {
   const auto getGrey = [](uint32_t, uint32_t) {
      return Texel{128, 128, 128, 255};
   };
   CHECK(pk::CanCompress(MakeImage(8, 4, pk::ColorSpace::Srgb, getGrey)));
   CHECK_FALSE(pk::CanCompress(MakeImage(8, 6, pk::ColorSpace::Srgb, getGrey)));
   CHECK_FALSE(pk::CanCompress(MakeImage(1, 1, pk::ColorSpace::Srgb, getGrey)));
   CHECK_FALSE(pk::CanCompress(pk::ImageData{}));
   pk::ImageData compressed = MakeImage(8, 4, pk::ColorSpace::Srgb, getGrey);
   pk::CompressImage(compressed, pk::TextureCompression::Standard);
   CHECK_FALSE(pk::CanCompress(compressed));
}


TEST_CASE("Normal maps are told from other data by their contents", "[asset][texture]") {
   CHECK(pk::IsNormalMap(MakeImage(32, 32, pk::ColorSpace::Linear, GetBumpTexel)));
   // Used as color.
   CHECK_FALSE(pk::IsNormalMap(MakeImage(32, 32, pk::ColorSpace::Srgb, GetBumpTexel)));
   // Something else packed into alpha, or into blue.
   CHECK_FALSE(pk::IsNormalMap(MakeImage(32, 32, pk::ColorSpace::Linear, [](const uint32_t x, const uint32_t y) {
      Texel texel = GetBumpTexel(x, y);
      texel[3] = static_cast<uint8_t>(x * 8);
      return texel;
   })));
   CHECK_FALSE(pk::IsNormalMap(MakeImage(32, 32, pk::ColorSpace::Linear, [](const uint32_t x, const uint32_t y) {
      Texel texel = GetBumpTexel(x, y);
      texel[2] = static_cast<uint8_t>(x * 8);
      return texel;
   })));
   // Greyscale data.
   CHECK_FALSE(pk::IsNormalMap(MakeImage(32, 32, pk::ColorSpace::Linear, [](const uint32_t x, uint32_t) {
      const auto value = static_cast<uint8_t>(x * 8);
      return Texel{value, value, value, 255};
   })));
}
