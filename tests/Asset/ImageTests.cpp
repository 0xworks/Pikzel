#include "Pikzel/Asset/Image.h"
#include "Pikzel/Renderer/Texture.h"

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace pk = Pikzel;

namespace {

pk::ImageData MakeImage(const uint32_t width, const uint32_t height, const pk::ColorSpace colorSpace, const std::initializer_list<uint8_t> texels) {
   pk::ImageData image;
   image.width = width;
   image.height = height;
   image.mipCount = 1;
   image.colorSpace = colorSpace;
   for (const uint8_t value : texels) {
      image.texels.push_back(static_cast<std::byte>(value));
   }
   return image;
}


// The RGBA values of one texel of the last (1x1) mip level.
std::vector<int> LastTexel(const pk::ImageData& image) {
   std::vector<int> texel;
   for (std::size_t i = image.texels.size() - 4; i < image.texels.size(); ++i) {
      texel.push_back(static_cast<int>(image.texels[i]));
   }
   return texel;
}

}


TEST_CASE("A full mip chain halves down to 1x1", "[asset][image]") {
   CHECK(pk::GetFullMipCount(1, 1) == 1);
   CHECK(pk::GetFullMipCount(2, 2) == 2);
   CHECK(pk::GetFullMipCount(256, 256) == 9);
   CHECK(pk::GetFullMipCount(256, 64) == 9);
   CHECK(pk::GetFullMipCount(5, 3) == 3); // 5x3, 2x1, 1x1
   CHECK(pk::GetMipDimension(5, 1) == 2);
   CHECK(pk::GetMipDimension(5, 2) == 1);
   CHECK(pk::GetMipDimension(5, 7) == 1);
}


TEST_CASE("Mip generation appends every level, largest first", "[asset][image]") {
   pk::ImageData image;
   image.width = 5;
   image.height = 3;
   image.mipCount = 1;
   image.texels.assign(5 * 3 * 4, std::byte{200});

   pk::GenerateMipChain(image);

   CHECK(image.mipCount == 3);
   CHECK(image.texels.size() == (5 * 3 + 2 * 1 + 1 * 1) * 4);
   // A uniform image stays uniform at every level.
   for (const std::byte texel : image.texels) {
      CHECK(texel == std::byte{200});
   }
}


TEST_CASE("sRGB images are averaged in linear space", "[asset][image]") {
   // Black and white side by side. Half the light of white is linear 0.5, which sRGB
   // encodes as 188. Averaging the encoded values instead would give 128, visibly too dark.
   auto srgb = MakeImage(2, 1, pk::ColorSpace::Srgb, {0, 0, 0, 255, 255, 255, 255, 255});
   pk::GenerateMipChain(srgb);
   CHECK(LastTexel(srgb) == std::vector{188, 188, 188, 255});

   // The same values in a linear image (such as a roughness map) average directly.
   auto linear = MakeImage(2, 1, pk::ColorSpace::Linear, {0, 0, 0, 255, 255, 255, 255, 255});
   pk::GenerateMipChain(linear);
   CHECK(LastTexel(linear) == std::vector{128, 128, 128, 255});
}


TEST_CASE("Odd sizes weight partially covered texels", "[asset][image]") {
   // A 3x1 image halves to 1x1 (rounding down), so the single result texel covers all three
   // source texels equally.
   auto image = MakeImage(3, 1, pk::ColorSpace::Linear, {0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255, 255});
   pk::GenerateMipChain(image);
   CHECK(image.mipCount == 2);
   CHECK(LastTexel(image) == std::vector{85, 85, 85, 255});
}


TEST_CASE("Transparent texels do not bleed their color into mips", "[asset][image]") {
   // Opaque red next to fully transparent black, as at the edge of a cut-out leaf. The
   // average keeps the visible color and halves the coverage.
   auto image = MakeImage(2, 1, pk::ColorSpace::Srgb, {255, 0, 0, 255, 0, 0, 0, 0});
   pk::GenerateMipChain(image);
   CHECK(LastTexel(image) == std::vector{255, 0, 0, 128});
}


TEST_CASE("Decoding invalid image data throws", "[asset][image]") {
   const std::vector<std::byte> garbage(64, std::byte{0x5A});
   CHECK_THROWS_AS(pk::DecodeImage(garbage, pk::ColorSpace::Srgb), std::runtime_error);
}


TEST_CASE("Radiance HDR images decode to linear floats beyond 1", "[asset][image]") {
   // A 2x1 image, uncompressed (scanlines narrower than 8 texels cannot be run-length
   // encoded). Each texel is three mantissas and a shared exponent e, decoding to
   // mantissa * 2^(e - 136), so (128, 64, 32, 129) is (1, 0.5, 0.25) and (192, 128, 64, 131)
   // is (6, 4, 2): brighter than 1, which an ordinary image cannot hold.
   const std::string_view header = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 2\n";
   std::vector<std::byte> file;
   for (const char c : header) {
      file.push_back(static_cast<std::byte>(c));
   }
   for (const int value : {128, 64, 32, 129, 192, 128, 64, 131}) {
      file.push_back(static_cast<std::byte>(value));
   }

   const pk::HdrImageData image = pk::DecodeHdrImage(file);
   REQUIRE(image.width == 2);
   REQUIRE(image.height == 1);
   REQUIRE(image.texels.size() == 8);
   const std::vector<float> expected = {1.0f, 0.5f, 0.25f, 1.0f, 6.0f, 4.0f, 2.0f, 1.0f};
   for (std::size_t i = 0; i < expected.size(); ++i) {
      CHECK(image.texels[i] == expected[i]);
   }
}


TEST_CASE("Shrinking an HDR image averages it down to the width asked for", "[asset][image]") {
   // 4x2, every texel 0 but one of 8: halved to 2x1, the texel it falls in averages 4 texels.
   pk::HdrImageData image{.width = 4, .height = 2, .texels = std::vector<float>(4 * 2 * 4, 0.0f)};
   for (std::size_t i = 3; i < image.texels.size(); i += 4) {
      image.texels[i] = 1.0f;
   }
   image.texels[0] = 8.0f;

   pk::ShrinkHdrImage(image, 2);
   REQUIRE(image.width == 2);
   REQUIRE(image.height == 1);
   REQUIRE(image.texels.size() == 8);
   CHECK(image.texels[0] == 2.0f);
   CHECK(image.texels[3] == 1.0f);
   CHECK(image.texels[4] == 0.0f);

   // An image already narrow enough is left alone.
   const std::vector<float> before = image.texels;
   pk::ShrinkHdrImage(image, 2);
   CHECK(image.width == 2);
   CHECK(image.texels == before);
}


TEST_CASE("Decoding a non-HDR image as HDR throws", "[asset][image]") {
   const std::vector<std::byte> garbage(64, std::byte{0x5A});
   CHECK_THROWS_AS(pk::DecodeHdrImage(garbage), std::runtime_error);
}
