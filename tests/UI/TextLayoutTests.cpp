#include "Pikzel/UI/TextLayout.h"
#include "UI/TestFont.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <string>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;


TEST_CASE("UTF-8 is decoded, with malformed sequences replaced", "[ui][text]") {
   CHECK(pk::DecodeUtf8("Ab") == U"Ab");
   CHECK(pk::DecodeUtf8("caf\xC3\xA9") == U"caf\u00E9");
   CHECK(pk::DecodeUtf8("\xE2\x82\xAC") == U"\u20AC");
   CHECK(pk::DecodeUtf8("\xF0\x9F\x99\x82") == U"\U0001F642");

   // A stray continuation byte, a truncated sequence, an overlong encoding and a surrogate.
   CHECK(pk::DecodeUtf8("a\x80z") == U"a\uFFFDz");
   CHECK(pk::DecodeUtf8("a\xE2\x82") == U"a\uFFFD");
   CHECK(pk::DecodeUtf8("\xC0\xAF") == U"\uFFFD");
   CHECK(pk::DecodeUtf8("\xED\xA0\x80").front() == U'\uFFFD');
}


TEST_CASE("Text is laid out along a baseline, with its size scaling it", "[ui][text]") {
   const pk::Font& font = GetTestFont();

   const pk::TextLayout layout = pk::LayoutText(font, "Hi", {.size = 10.0f});
   REQUIRE(layout.glyphs.size() == 2);
   CHECK(layout.lineCount == 1);
   CHECK(layout.size == 10.0f);
   CHECK_THAT(layout.glyphs[0].x, WithinAbs(0.0, 1e-5));
   CHECK_THAT(layout.glyphs[0].y, WithinAbs(font.ascender * 10.0f, 1e-4));
   const float advance = font.GetGlyph(U'H').advance + font.GetKerning(U'H', U'i');
   CHECK_THAT(layout.glyphs[1].x, WithinAbs(advance * 10.0f, 1e-4));
   CHECK_THAT(layout.width, WithinAbs((advance + font.GetGlyph(U'i').advance) * 10.0f, 1e-4));

   const pk::TextLayout twice = pk::LayoutText(font, "Hi", {.size = 20.0f});
   CHECK_THAT(twice.width, WithinAbs(layout.width * 2.0f, 1e-4));
   CHECK_THAT(twice.height, WithinAbs(layout.height * 2.0f, 1e-4));
}


TEST_CASE("Spaces move the pen but are not listed; trailing spaces do not widen the block", "[ui][text]") {
   const pk::Font& font = GetTestFont();
   const pk::TextLayout word = pk::LayoutText(font, "a", {.size = 1.0f});
   const pk::TextLayout spaced = pk::LayoutText(font, "a   ", {.size = 1.0f});
   CHECK(spaced.glyphs.size() == 1);
   CHECK_THAT(spaced.width, WithinAbs(word.width, 1e-5));

   const pk::TextLayout between = pk::LayoutText(font, "a a", {.size = 1.0f});
   REQUIRE(between.glyphs.size() == 2);
   CHECK(between.glyphs[1].x > font.GetGlyph(U'a').advance);
}


TEST_CASE("Kerned pairs are drawn closer or further apart", "[ui][text]") {
   const pk::Font& font = GetTestFont();
   REQUIRE_FALSE(font.kerning.empty());
   // A kerned pair with both glyphs in the default set.
   const pk::FontKerning* pair = nullptr;
   for (const pk::FontKerning& candidate : font.kerning) {
      if (candidate.first >= U'A' && candidate.first <= U'z' && candidate.second >= U'A' && candidate.second <= U'z') {
         pair = &candidate;
         break;
      }
   }
   REQUIRE(pair != nullptr);
   const std::string text = {static_cast<char>(pair->first), static_cast<char>(pair->second)};
   const pk::TextLayout layout = pk::LayoutText(font, text, {.size = 1.0f});
   REQUIRE(layout.glyphs.size() == 2);
   CHECK_THAT(layout.glyphs[1].x, WithinAbs(font.GetGlyph(pair->first).advance + pair->adjustment, 1e-5));
}


TEST_CASE("Text wraps at spaces and newlines, and lines are aligned", "[ui][text]") {
   const pk::Font& font = GetTestFont();
   const float wordWidth = pk::LayoutText(font, "word", {.size = 1.0f}).width;

   const pk::TextLayout unwrapped = pk::LayoutText(font, "word word word", {.size = 1.0f});
   CHECK(unwrapped.lineCount == 1);

   // Room for two words a line, but not three.
   const pk::TextLayout wrapped = pk::LayoutText(font, "word word word", {.size = 1.0f, .maxWidth = wordWidth * 2.5f});
   CHECK(wrapped.lineCount == 2);
   CHECK(wrapped.width <= wordWidth * 2.5f);
   // The third word starts the second line.
   CHECK_THAT(wrapped.glyphs[8].x, WithinAbs(0.0, 1e-5));
   CHECK_THAT(wrapped.glyphs[8].y - wrapped.glyphs[0].y, WithinAbs(font.lineHeight, 1e-5));

   // A word wider than the width is left whole.
   const pk::TextLayout narrow = pk::LayoutText(font, "word", {.size = 1.0f, .maxWidth = wordWidth * 0.5f});
   CHECK(narrow.lineCount == 1);
   CHECK_THAT(narrow.width, WithinAbs(wordWidth, 1e-5));

   const pk::TextLayout lines = pk::LayoutText(font, "word\nw", {.size = 1.0f});
   CHECK(lines.lineCount == 2);
   CHECK_THAT(lines.height, WithinAbs(font.lineHeight * 2.0f, 1e-5));

   const pk::TextLayout centred = pk::LayoutText(font, "word\nw", {.size = 1.0f, .align = pk::TextAlign::Center});
   const pk::TextLayout right = pk::LayoutText(font, "word\nw", {.size = 1.0f, .align = pk::TextAlign::Right});
   const float shortWidth = font.GetGlyph(U'w').advance;
   CHECK_THAT(centred.glyphs.back().x, WithinAbs((wordWidth - shortWidth) * 0.5f, 1e-4));
   CHECK_THAT(right.glyphs.back().x, WithinAbs(wordWidth - shortWidth, 1e-4));
}
