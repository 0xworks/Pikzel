#include "Pikzel/UI/UiDrawList.h"
#include "Pikzel/UI/Font.h"
#include "Pikzel/UI/TextLayout.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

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


// The fringe is built as Dear ImGui builds its anti-aliased fills (ImDrawList::AddConvexPolyFilled).
// Each point gets a normal pointing out of the polygon, the average of its two edges' normals, and
// two vertices: one half a pixel inside, in the polygon's colour, and one half a pixel outside,
// transparent. The inner vertices are filled as a fan, and each edge's four vertices as a quad,
// over which the GPU blends the colour out to nothing.
//
// The average of two unit normals is shorter than either where the edges meet at an angle, so it
// is divided by its squared length, which lengthens it to reach the point where the two offset
// edges cross (a mitre). Very sharp corners would push that point far out, so the lengthening is
// limited, as ImGui limits it.
void
UiDrawList::AddConvexPolygon(const std::span<const rtm::float2f> points, const Color& color) {
   const std::size_t count = points.size();
   if (count < 3) {
      return;
   }
   UseCommand(UiTextureSource::White, {}, 0.0f, {});
   const uint32_t packedColor = PackUiColor(color);
   const uint32_t transparent = packedColor & 0x00ffffffu;

   // Which way round the points go, from the sign of the polygon's area (the shoelace formula),
   // so that the normals can be made to point outwards either way. With +y down, a positive
   // area means clockwise on screen, for which (dy, -dx) points out of the polygon.
   float doubleArea = 0.0f;
   for (std::size_t i = 0; i < count; ++i) {
      const rtm::float2f& a = points[i];
      const rtm::float2f& b = points[(i + 1) % count];
      doubleArea += a.x * b.y - b.x * a.y;
   }
   const float outward = doubleArea >= 0.0f ? 1.0f : -1.0f;

   // Each edge's outward unit normal: edge i runs from point i to point i + 1.
   std::vector<rtm::float2f> edgeNormals(count);
   for (std::size_t i = 0; i < count; ++i) {
      const rtm::float2f& a = points[i];
      const rtm::float2f& b = points[(i + 1) % count];
      const float dx = b.x - a.x;
      const float dy = b.y - a.y;
      const float length = std::sqrt(dx * dx + dy * dy);
      const float inverseLength = length > 0.0f ? outward / length : 0.0f;
      edgeNormals[i] = {dy * inverseLength, -dx * inverseLength};
   }

   constexpr float s_HalfFringe = 0.5f;
   constexpr float s_MaxMitreScale = 100.0f;
   const auto first = static_cast<uint32_t>(m_Vertices.size());
   for (std::size_t i = 0; i < count; ++i) {
      const rtm::float2f& before = edgeNormals[(i + count - 1) % count];
      const rtm::float2f& after = edgeNormals[i];
      float nx = (before.x + after.x) * 0.5f;
      float ny = (before.y + after.y) * 0.5f;
      const float squaredLength = nx * nx + ny * ny;
      if (squaredLength > 1e-6f) {
         const float scale = std::min(1.0f / squaredLength, s_MaxMitreScale);
         nx *= scale;
         ny *= scale;
      }
      const rtm::float2f& point = points[i];
      // Vertices 2i (inner) and 2i + 1 (outer), at the white texel's centre.
      m_Vertices.push_back({.x = point.x - nx * s_HalfFringe, .y = point.y - ny * s_HalfFringe, .u = 0.5f, .v = 0.5f, .color = packedColor});
      m_Vertices.push_back({.x = point.x + nx * s_HalfFringe, .y = point.y + ny * s_HalfFringe, .u = 0.5f, .v = 0.5f, .color = transparent});
   }

   const auto inner = [first](const std::size_t i) {
      return first + static_cast<uint32_t>(2 * i);
   };
   const auto outer = [first](const std::size_t i) {
      return first + static_cast<uint32_t>(2 * i + 1);
   };
   const std::size_t indexCountBefore = m_Indices.size();
   for (std::size_t i = 1; i + 1 < count; ++i) {
      m_Indices.insert(m_Indices.end(), {inner(0), inner(i), inner(i + 1)});
   }
   for (std::size_t i = 0; i < count; ++i) {
      const std::size_t j = (i + 1) % count;
      m_Indices.insert(m_Indices.end(), {inner(i), inner(j), outer(j), inner(i), outer(j), outer(i)});
   }
   m_Commands.back().indexCount += static_cast<uint32_t>(m_Indices.size() - indexCountBefore);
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
