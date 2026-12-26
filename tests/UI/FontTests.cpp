#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Asset/FontImport.h"
#include "Pikzel/UI/Font.h"
#include "UI/TestFont.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

const pk::AssetId s_Id{.High = 0x1234, .Low = 0x5678};

}


TEST_CASE("Fonts compile into a distance field atlas with mip levels", "[ui][font]") {
   const pk::Font& font = GetTestFont();
   const pk::FontImportSettings settings;

   CHECK(font.ascender > 0.0f);
   CHECK(font.descender < 0.0f);
   CHECK(font.lineHeight >= font.ascender - font.descender);
   CHECK_THAT(font.distanceRange, WithinAbs(static_cast<float>(settings.padding) / settings.emSize, 1e-6));

   REQUIRE(font.atlasWidth > 0);
   REQUIRE(font.atlasHeight > 0);
   CHECK(font.atlasMipCount > 1);
   size_t expectedSize = 0;
   for (uint32_t level = 0; level < font.atlasMipCount; ++level) {
      expectedSize += size_t{std::max(font.atlasWidth >> level, 1u)} * std::max(font.atlasHeight >> level, 1u);
   }
   CHECK(font.atlas.size() == expectedSize);
}


TEST_CASE("Font glyphs are found by codepoint, with the missing glyph for the rest", "[ui][font]") {
   const pk::Font& font = GetTestFont();

   CHECK(std::ranges::is_sorted(font.glyphs, {}, &pk::FontGlyph::codepoint));
   CHECK(font.glyphs.size() >= 95);

   const pk::FontGlyph& a = font.GetGlyph(U'A');
   CHECK(a.codepoint == U'A');
   CHECK_FALSE(a.IsEmpty());
   CHECK(a.advance > 0.0f);
   // Above the baseline, +y down.
   CHECK(a.top < 0.0f);
   CHECK(a.atlasRight <= font.atlasWidth);
   CHECK(a.atlasBottom <= font.atlasHeight);
   CHECK(a.atlasRight > a.atlasLeft);

   const pk::FontGlyph& space = font.GetGlyph(U' ');
   CHECK(space.codepoint == U' ');
   CHECK(space.IsEmpty());
   CHECK(space.advance > 0.0f);

   CHECK(font.GetGlyph(U'\u4E2D').codepoint == font.missingGlyph.codepoint);
   CHECK_FALSE(font.missingGlyph.IsEmpty());
}


TEST_CASE("Font kerning pairs are found, and unlisted pairs are not adjusted", "[ui][font]") {
   const pk::Font& font = GetTestFont();

   REQUIRE_FALSE(font.kerning.empty());
   const pk::FontKerning& pair = font.kerning[font.kerning.size() / 2];
   CHECK(font.GetKerning(pair.first, pair.second) == pair.adjustment);
   CHECK(pair.adjustment != 0.0f);
   CHECK(font.GetKerning(U'\u4E2D', U'A') == 0.0f);
}


TEST_CASE("Data that is not a font is refused", "[ui][font]") {
   const std::vector<std::byte> data(256, std::byte{0x42});
   CHECK_THROWS_AS(pk::ImportFont(data, pk::GetDefaultFontCodepoints()), std::runtime_error);
}


TEST_CASE("Compiled fonts round-trip", "[ui][font][asset][file]") {
   const pk::FontAsset font{.name = "Noto Sans", .font = GetTestFont()};
   const pk::FontAsset loaded = pk::DeserializeAsset<pk::FontAsset>(pk::SerializeAsset(s_Id, font), s_Id);

   CHECK(loaded.name == font.name);
   CHECK(loaded.font.ascender == font.font.ascender);
   CHECK(loaded.font.descender == font.font.descender);
   CHECK(loaded.font.lineHeight == font.font.lineHeight);
   CHECK(loaded.font.distanceRange == font.font.distanceRange);
   CHECK(loaded.font.atlasWidth == font.font.atlasWidth);
   CHECK(loaded.font.atlasHeight == font.font.atlasHeight);
   CHECK(loaded.font.atlasMipCount == font.font.atlasMipCount);
   CHECK(loaded.font.atlas == font.font.atlas);
   REQUIRE(loaded.font.glyphs.size() == font.font.glyphs.size());
   CHECK(loaded.font.GetGlyph(U'g').atlasLeft == font.font.GetGlyph(U'g').atlasLeft);
   CHECK(loaded.font.GetGlyph(U'g').bottom == font.font.GetGlyph(U'g').bottom);
   CHECK(loaded.font.missingGlyph.codepoint == font.font.missingGlyph.codepoint);
   CHECK(loaded.font.kerning.size() == font.font.kerning.size());
}


TEST_CASE("Compiled fonts whose glyphs fall outside the atlas are rejected", "[ui][font][asset][file]") {
   pk::FontAsset font{.name = "Broken", .font = GetTestFont()};
   font.font.glyphs.back().atlasRight = static_cast<uint16_t>(font.font.atlasWidth + 1);
   CHECK_THROWS_AS(pk::DeserializeAsset<pk::FontAsset>(pk::SerializeAsset(s_Id, font), s_Id), std::runtime_error);
}
