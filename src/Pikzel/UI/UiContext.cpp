#include "Pikzel/UI/UiContext.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/UI/DefaultFont.h"

#include <algorithm>
#include <cmath>

namespace Pikzel {

namespace {

// Where along each axis an anchor is: 0 for left or top, 0.5 for the middle, 1 for right or bottom.
rtm::float2f
GetAnchorFraction(const UiAnchor anchor) {
   switch (anchor) {
      case UiAnchor::TopLeft:
         return {0.0f, 0.0f};
      case UiAnchor::Top:
         return {0.5f, 0.0f};
      case UiAnchor::TopRight:
         return {1.0f, 0.0f};
      case UiAnchor::Left:
         return {0.0f, 0.5f};
      case UiAnchor::Center:
         return {0.5f, 0.5f};
      case UiAnchor::Right:
         return {1.0f, 0.5f};
      case UiAnchor::BottomLeft:
         return {0.0f, 1.0f};
      case UiAnchor::Bottom:
         return {0.5f, 1.0f};
      case UiAnchor::BottomRight:
         return {1.0f, 1.0f};
   }
   return {0.0f, 0.0f};
}


TextLayoutSettings
GetLayoutSettings(const UiTextStyle& style) {
   return {.size = style.size, .maxWidth = style.maxWidth, .align = style.align};
}

}


UiContext::UiContext(AssetManager& assets)
: m_Assets(assets) {}


void
UiContext::SetViewSize(const float width, const float height) {
   m_PendingWidth = std::max(width, 0.0f);
   m_PendingHeight = std::max(height, 0.0f);
}


void
UiContext::SetReferenceHeight(const float height) {
   if (height > 0.0f && std::isfinite(height)) {
      m_ReferenceHeight = height;
   }
}


float
UiContext::GetReferenceHeight() const {
   return m_ReferenceHeight;
}


void
UiContext::BeginFrame() {
   m_ViewWidth = m_PendingWidth;
   m_ViewHeight = m_PendingHeight;
   m_DrawList.Clear();
}


void
UiContext::Clear() {
   m_DrawList.Clear();
}


rtm::float2f
UiContext::GetScreenSize() const {
   const float scale = GetScale();
   return scale > 0.0f ? rtm::float2f{m_ViewWidth / scale, m_ReferenceHeight} : rtm::float2f{0.0f, 0.0f};
}


float
UiContext::GetScale() const {
   return m_ViewHeight / m_ReferenceHeight;
}


void
UiContext::Text(const std::string_view text, const UiAnchor anchor, const rtm::float2f offset, const UiTextStyle& style) {
   const float scale = GetScale();
   const AssetId fontId = style.font == AssetId{} ? GetDefaultFontId() : style.font;
   const Font* font = FindFont(fontId);
   if (scale <= 0.0f || font == nullptr || text.empty()) {
      return;
   }
   const TextLayout layout = LayoutText(*font, text, GetLayoutSettings(style));
   const rtm::float2f corner = Place(anchor, offset, {layout.width, layout.height});
   // The block's corner is put on a whole pixel, so that a glyph falls on the atlas's texels the
   // same way wherever the text is, and small text does not shimmer as it moves by fractions.
   const float x = std::round(corner.x * scale);
   const float y = std::round(corner.y * scale);
   // An outline is limited by how far the font's field reaches.
   TextOutline outline = style.outline;
   outline.width = std::clamp(outline.width, 0.0f, font->distanceRange);
   m_DrawList.AddText(fontId, *font, layout, x, y, scale, style.color, outline);
}


rtm::float2f
UiContext::MeasureText(const std::string_view text, const UiTextStyle& style) {
   const Font* font = FindFont(style.font == AssetId{} ? GetDefaultFontId() : style.font);
   if (font == nullptr) {
      return {0.0f, 0.0f};
   }
   const TextLayout layout = LayoutText(*font, text, GetLayoutSettings(style));
   return {layout.width, layout.height};
}


void
UiContext::Rect(const UiAnchor anchor, const rtm::float2f offset, const rtm::float2f size, const Color& color) {
   const float scale = GetScale();
   if (scale <= 0.0f) {
      return;
   }
   const rtm::float2f corner = Place(anchor, offset, size);
   m_DrawList.AddRect(corner.x * scale, corner.y * scale, (corner.x + size.x) * scale, (corner.y + size.y) * scale, color);
}


void
UiContext::Image(const AssetId texture, const UiAnchor anchor, const rtm::float2f offset, const rtm::float2f size, const Color& tint) {
   const float scale = GetScale();
   if (scale <= 0.0f || texture == AssetId{}) {
      return;
   }
   const rtm::float2f corner = Place(anchor, offset, size);
   m_DrawList.AddImage(texture, corner.x * scale, corner.y * scale, (corner.x + size.x) * scale, (corner.y + size.y) * scale, tint);
}


const UiDrawList&
UiContext::GetDrawList() const {
   return m_DrawList;
}


void
UiContext::InvalidateAssets(const std::span<const AssetId> ids) {
   for (const AssetId id : ids) {
      m_Fonts.erase(id);
      m_ReportedFonts.erase(id);
   }
}


const Font*
UiContext::FindFont(const AssetId id) {
   auto found = m_Fonts.find(id);
   if (found == m_Fonts.end()) {
      found = m_Fonts.emplace(id, m_Assets.Load<FontAsset>(id)).first;
   }
   const AssetHandle<FontAsset>& handle = found->second;
   if (handle.IsFailed() && m_ReportedFonts.insert(id).second) {
      PKZL_CORE_LOG_ERROR("The UI could not load font {}: {}", id, handle.GetError());
   }
   const FontAsset* asset = handle.Get();
   return asset ? &asset->font : nullptr;
}


rtm::float2f
UiContext::Place(const UiAnchor anchor, const rtm::float2f offset, const rtm::float2f size) const {
   const rtm::float2f fraction = GetAnchorFraction(anchor);
   const rtm::float2f screen = GetScreenSize();
   return {fraction.x * (screen.x - size.x) + offset.x, fraction.y * (screen.y - size.y) + offset.y};
}

}
