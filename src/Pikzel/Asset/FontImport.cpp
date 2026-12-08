#include "Pikzel/Asset/FontImport.h"
#include "Pikzel/Core/Profiler.h"

// stb_truetype is a single-header library: exactly one source file defines
// STB_TRUETYPE_IMPLEMENTATION before including it, which compiles the implementation here. Dear
// ImGui carries its own copy (imstb_truetype.h), compiled with static linkage, so the two do not
// clash.
#define STB_TRUETYPE_IMPLEMENTATION
#include <stb_truetype.h>

#include <algorithm>
#include <cstdint>
#include <format>
#include <functional>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

// The atlas's dimensions are kept multiples of 2^(MipCount - 1), so that every level is exactly
// half the size of the one above and each of its texels averages four whole texels. Six levels
// take a 48-texel em down to 1.5 texels, smaller than any text is drawn.
constexpr uint32_t s_MipCount = 6;
constexpr uint32_t s_MipAlignment = 1u << (s_MipCount - 1);
// Empty texels between glyphs in the atlas, so that bilinear filtering at a glyph's edge never
// reads its neighbour. The padding already ends in empty field, so one texel is enough.
constexpr uint32_t s_GlyphGap = 1;
constexpr uint32_t s_MinAtlasWidth = 256;
constexpr uint32_t s_MaxAtlasSize = 4096;


// A glyph's metrics, and its distance field before it is packed into the atlas.
struct RasterisedGlyph {
   FontGlyph glyph;
   uint32_t width = 0;
   uint32_t height = 0;
   std::vector<uint8_t> field;
};


// Rasterises glyph glyphIndex as a distance field, with its metrics in ems.
//
// stb_truetype measures in the font's own units (often 1000 or 2048 to the em) with +y up, and
// places the field's bitmap with +y down, in texels at scale. Both are converted to ems with +y
// down, as UI/Font.h describes.
RasterisedGlyph
RasteriseGlyph(const stbtt_fontinfo& info, const int glyphIndex, const char32_t codepoint, const float scale, const FontImportSettings& settings) {
   RasterisedGlyph result;
   result.glyph.codepoint = codepoint;

   int advance = 0;
   int leftSideBearing = 0;
   stbtt_GetGlyphHMetrics(&info, glyphIndex, &advance, &leftSideBearing);
   result.glyph.advance = static_cast<float>(advance) * scale / settings.emSize;

   // The field's value is 128 on the outline, and changes by 128 / padding for every texel away
   // from it: 0 at padding texels outside, and clamped to 255 a little short of padding inside.
   const auto onEdgeValue = static_cast<unsigned char>(128);
   const float valuePerTexel = 128.0f / static_cast<float>(settings.padding);
   int width = 0;
   int height = 0;
   int offsetX = 0;
   int offsetY = 0;
   unsigned char* field = stbtt_GetGlyphSDF(&info, scale, glyphIndex, settings.padding, onEdgeValue, valuePerTexel, &width, &height, &offsetX, &offsetY);
   if (field == nullptr) {
      // Nothing to draw: a space, or a glyph with no outline.
      return result;
   }
   result.width = static_cast<uint32_t>(width);
   result.height = static_cast<uint32_t>(height);
   result.field.assign(field, field + static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
   stbtt_FreeSDF(field, nullptr);

   // The bitmap's corner is at (offsetX, offsetY) texels from the pen, +y down.
   result.glyph.left = static_cast<float>(offsetX) / settings.emSize;
   result.glyph.top = static_cast<float>(offsetY) / settings.emSize;
   result.glyph.right = static_cast<float>(offsetX + width) / settings.emSize;
   result.glyph.bottom = static_cast<float>(offsetY + height) / settings.emSize;
   return result;
}


uint32_t
AlignUp(const uint32_t value, const uint32_t alignment) {
   return (value + alignment - 1) / alignment * alignment;
}


// Packs the glyphs into an atlas with a shelf packer, filling in each glyph's atlas rectangle,
// and returns the atlas's size.
//
// Glyphs are placed tallest first, left to right along a shelf as tall as the first glyph on it;
// a glyph that does not fit across starts a new shelf below. Glyphs of one font at one size are
// similar in height, so little space is wasted, and the packer is simple enough to read at a
// glance. Skyline and MaxRects packers do better with mixed sizes, which a font does not have.
std::pair<uint32_t, uint32_t>
PackGlyphs(std::vector<RasterisedGlyph*>& glyphs) {
   std::ranges::stable_sort(glyphs, std::greater{}, &RasterisedGlyph::height);

   // A square of the glyphs' total area, with some to spare for the shelves' ragged edges.
   uint64_t area = 0;
   for (const RasterisedGlyph* glyph : glyphs) {
      area += uint64_t{glyph->width + s_GlyphGap} * uint64_t{glyph->height + s_GlyphGap};
   }
   uint32_t width = s_MinAtlasWidth;
   while (uint64_t{width} * width < area * 5 / 4 && width < s_MaxAtlasSize) {
      width *= 2;
   }

   uint32_t x = s_GlyphGap;
   uint32_t y = s_GlyphGap;
   uint32_t shelfHeight = 0;
   for (RasterisedGlyph* glyph : glyphs) {
      if (x + glyph->width + s_GlyphGap > width) {
         y += shelfHeight + s_GlyphGap;
         x = s_GlyphGap;
         shelfHeight = 0;
      }
      glyph->glyph.atlasLeft = static_cast<uint16_t>(x);
      glyph->glyph.atlasTop = static_cast<uint16_t>(y);
      glyph->glyph.atlasRight = static_cast<uint16_t>(x + glyph->width);
      glyph->glyph.atlasBottom = static_cast<uint16_t>(y + glyph->height);
      x += glyph->width + s_GlyphGap;
      shelfHeight = std::max(shelfHeight, glyph->height);
   }
   const uint32_t height = AlignUp(y + shelfHeight + s_GlyphGap, s_MipAlignment);
   if (height > s_MaxAtlasSize) {
      throw std::runtime_error(std::format("the glyphs need an atlas of {} x {} texels, more than the {} allowed", width, height, s_MaxAtlasSize));
   }
   return {width, height};
}


// Appends mip levels to a single-level R8 atlas, each a 2 x 2 box filter of the level above.
// Averaging distances is not exactly a distance field of the smaller image, but it is close, and
// it is what keeps small text from shimmering: without mip levels, text drawn at a quarter of
// the em size would sample one texel in four and alias as it moves.
void
AppendMipLevels(Font& font) {
   uint32_t width = font.atlasWidth;
   uint32_t height = font.atlasHeight;
   std::size_t levelStart = 0;
   for (uint32_t level = 1; level < font.atlasMipCount; ++level) {
      const uint32_t smallWidth = width / 2;
      const uint32_t smallHeight = height / 2;
      const std::size_t smallStart = font.atlas.size();
      font.atlas.resize(smallStart + std::size_t{smallWidth} * smallHeight);
      for (uint32_t y = 0; y < smallHeight; ++y) {
         for (uint32_t x = 0; x < smallWidth; ++x) {
            const auto at = [&](const uint32_t sx, const uint32_t sy) {
               return static_cast<uint32_t>(font.atlas[levelStart + std::size_t{sy} * width + sx]);
            };
            const uint32_t sum = at(2 * x, 2 * y) + at(2 * x + 1, 2 * y) + at(2 * x, 2 * y + 1) + at(2 * x + 1, 2 * y + 1);
            font.atlas[smallStart + std::size_t{y} * smallWidth + x] = static_cast<std::byte>((sum + 2) / 4);
         }
      }
      levelStart = smallStart;
      width = smallWidth;
      height = smallHeight;
   }
}

}


std::span<const char32_t>
GetDefaultFontCodepoints() {
   static const std::vector<char32_t> codepoints = [] {
      std::vector<char32_t> result;
      for (char32_t codepoint = 0x20; codepoint <= 0x7E; ++codepoint) {
         result.push_back(codepoint);
      }
      for (char32_t codepoint = 0xA0; codepoint <= 0xFF; ++codepoint) {
         result.push_back(codepoint);
      }
      return result;
   }();
   return codepoints;
}


Font
ImportFont(const std::span<const std::byte> fileData, const std::span<const char32_t> codepoints, const FontImportSettings& settings) {
   PKZL_PROFILE_FUNCTION();
   if (settings.emSize <= 0.0f || settings.padding <= 0) {
      throw std::runtime_error("a font's em size and padding must be positive");
   }

   const auto* data = reinterpret_cast<const unsigned char*>(fileData.data());
   // A font collection (.ttc) holds several fonts; the first is used.
   const int offset = fileData.empty() ? -1 : stbtt_GetFontOffsetForIndex(data, 0);
   stbtt_fontinfo info{};
   if (offset < 0 || stbtt_InitFont(&info, data, offset) == 0) {
      throw std::runtime_error("not a TrueType or OpenType font");
   }

   // Texels per font unit, such that an em spans emSize texels.
   const float scale = stbtt_ScaleForMappingEmToPixels(&info, settings.emSize);
   const float emPerUnit = scale / settings.emSize;

   Font font;
   int ascent = 0;
   int descent = 0;
   int lineGap = 0;
   stbtt_GetFontVMetrics(&info, &ascent, &descent, &lineGap);
   font.ascender = static_cast<float>(ascent) * emPerUnit;
   font.descender = static_cast<float>(descent) * emPerUnit;
   font.lineHeight = static_cast<float>(ascent - descent + lineGap) * emPerUnit;
   font.distanceRange = static_cast<float>(settings.padding) / settings.emSize;

   std::vector<char32_t> wanted(codepoints.begin(), codepoints.end());
   std::ranges::sort(wanted);
   const auto [first, last] = std::ranges::unique(wanted);
   wanted.erase(first, last);

   // Glyph 0 is the font's missing glyph (".notdef"), by the TrueType specification.
   RasterisedGlyph missing = RasteriseGlyph(info, 0, 0, scale, settings);
   std::vector<RasterisedGlyph> glyphs;
   std::vector<int> glyphIndices;
   for (const char32_t codepoint : wanted) {
      const int glyphIndex = stbtt_FindGlyphIndex(&info, static_cast<int>(codepoint));
      if (glyphIndex == 0) {
         continue;
      }
      glyphs.push_back(RasteriseGlyph(info, glyphIndex, codepoint, scale, settings));
      glyphIndices.push_back(glyphIndex);
   }

   std::vector<RasterisedGlyph*> packed;
   if (missing.width > 0) {
      packed.push_back(&missing);
   }
   for (RasterisedGlyph& glyph : glyphs) {
      if (glyph.width > 0) {
         packed.push_back(&glyph);
      }
   }
   std::tie(font.atlasWidth, font.atlasHeight) = PackGlyphs(packed);
   font.atlasMipCount = s_MipCount;
   font.atlas.assign(std::size_t{font.atlasWidth} * font.atlasHeight, std::byte{0});
   for (const RasterisedGlyph* glyph : packed) {
      for (uint32_t row = 0; row < glyph->height; ++row) {
         const auto source = glyph->field.begin() + static_cast<std::ptrdiff_t>(std::size_t{row} * glyph->width);
         const std::size_t target = std::size_t{glyph->glyph.atlasTop + row} * font.atlasWidth + glyph->glyph.atlasLeft;
         std::transform(source, source + glyph->width, font.atlas.begin() + static_cast<std::ptrdiff_t>(target), [](const uint8_t value) {
            return static_cast<std::byte>(value);
         });
      }
   }
   AppendMipLevels(font);

   font.missingGlyph = missing.glyph;
   for (const RasterisedGlyph& glyph : glyphs) {
      font.glyphs.push_back(glyph.glyph);
   }

   // Every pair of the glyphs is asked for, in codepoint order, so that the list comes out
   // sorted. A few hundred glyphs make tens of thousands of pairs, which is quick; stb_truetype
   // reads the GPOS table's pair adjustments if the font has them, or else its older kern table.
   for (std::size_t i = 0; i < glyphs.size(); ++i) {
      for (std::size_t j = 0; j < glyphs.size(); ++j) {
         if (const int adjustment = stbtt_GetGlyphKernAdvance(&info, glyphIndices[i], glyphIndices[j]); adjustment != 0) {
            font.kerning.push_back({.first = glyphs[i].glyph.codepoint, .second = glyphs[j].glyph.codepoint, .adjustment = static_cast<float>(adjustment) * emPerUnit});
         }
      }
   }
   return font;
}

}
