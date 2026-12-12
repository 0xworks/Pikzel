#include "PikzelPlayer/LoadingScreen.h"
#include "Pikzel/UI/DefaultFont.h"
#include "Pikzel/UI/Font.h"
#include "Pikzel/UI/TextLayout.h"

#include <rtm/types.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <numbers>
#include <span>
#include <utility>

namespace Pikzel {

namespace {

// Sizes are in pixels on a screen 1080 pixels tall, and scale with the screen's height, so the
// screen looks the same at any resolution.
constexpr float s_ReferenceHeight = 1080.0f;
constexpr float s_TitleSize = 44.0f;
constexpr float s_BarWidth = 280.0f;
constexpr float s_BarHeight = 3.0f;
constexpr float s_BarGap = 32.0f;
// The bar's moving part, as a fraction of its width, and the seconds it takes to cross it.
constexpr float s_BarSegment = 0.3f;
constexpr float s_BarCrossingTime = 1.1f;
constexpr float s_CreditSize = 22.0f;
constexpr float s_MarkHeight = 56.0f;
constexpr float s_MarkGap = 16.0f;
constexpr float s_Margin = 44.0f;

// The editor's palette (see docs/branding/README.md): light text for a dark background, a
// quieter grey for the credit, and the mark's own colours.
const Color s_TitleColor = Color::FromSrgbHex(0xF3F4F6);
const Color s_CreditColor = Color::FromSrgbHex(0x9CA3AF);
const Color s_BarTrackColor = Color::FromSrgbHex(0xF3F4F6, 0.12f);
const Color s_BrandCoral = Color::FromSrgbHex(0xF97066);
const Color s_BrandIndigoLight = Color::FromSrgbHex(0xA5B4FC);
const Color s_BrandIndigo = Color::FromSrgbHex(0x6366F1);
const Color s_BrandIndigoDark = Color::FromSrgbHex(0x4F46E5);

// The mark's viewBox (docs/branding/logo.svg).
constexpr float s_MarkViewBoxWidth = 102.0f;
constexpr float s_MarkViewBoxHeight = 150.0f;
// The middle of the mark's cube, from the top, in viewBox units: what the credit's text is
// centred on, as the cube, not the stem's tail, is what the eye takes as the mark.
constexpr float s_MarkCubeMiddle = 49.0f;


Color
Faded(Color color, const float opacity) {
   color.a *= opacity;
   return color;
}


// Draws the Pikzel mark, height pixels tall, with its top left corner at (left, top). The geometry
// is the editor's (see PikzelImGui/Branding.cpp, which explains it): a stem, and an isometric cube
// 80 wide whose top face is 46 tall and whose sides are 52.
void
AddMark(UiDrawList& drawList, const float left, const float top, const float height, const float opacity) {
   const float scale = height / s_MarkViewBoxHeight;
   const auto fill = [&](const std::initializer_list<rtm::float2f> points, const Color& color) {
      std::array<rtm::float2f, 6> pixels;
      std::ranges::transform(points, pixels.begin(), [&](const rtm::float2f point) {
         return rtm::float2f{left + point.x * scale, top + point.y * scale};
      });
      drawList.AddConvexPolygon(std::span(pixels).first(points.size()), Faded(color, opacity));
   };

   fill({{0.0f, 10.35f}, {14.0f, 18.4f}, {14.0f, 150.0f}, {0.0f, 141.95f}}, s_BrandCoral);

   // The cube's outline goes first, beneath its faces, so that the seams between them show the
   // cube's colour rather than the background (see UiDrawList::AddConvexPolygon). Faded, the
   // faces let it show through, but only along their edges, at the opacity they share.
   fill({{62.0f, 0.0f}, {102.0f, 23.0f}, {102.0f, 75.0f}, {62.0f, 98.0f}, {22.0f, 75.0f}, {22.0f, 23.0f}}, s_BrandIndigo);
   fill({{62.0f, 0.0f}, {102.0f, 23.0f}, {62.0f, 46.0f}, {22.0f, 23.0f}}, s_BrandIndigoLight);
   fill({{22.0f, 23.0f}, {62.0f, 46.0f}, {62.0f, 98.0f}, {22.0f, 75.0f}}, s_BrandIndigo);
   fill({{62.0f, 46.0f}, {102.0f, 23.0f}, {102.0f, 75.0f}, {62.0f, 98.0f}}, s_BrandIndigoDark);
}

}


LoadingScreen::LoadingScreen(AssetManager& assets, std::string title)
: m_Title(std::move(title))
, m_Font(assets.Load<FontAsset>(GetDefaultFontId())) {}


Color
LoadingScreen::GetBackgroundColor() {
   return Color::FromSrgbHex(0x0E0F13);
}


const UiDrawList&
LoadingScreen::Draw(const float width, const float height, const float time, const float opacity) {
   m_DrawList.Clear();
   if (opacity <= 0.0f) {
      return m_DrawList;
   }
   const float scale = height / s_ReferenceHeight;

   // The bar, a little below the middle, with the title above it. Its segment eases back and
   // forth, slowing at the ends, along a cosine.
   const float barLeft = std::round((width - s_BarWidth * scale) / 2.0f);
   const float barTop = std::round(height * 0.55f);
   const float barWidth = s_BarWidth * scale;
   const float barHeight = std::max(1.0f, std::round(s_BarHeight * scale));
   m_DrawList.AddRect(barLeft, barTop, barLeft + barWidth, barTop + barHeight, Faded(s_BarTrackColor, opacity));
   const float sweep = 0.5f - 0.5f * std::cos(time * std::numbers::pi_v<float> / s_BarCrossingTime);
   const float segmentLeft = barLeft + sweep * barWidth * (1.0f - s_BarSegment);
   m_DrawList.AddRect(segmentLeft, barTop, segmentLeft + barWidth * s_BarSegment, barTop + barHeight, Faded(s_BrandIndigo, opacity));

   // The mark in the bottom right corner.
   const float markHeight = s_MarkHeight * scale;
   const float markWidth = markHeight * s_MarkViewBoxWidth / s_MarkViewBoxHeight;
   const float markLeft = width - s_Margin * scale - markWidth;
   const float markTop = height - s_Margin * scale - markHeight;
   AddMark(m_DrawList, markLeft, markTop, markHeight, opacity);

   const FontAsset* fontAsset = m_Font.Get();
   if (fontAsset == nullptr) {
      return m_DrawList;
   }
   const Font* font = &fontAsset->font;
   const AssetId fontId = GetDefaultFontId();
   // Layouts are measured in pixels (their size is the font's em in pixels), so they are drawn at
   // a scale of 1.
   const TextLayout title = LayoutText(*font, m_Title, {.size = s_TitleSize * scale});
   m_DrawList.AddText(fontId, *font, title, std::round((width - title.width) / 2.0f), barTop - s_BarGap * scale - title.height, 1.0f, Faded(s_TitleColor, opacity));

   // The credit, to the mark's left, its line centred on the mark's cube.
   const TextLayout credit = LayoutText(*font, "Made with Pikzel Engine", {.size = s_CreditSize * scale});
   const float creditTop = std::round(markTop + s_MarkCubeMiddle * markHeight / s_MarkViewBoxHeight - credit.height / 2.0f);
   m_DrawList.AddText(fontId, *font, credit, std::round(markLeft - s_MarkGap * scale - credit.width), creditTop, 1.0f, Faded(s_CreditColor, opacity));
   return m_DrawList;
}

}
