#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Renderer/Color.h"

#include <rtm/types.h>

#include <cstdint>
#include <span>
#include <vector>

// What the UI draws in a frame, as triangles: the boundary between the UI, which works out what to
// draw on the CPU (with no graphics device, so a headless game builds its UI too), and the
// renderer, which draws it (see Renderer/UiRenderer.h). Dear ImGui hands its renderers the same
// thing, for the same reason.
//
// Nearly everything is a textured, coloured quad: a rectangle samples a white texel, an image its
// texture, and a glyph its font's atlas. The exception is a filled polygon, for shapes drawn from
// their geometry rather than from an image, such as the Pikzel mark on the player's loading
// screen: it samples the white texel too, so it shares draw commands with rectangles. Quads go into one vertex and one index buffer, in the
// order they were added, which is the order they are drawn in: later quads are on top. A draw
// command covers a run of them that share a texture and a way of drawing, so a HUD of text in one
// font and a few images is a handful of draw calls.
//
// Positions are in the target's pixels, +y down, from its top left corner. The UI scales its own
// units to pixels as it adds quads (see UiContext.h), so the renderer need not know about them.
namespace Pikzel {

struct Font;
struct TextLayout;

// A vertex of a UI quad. color is the vertex's colour as 8-bit sRGB components, red in the lowest
// byte: colours are given to the UI in linear values, like every Color in the engine, but 8 bits
// are too few for linear values, whose darks would band, so they are encoded to sRGB on the way
// in, and the shader decodes them (see Ui.slang).
struct UiVertex {
   float x = 0.0f;
   float y = 0.0f;
   float u = 0.0f;
   float v = 0.0f;
   uint32_t color = 0;
};

// What a draw command samples.
enum class UiTextureSource : uint8_t {
   // A white texel: solid rectangles.
   White,
   // A texture asset: images.
   Texture,
   // A font asset's atlas, drawn as a signed distance field (see UI/Font.h).
   Font,
};

// The outline drawn around text: a band outside the glyphs' edges, width ems wide, beneath them.
// No wider than the font's distanceRange, beyond which the field has nothing to find.
struct TextOutline {
   float width = 0.0f;
   Color color = {0.0f, 0.0f, 0.0f, 1.0f};

   bool operator==(const TextOutline& other) const {
      return width == other.width && color.r == other.color.r && color.g == other.color.g && color.b == other.color.b && color.a == other.color.a;
   }
};

struct UiDrawCommand {
   UiTextureSource source = UiTextureSource::White;
   // The texture or font, for those sources.
   AssetId asset;
   // For fonts: the font's distanceRange, and the outline, which the shader needs to find edges.
   float distanceRange = 0.0f;
   TextOutline outline;
   uint32_t firstIndex = 0;
   uint32_t indexCount = 0;
};

class UiDrawList {
public:
   void Clear();

   // A solid rectangle, from (left, top) to (right, bottom) in pixels.
   void AddRect(float left, float top, float right, float bottom, const Color& color);

   // A texture asset's image stretched over a rectangle, multiplied by tint.
   void AddImage(AssetId texture, float left, float top, float right, float bottom, const Color& tint);

   // A filled convex polygon, its points in pixels, in order around it either way. Its edges are
   // anti-aliased, as Dear ImGui's are: the polygon is drawn half a pixel smaller than its points,
   // inside a fringe one pixel wide that fades from color to transparent. Unlike a rectangle's,
   // a sloping edge would otherwise be a visible staircase of pixels.
   //
   // Two polygons that share an edge both fade along it, so the background shows through as a
   // faint seam: fill their outline first, beneath them, so that it shows instead.
   void AddConvexPolygon(std::span<const rtm::float2f> points, const Color& color);

   // The glyphs of a layout made with font (font asset fontId), at scale pixels per layout unit,
   // with the layout's top left corner at (x, y) pixels.
   void AddText(AssetId fontId, const Font& font, const TextLayout& layout, float x, float y, float scale, const Color& color, const TextOutline& outline = {});

   std::span<const UiVertex> GetVertices() const;
   std::span<const uint32_t> GetIndices() const;
   std::span<const UiDrawCommand> GetCommands() const;
   bool IsEmpty() const;

private:
   // Makes the last command one that draws with this source, asset and outline, starting a new
   // one unless it already does.
   void UseCommand(UiTextureSource source, AssetId asset, float distanceRange, const TextOutline& outline);
   void AddQuad(float left, float top, float right, float bottom, float u0, float v0, float u1, float v1, uint32_t color);

   std::vector<UiVertex> m_Vertices;
   std::vector<uint32_t> m_Indices;
   std::vector<UiDrawCommand> m_Commands;
};

// A linear Color as a UiVertex colour: 8-bit sRGB, red in the lowest byte.
uint32_t PackUiColor(const Color& color);

}
