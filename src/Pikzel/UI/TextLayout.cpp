#include "Pikzel/UI/TextLayout.h"
#include "Pikzel/UI/Font.h"

#include <algorithm>
#include <cstddef>

namespace Pikzel {

namespace {

constexpr char32_t s_ReplacementCharacter = 0xFFFD;


// A line of a layout: codepoints [start, end) of the text, and how wide they are, without
// trailing spaces.
struct Line {
   std::size_t start = 0;
   std::size_t end = 0;
   float width = 0.0f;
};


// Breaks text into lines, at '\n' and, with a maximum width, at the last space that keeps the
// line within it. Widths are in ems.
//
// This is greedy line breaking: each line takes as many words as fit, and the next starts after
// the space where it broke. It can leave ragged lines that a cleverer algorithm (Knuth and
// Plass's, as TeX uses) would balance, but it decides each line without looking ahead, which is
// what a UI drawn afresh every frame wants.
std::vector<Line>
BreakLines(const Font& font, const std::u32string& text, const float maxWidth) {
   std::vector<Line> lines;
   Line line;
   float penX = 0.0f;
   char32_t previous = 0;
   // The last space on the line so far, and how wide the line was before it.
   std::size_t lastSpace = 0;
   float widthBeforeLastSpace = 0.0f;
   bool hasSpace = false;
   // The line's width up to its last glyph that is not a space.
   float inkWidth = 0.0f;

   const auto startLine = [&](const std::size_t start) {
      line = {.start = start, .end = start};
      penX = 0.0f;
      previous = 0;
      hasSpace = false;
      inkWidth = 0.0f;
   };

   std::size_t i = 0;
   while (i < text.size()) {
      const char32_t codepoint = text[i];
      if (codepoint == U'\n') {
         line.end = i;
         line.width = inkWidth;
         lines.push_back(line);
         startLine(i + 1);
         ++i;
         continue;
      }

      const float kerning = previous != 0 ? font.GetKerning(previous, codepoint) : 0.0f;
      const float advance = font.GetGlyph(codepoint).advance;
      if (maxWidth > 0.0f && codepoint != U' ' && penX + kerning + advance > maxWidth && hasSpace) {
         // Wrap at the last space: the line ends before it, and the next starts after it, with the
         // word that did not fit.
         line.end = lastSpace;
         line.width = widthBeforeLastSpace;
         lines.push_back(line);
         startLine(lastSpace + 1);
         i = lastSpace + 1;
         continue;
      }

      if (codepoint == U' ') {
         // Only the first of a run of spaces is a place to break, so that the line keeps no spaces
         // at its end; the rest are skipped over by the next line's start.
         if (!hasSpace || lastSpace + 1 != i) {
            widthBeforeLastSpace = inkWidth;
         }
         lastSpace = i;
         hasSpace = true;
      }
      penX += kerning + advance;
      if (codepoint != U' ') {
         inkWidth = penX;
      }
      previous = codepoint;
      ++i;
   }
   line.end = text.size();
   line.width = inkWidth;
   lines.push_back(line);
   return lines;
}

}


std::u32string
DecodeUtf8(const std::string_view text) {
   std::u32string result;
   result.reserve(text.size());
   std::size_t i = 0;
   while (i < text.size()) {
      const auto lead = static_cast<uint8_t>(text[i]);
      // The lead byte says how many continuation bytes follow (0b10xxxxxx each, six bits apiece),
      // and holds the code point's highest bits.
      std::size_t length = 0;
      char32_t codepoint = 0;
      char32_t smallest = 0;
      if (lead < 0x80) {
         length = 1;
         codepoint = lead;
      } else if ((lead & 0xE0) == 0xC0) {
         length = 2;
         codepoint = lead & 0x1F;
         smallest = 0x80;
      } else if ((lead & 0xF0) == 0xE0) {
         length = 3;
         codepoint = lead & 0x0F;
         smallest = 0x800;
      } else if ((lead & 0xF8) == 0xF0) {
         length = 4;
         codepoint = lead & 0x07;
         smallest = 0x10000;
      } else {
         // A continuation byte with no lead, or a byte UTF-8 never uses.
         result.push_back(s_ReplacementCharacter);
         ++i;
         continue;
      }

      std::size_t read = 1;
      while (read < length && i + read < text.size() && (static_cast<uint8_t>(text[i + read]) & 0xC0) == 0x80) {
         codepoint = (codepoint << 6) | (static_cast<uint8_t>(text[i + read]) & 0x3F);
         ++read;
      }
      // Truncated, overlong (a value that a shorter sequence could have held, a classic way of
      // smuggling characters past validation), a UTF-16 surrogate, or beyond Unicode's range.
      const bool isInvalid = read < length || codepoint < smallest || (codepoint >= 0xD800 && codepoint <= 0xDFFF) || codepoint > 0x10FFFF;
      result.push_back(isInvalid ? s_ReplacementCharacter : codepoint);
      i += read;
   }
   return result;
}


TextLayout
LayoutText(const Font& font, const std::string_view text, const TextLayoutSettings& settings) {
   TextLayout layout;
   if (settings.size <= 0.0f) {
      return layout;
   }
   const std::u32string codepoints = DecodeUtf8(text);
   const float maxWidth = settings.maxWidth > 0.0f ? settings.maxWidth / settings.size : 0.0f;
   const std::vector<Line> lines = BreakLines(font, codepoints, maxWidth);

   float widest = 0.0f;
   for (const Line& line : lines) {
      widest = std::max(widest, line.width);
   }

   layout.glyphs.reserve(codepoints.size());
   for (std::size_t lineIndex = 0; lineIndex < lines.size(); ++lineIndex) {
      const Line& line = lines[lineIndex];
      float penX = 0.0f;
      if (settings.align == TextAlign::Center) {
         penX = (widest - line.width) * 0.5f;
      } else if (settings.align == TextAlign::Right) {
         penX = widest - line.width;
      }
      const float baseline = font.ascender + static_cast<float>(lineIndex) * font.lineHeight;
      char32_t previous = 0;
      for (std::size_t i = line.start; i < line.end; ++i) {
         const char32_t codepoint = codepoints[i];
         if (previous != 0) {
            penX += font.GetKerning(previous, codepoint);
         }
         const FontGlyph& glyph = font.GetGlyph(codepoint);
         if (!glyph.IsEmpty()) {
            layout.glyphs.push_back({.glyph = &glyph, .x = penX * settings.size, .y = baseline * settings.size});
         }
         penX += glyph.advance;
         previous = codepoint;
      }
   }

   layout.size = settings.size;
   layout.lineCount = static_cast<uint32_t>(lines.size());
   layout.width = widest * settings.size;
   layout.height = static_cast<float>(lines.size()) * font.lineHeight * settings.size;
   return layout;
}

}
