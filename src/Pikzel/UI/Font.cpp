#include "Pikzel/UI/Font.h"

#include <algorithm>
#include <utility>

namespace Pikzel {

const FontGlyph&
Font::GetGlyph(const char32_t codepoint) const {
   const auto found = std::ranges::lower_bound(glyphs, codepoint, {}, &FontGlyph::codepoint);
   return found != glyphs.end() && found->codepoint == codepoint ? *found : missingGlyph;
}


float
Font::GetKerning(const char32_t first, const char32_t second) const {
   const auto key = [](const FontKerning& pair) {
      return std::pair(pair.first, pair.second);
   };
   const auto found = std::ranges::lower_bound(kerning, std::pair(first, second), {}, key);
   return found != kerning.end() && found->first == first && found->second == second ? found->adjustment : 0.0f;
}

}
