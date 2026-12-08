#pragma once

#include "Pikzel/UI/Font.h"

#include <cstddef>
#include <span>

// Compiling TrueType and OpenType fonts into the signed distance field fonts the UI draws with
// (see UI/Font.h), for the asset compiler.
namespace Pikzel {

struct FontImportSettings {
   // How many atlas texels an em spans. Text drawn larger than this is magnified, which a
   // distance field handles well, up to a few times; much larger, corners start to round off.
   // Smaller is minified, which the atlas's mip levels handle.
   float emSize = 48.0f;
   // How far the field reaches beyond each glyph's outline, in texels: the widest an outline
   // can be, and the room each glyph has around it in the atlas.
   int32_t padding = 6;
};

// The codepoints a font is compiled with: printable ASCII and the Latin-1 Supplement, which
// cover English and most Western European languages.
std::span<const char32_t> GetDefaultFontCodepoints();

// Compiles a TrueType (.ttf) or OpenType (.otf) file held in memory into a Font with the
// codepoints given, that the font has glyphs for, plus the font's own missing glyph. Glyphs are
// rasterised as signed distance fields by stb_truetype and packed into an atlas, which is given
// mip levels. Throws std::runtime_error if the data is not a font stb_truetype can read.
Font ImportFont(std::span<const std::byte> fileData, std::span<const char32_t> codepoints, const FontImportSettings& settings = {});

}
