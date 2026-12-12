#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/UI/DefaultFont.h"
#include "Pikzel/UI/TextLayout.h"
#include "Pikzel/UI/UiContext.h"
#include "Pikzel/UI/UiDrawList.h"
#include "UI/TestFont.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

const pk::AssetId s_TextureId{.High = 0x1111, .Low = 0x2222};
const pk::AssetId s_OtherTextureId{.High = 0x3333, .Low = 0x4444};
const pk::Color s_White = {1.0f, 1.0f, 1.0f, 1.0f};

// A UI with the default font loaded, laying out for a view of width by height pixels.
struct TestUi {
   pk::JobPool jobs{{.name = "Background worker", .threadCount = 1}};
   pk::AssetManager assets{{}, jobs};
   pk::UiContext ui{assets};

   TestUi(const float width, const float height) {
      assets.Add(pk::GetDefaultFontId(), pk::FontAsset{.name = "Noto Sans", .font = GetTestFont()});
      ui.SetViewSize(width, height);
      ui.BeginFrame();
   }

   // The bounds of the vertices of the draw list's last command, in pixels.
   std::array<float, 4> GetLastBounds() const {
      const pk::UiDrawList& list = ui.GetDrawList();
      const pk::UiDrawCommand& command = list.GetCommands().back();
      std::array<float, 4> bounds = {INFINITY, INFINITY, -INFINITY, -INFINITY};
      for (uint32_t i = command.firstIndex; i < command.firstIndex + command.indexCount; ++i) {
         const pk::UiVertex& vertex = list.GetVertices()[list.GetIndices()[i]];
         bounds = {std::min(bounds[0], vertex.x), std::min(bounds[1], vertex.y), std::max(bounds[2], vertex.x), std::max(bounds[3], vertex.y)};
      }
      return bounds;
   }
};

}


TEST_CASE("UI colours are packed as 8-bit sRGB", "[ui]") {
   CHECK(pk::PackUiColor({1.0f, 0.0f, 0.0f, 1.0f}) == 0xff0000ffu);
   CHECK(pk::PackUiColor({0.0f, 0.0f, 1.0f, 0.0f}) == 0x00ff0000u);
   // Linear 0.5 is about 188 in sRGB; alpha is not encoded.
   const uint32_t grey = pk::PackUiColor({0.5f, 0.5f, 0.5f, 0.5f});
   CHECK((grey & 0xff) == 188);
   CHECK((grey >> 24) == 128);
}


TEST_CASE("Draw list quads that share a texture share a command", "[ui]") {
   pk::UiDrawList list;
   CHECK(list.IsEmpty());

   list.AddRect(0.0f, 0.0f, 10.0f, 10.0f, s_White);
   list.AddRect(20.0f, 0.0f, 30.0f, 10.0f, s_White);
   list.AddImage(s_TextureId, 0.0f, 0.0f, 10.0f, 10.0f, s_White);
   list.AddImage(s_TextureId, 0.0f, 0.0f, 10.0f, 10.0f, s_White);
   list.AddImage(s_OtherTextureId, 0.0f, 0.0f, 10.0f, 10.0f, s_White);
   list.AddRect(0.0f, 0.0f, 10.0f, 10.0f, s_White);

   CHECK(list.GetVertices().size() == 24);
   CHECK(list.GetIndices().size() == 36);
   REQUIRE(list.GetCommands().size() == 4);
   CHECK(list.GetCommands()[0].source == pk::UiTextureSource::White);
   CHECK(list.GetCommands()[0].indexCount == 12);
   CHECK(list.GetCommands()[1].source == pk::UiTextureSource::Texture);
   CHECK(list.GetCommands()[1].asset == s_TextureId);
   CHECK(list.GetCommands()[1].firstIndex == 12);
   CHECK(list.GetCommands()[1].indexCount == 12);
   CHECK(list.GetCommands()[2].asset == s_OtherTextureId);
   CHECK(list.GetCommands()[3].source == pk::UiTextureSource::White);
   CHECK(list.GetCommands()[3].firstIndex == 30);

   list.Clear();
   CHECK(list.IsEmpty());
   CHECK(list.GetCommands().empty());
}


TEST_CASE("Text in a draw list is one quad a glyph, batched by font and outline", "[ui]") {
   const pk::Font& font = GetTestFont();
   const pk::AssetId fontId = pk::GetDefaultFontId();
   const pk::TextLayout layout = pk::LayoutText(font, "Hi there", {.size = 20.0f});
   pk::UiDrawList list;

   list.AddText(fontId, font, layout, 0.0f, 0.0f, 1.0f, s_White);
   list.AddText(fontId, font, layout, 0.0f, 100.0f, 1.0f, s_White);
   list.AddText(fontId, font, layout, 0.0f, 200.0f, 1.0f, s_White, {.width = 0.05f});
   list.AddText(fontId, font, pk::LayoutText(font, " ", {}), 0.0f, 0.0f, 1.0f, s_White);

   CHECK(list.GetVertices().size() == layout.glyphs.size() * 3 * 4);
   REQUIRE(list.GetCommands().size() == 2);
   CHECK(list.GetCommands()[0].source == pk::UiTextureSource::Font);
   CHECK(list.GetCommands()[0].distanceRange == font.distanceRange);
   CHECK(list.GetCommands()[0].indexCount == layout.glyphs.size() * 2 * 6);
   CHECK(list.GetCommands()[1].outline.width == 0.05f);

   // The first glyph's quad is its FontGlyph's, scaled from ems to pixels, from the pen.
   const pk::FontGlyph& h = font.GetGlyph(U'H');
   const pk::UiVertex& topLeft = list.GetVertices()[0];
   CHECK_THAT(topLeft.x, WithinAbs(layout.glyphs[0].x + h.left * 20.0f, 1e-4));
   CHECK_THAT(topLeft.y, WithinAbs(layout.glyphs[0].y + h.top * 20.0f, 1e-4));
   CHECK_THAT(topLeft.u, WithinAbs(h.atlasLeft / static_cast<float>(font.atlasWidth), 1e-6));
}


TEST_CASE("UI elements are placed by anchor and offset, in reference-height units", "[ui]") {
   // Half of 1080 tall: a unit is half a pixel, and the screen is 1920 units wide.
   TestUi test(960.0f, 540.0f);
   CHECK(test.ui.GetScale() == 0.5f);
   CHECK(test.ui.GetScreenSize().x == 1920.0f);
   CHECK(test.ui.GetScreenSize().y == 1080.0f);

   test.ui.Rect(pk::UiAnchor::TopLeft, {10.0f, 20.0f}, {100.0f, 50.0f}, s_White);
   CHECK(test.GetLastBounds() == std::array{5.0f, 10.0f, 55.0f, 35.0f});

   test.ui.Image(s_TextureId, pk::UiAnchor::BottomRight, {-10.0f, -20.0f}, {100.0f, 50.0f});
   CHECK(test.GetLastBounds() == std::array{905.0f, 505.0f, 955.0f, 530.0f});

   test.ui.Rect(pk::UiAnchor::Center, {0.0f, 0.0f}, {200.0f, 100.0f}, s_White);
   CHECK(test.GetLastBounds() == std::array{430.0f, 245.0f, 530.0f, 295.0f});
}


TEST_CASE("UI text is placed by its block's anchor point, on whole pixels", "[ui]") {
   TestUi test(1920.0f, 1080.0f);
   const pk::UiTextStyle style = {.size = 40.0f};
   const rtm::float2f size = test.ui.MeasureText("Score", style);
   CHECK(size.x > 0.0f);
   CHECK_THAT(size.y, WithinAbs(GetTestFont().lineHeight * 40.0f, 1e-4));

   test.ui.Text("Score", pk::UiAnchor::TopRight, {-40.0f, 40.0f}, style);
   REQUIRE(test.ui.GetDrawList().GetCommands().size() == 1);
   // The block's corner is snapped to a pixel; the first glyph's pen is the layout's.
   const pk::TextLayout layout = pk::LayoutText(GetTestFont(), "Score", {.size = 40.0f});
   const float cornerX = std::round(1920.0f - 40.0f - size.x);
   const pk::UiVertex& first = test.ui.GetDrawList().GetVertices()[0];
   CHECK_THAT(first.x, WithinAbs(cornerX + layout.glyphs[0].x + layout.glyphs[0].glyph->left * 40.0f, 1e-3));
   CHECK_THAT(first.y, WithinAbs(40.0f + layout.glyphs[0].y + layout.glyphs[0].glyph->top * 40.0f, 1e-3));
}


TEST_CASE("UI outlines are clamped to how far the font's field reaches", "[ui]") {
   TestUi test(1920.0f, 1080.0f);
   test.ui.Text("Wide", pk::UiAnchor::TopLeft, {0.0f, 0.0f}, {.outline = {.width = 10.0f}});
   REQUIRE(test.ui.GetDrawList().GetCommands().size() == 1);
   CHECK(test.ui.GetDrawList().GetCommands()[0].outline.width == GetTestFont().distanceRange);
}


TEST_CASE("UI frames clear the draw list and take up the view size", "[ui]") {
   TestUi test(1920.0f, 1080.0f);
   test.ui.Rect(pk::UiAnchor::TopLeft, {0.0f, 0.0f}, {10.0f, 10.0f}, s_White);

   // The size waits for the next frame, so a frame's elements are all laid out alike.
   test.ui.SetViewSize(960.0f, 540.0f);
   CHECK(test.ui.GetScale() == 1.0f);
   CHECK_FALSE(test.ui.GetDrawList().IsEmpty());

   test.ui.BeginFrame();
   CHECK(test.ui.GetScale() == 0.5f);
   CHECK(test.ui.GetDrawList().IsEmpty());

   // A view with no area draws nothing.
   test.ui.SetViewSize(0.0f, 0.0f);
   test.ui.BeginFrame();
   test.ui.Rect(pk::UiAnchor::TopLeft, {0.0f, 0.0f}, {10.0f, 10.0f}, s_White);
   test.ui.Text("Hidden", pk::UiAnchor::TopLeft, {0.0f, 0.0f});
   CHECK(test.ui.GetDrawList().IsEmpty());
}


TEST_CASE("UI text in a font that is not loaded is not drawn", "[ui]") {
   TestUi test(1920.0f, 1080.0f);
   // The manager has no directory to load from, so the font fails, and is reported once.
   test.ui.Text("Missing", pk::UiAnchor::TopLeft, {0.0f, 0.0f}, {.font = s_TextureId});
   CHECK(test.ui.GetDrawList().IsEmpty());
   CHECK(test.ui.MeasureText("Missing", {.font = s_TextureId}).x == 0.0f);
}


TEST_CASE("A convex polygon is filled with an anti-aliased fringe", "[ui]") {
   // A 10 by 10 square, given anticlockwise on screen: the fringe must still go outwards.
   const std::array<rtm::float2f, 4> square = {{{0.0f, 0.0f}, {0.0f, 10.0f}, {10.0f, 10.0f}, {10.0f, 0.0f}}};
   pk::UiDrawList list;
   list.AddConvexPolygon(square, s_White);

   // Two vertices for each point, two triangles for the fan, and two for each edge's fringe.
   REQUIRE(list.GetVertices().size() == 8);
   CHECK(list.GetIndices().size() == 3 * (2 + 2 * 4));
   REQUIRE(list.GetCommands().size() == 1);
   CHECK(list.GetCommands()[0].source == pk::UiTextureSource::White);
   CHECK(list.GetCommands()[0].indexCount == list.GetIndices().size());

   // The inner vertex of the first corner is half a pixel inside it, opaque; the outer one is
   // the corner's mitre, half a pixel out along both edges, and transparent.
   const pk::UiVertex& inner = list.GetVertices()[0];
   const pk::UiVertex& outer = list.GetVertices()[1];
   CHECK_THAT(inner.x, WithinAbs(0.5f, 1e-5f));
   CHECK_THAT(inner.y, WithinAbs(0.5f, 1e-5f));
   CHECK((inner.color >> 24) == 0xff);
   CHECK_THAT(outer.x, WithinAbs(-0.5f, 1e-5f));
   CHECK_THAT(outer.y, WithinAbs(-0.5f, 1e-5f));
   CHECK((outer.color >> 24) == 0);
   CHECK((outer.color & 0x00ffffffu) == (inner.color & 0x00ffffffu));
}


TEST_CASE("A polygon shares a draw command with rectangles", "[ui]") {
   const std::array<rtm::float2f, 3> triangle = {{{0.0f, 0.0f}, {10.0f, 0.0f}, {0.0f, 10.0f}}};
   pk::UiDrawList list;
   list.AddRect(0.0f, 0.0f, 5.0f, 5.0f, s_White);
   list.AddConvexPolygon(triangle, s_White);
   CHECK(list.GetCommands().size() == 1);

   // Fewer than three points is nothing to fill.
   list.AddConvexPolygon(std::span(triangle).first(2), s_White);
   CHECK(list.GetIndices().size() == 6 + 3 * (1 + 2 * 3));
}
