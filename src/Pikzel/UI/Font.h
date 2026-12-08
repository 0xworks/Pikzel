#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

// A font, ready to lay out and draw text with: the metrics of its glyphs, and an atlas of
// their shapes as signed distance fields. Made from a TrueType or OpenType file by the asset
// compiler (see Asset/FontImport.h), and loaded as a FontAsset.
//
// Signed distance fields
// ----------------------
// An ordinary glyph atlas stores coverage: how much of each texel the glyph covers. That is
// sharp only at the size it was rasterised at; magnified, its edges blur, and a UI that scales
// with the screen would need an atlas per size.
//
// This atlas stores, in each texel, the distance from the texel's centre to the glyph's outline
// instead: 0.5 on the outline, rising towards 1 inside, falling towards 0 outside. Distance
// varies smoothly, so bilinear filtering of the field is still close to a distance field, and a
// shader that thresholds the filtered value at 0.5 finds a sharp, smooth edge at any
// magnification (see Ui.slang). The field also makes outlines cheap: an outline is the same
// glyph thresholded a little further out.
//
// The field reaches 0 and 1 at distanceRange ems outside and inside the outline, and is
// clamped beyond. So an outline can be at most distanceRange ems wide.
//
// Units
// -----
// Metrics are in ems: multiples of the font's size. Text drawn at 32 units a line has an em of
// 32 units, so a glyph whose advance is 0.5 moves the pen 16. Positions are relative to the pen,
// on the baseline, with +y down, as the UI lays text out.
namespace Pikzel {

// One glyph: how far it moves the pen, and where its quad is, in ems and in the atlas.
struct FontGlyph {
   char32_t codepoint = 0;
   // How far the pen moves past this glyph, before kerning.
   float advance = 0.0f;
   // The quad to draw, relative to the pen on the baseline, +y down. Empty (left == right) for a
   // glyph with nothing to draw, such as a space.
   float left = 0.0f;
   float top = 0.0f;
   float right = 0.0f;
   float bottom = 0.0f;
   // The same quad's texels in the atlas's largest level, [left, right) by [top, bottom).
   uint16_t atlasLeft = 0;
   uint16_t atlasTop = 0;
   uint16_t atlasRight = 0;
   uint16_t atlasBottom = 0;

   bool IsEmpty() const {
      return left == right;
   }
};

// How much closer (negative) or further apart (positive) two glyphs are drawn when the second
// follows the first, in ems: AV is usually drawn tighter than AB.
struct FontKerning {
   char32_t first = 0;
   char32_t second = 0;
   float adjustment = 0.0f;
};

struct Font {
   // How far the tallest glyphs reach above the baseline, and the lowest below it (negative),
   // as the font's designer gives them.
   float ascender = 0.0f;
   float descender = 0.0f;
   // From one line's baseline to the next.
   float lineHeight = 0.0f;
   // See "Signed distance fields" above.
   float distanceRange = 0.0f;

   // One channel per texel (R8), largest level first, each level's rows tightly packed, top row
   // first: the layout the renderer's Texture expects.
   uint32_t atlasWidth = 0;
   uint32_t atlasHeight = 0;
   uint32_t atlasMipCount = 0;
   std::vector<std::byte> atlas;

   // Sorted by codepoint.
   std::vector<FontGlyph> glyphs;
   // Drawn for a codepoint the font has no glyph for: the font's own "missing glyph", usually an
   // empty box, so that a missing character shows rather than silently vanishing.
   FontGlyph missingGlyph;
   // Sorted by first, then second. Only pairs that are adjusted are listed.
   std::vector<FontKerning> kerning;

   // The glyph for codepoint, or missingGlyph if the font has none.
   const FontGlyph& GetGlyph(char32_t codepoint) const;
   // The adjustment between first and second, or 0 if the pair is not kerned.
   float GetKerning(char32_t first, char32_t second) const;
};

}
