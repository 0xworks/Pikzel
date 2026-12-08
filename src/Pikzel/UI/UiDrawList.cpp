#include "Pikzel/UI/UiDrawList.h"
#include "Pikzel/UI/Font.h"
#include "Pikzel/UI/TextLayout.h"

#include <algorithm>
#include <cmath>

namespace Pikzel {

namespace {

uint32_t
ToByte(const float value) {
   return static_cast<uint32_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
}

}


uint32_t
PackUiColor(const Color& color) {
   // Alpha is coverage, not light, so it is never encoded.
   return ToByte(LinearToSrgb(std::clamp(color.r, 0.0f, 1.0f))) | (ToByte(LinearToSrgb(std::clamp(color.g, 0.0f, 1.0f))) << 8) | (ToByte(LinearToSrgb(std::clamp(color.b, 0.0f, 1.0f))) << 16) | (ToByte(color.a) << 24);
}


void
UiDrawList::Clear() {
   m_Vertices.clear();
   m_Indices.clear();
   m_Commands.clear();
}


void
UiDrawList::AddRect(const float left, const float top, const float right, const float bottom, const Color& color) {
   UseCommand(UiTextureSource::White, {}, 0.0f, {});
   AddQuad(left, top, right, bottom, 0.0f, 0.0f, 1.0f, 1.0f, PackUiColor(color));
}


void
UiDrawList::AddImage(const AssetId texture, const float left, const float top, const float right, const float bottom, const Color& tint) {
   UseCommand(UiTextureSource::Texture, texture, 0.0f, {});
   AddQuad(left, top, right, bottom, 0.0f, 0.0f, 1.0f, 1.0f, PackUiColor(tint));
}


void
UiDrawList::AddText(const AssetId fontId, const Font& font, const TextLayout& layout, const float x, const float y, const float scale, const Color& color, const TextOutline& outline) {
   if (layout.glyphs.empty()) {
      return;
   }
   UseCommand(UiTextureSource::Font, fontId, font.distanceRange, outline);
   const uint32_t packedColor = PackUiColor(color);
   const float atlasWidth = static_cast<float>(font.atlasWidth);
   const float atlasHeight = static_cast<float>(font.atlasHeight);
   // A glyph's quad is in ems: the layout's size takes it to layout units, and scale on to pixels.
   const float em = layout.size * scale;
   for (const PositionedGlyph& positioned : layout.glyphs) {
      const FontGlyph& glyph = *positioned.glyph;
      const float penX = x + positioned.x * scale;
      const float penY = y + positioned.y * scale;
      AddQuad(
         penX + glyph.left * em,
         penY + glyph.top * em,
         penX + glyph.right * em,
         penY + glyph.bottom * em,
         static_cast<float>(glyph.atlasLeft) / atlasWidth,
         static_cast<float>(glyph.atlasTop) / atlasHeight,
         static_cast<float>(glyph.atlasRight) / atlasWidth,
         static_cast<float>(glyph.atlasBottom) / atlasHeight,
         packedColor
      );
   }
}


std::span<const UiVertex>
UiDrawList::GetVertices() const {
   return m_Vertices;
}


std::span<const uint32_t>
UiDrawList::GetIndices() const {
   return m_Indices;
}


std::span<const UiDrawCommand>
UiDrawList::GetCommands() const {
   return m_Commands;
}


bool
UiDrawList::IsEmpty() const {
   return m_Indices.empty();
}


void
UiDrawList::UseCommand(const UiTextureSource source, const AssetId asset, const float distanceRange, const TextOutline& outline) {
   if (!m_Commands.empty()) {
      const UiDrawCommand& last = m_Commands.back();
      if (last.source == source && last.asset == asset && last.distanceRange == distanceRange && last.outline == outline) {
         return;
      }
      // A command that never got any quads is reused rather than left behind empty.
      if (last.indexCount == 0) {
         m_Commands.pop_back();
      }
   }
   m_Commands.push_back({.source = source, .asset = asset, .distanceRange = distanceRange, .outline = outline, .firstIndex = static_cast<uint32_t>(m_Indices.size())});
}


void
UiDrawList::AddQuad(const float left, const float top, const float right, const float bottom, const float u0, const float v0, const float u1, const float v1, const uint32_t color) {
   const auto first = static_cast<uint32_t>(m_Vertices.size());
   m_Vertices.push_back({.x = left, .y = top, .u = u0, .v = v0, .color = color});
   m_Vertices.push_back({.x = right, .y = top, .u = u1, .v = v0, .color = color});
   m_Vertices.push_back({.x = right, .y = bottom, .u = u1, .v = v1, .color = color});
   m_Vertices.push_back({.x = left, .y = bottom, .u = u0, .v = v1, .color = color});
   for (const uint32_t corner : {0u, 1u, 2u, 0u, 2u, 3u}) {
      m_Indices.push_back(first + corner);
   }
   m_Commands.back().indexCount += 6;
}

}
