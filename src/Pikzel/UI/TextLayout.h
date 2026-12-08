#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Laying out text: from a string, a font and a size to a glyph at each position, on the CPU, with
// no graphics device.
//
// Layout handles what Latin, Greek and Cyrillic text needs: decoding UTF-8, advancing the pen by
// each glyph and the kerning between pairs, breaking lines at '\n', wrapping at spaces to a width,
// and aligning each line. It does no shaping: substituting glyphs by their context, as ligatures,
// Arabic's joining forms and Indic scripts' reordering need. That is HarfBuzz's job, and would go
// in front of this, turning text into glyphs, if a game needs those scripts.
namespace Pikzel {

struct Font;
struct FontGlyph;

enum class TextAlign : uint8_t {
   Left,
   Center,
   Right,
};

struct TextLayoutSettings {
   // The font's em, in the units the layout is measured in.
   float size = 32.0f;
   // Lines longer than this are wrapped at their last space that fits; 0 for no wrapping. A word
   // longer than the width on its own is left whole, overflowing, rather than broken.
   float maxWidth = 0.0f;
   // How each line is placed within the widest.
   TextAlign align = TextAlign::Left;
};

// A glyph placed by a layout: the pen's position on the baseline, in the layout's units, from the
// layout's top left corner, +y down. The glyph's quad is its FontGlyph's, scaled by the size, from
// there.
struct PositionedGlyph {
   const FontGlyph* glyph = nullptr;
   float x = 0.0f;
   float y = 0.0f;
};

struct TextLayout {
   // Only the glyphs with something to draw: spaces move the pen, but are not listed.
   std::vector<PositionedGlyph> glyphs;
   // The block's size: the widest line's advance, without trailing spaces, by the lines' height.
   float width = 0.0f;
   float height = 0.0f;
   uint32_t lineCount = 0;
   // The size it was laid out at (TextLayoutSettings::size), which scales its glyphs' quads.
   float size = 0.0f;
};

// Decodes UTF-8 into codepoints. A malformed sequence (a stray continuation byte, a truncated or
// overlong sequence, a surrogate, a value beyond U+10FFFF) becomes U+FFFD, the replacement
// character, which a font without it draws as its missing glyph, so a bad string shows where it
// is bad rather than being cut short.
std::u32string DecodeUtf8(std::string_view text);

// Lays text out in font, as settings say. The first line's top is at y = 0, so its baseline is at
// the font's ascender; each later line is the font's line height below the one before.
TextLayout LayoutText(const Font& font, std::string_view text, const TextLayoutSettings& settings);

}
