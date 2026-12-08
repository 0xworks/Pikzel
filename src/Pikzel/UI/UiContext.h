#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Renderer/Color.h"
#include "Pikzel/UI/TextLayout.h"
#include "Pikzel/UI/UiDrawList.h"

#include <rtm/types.h>

#include <cstdint>
#include <span>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

// The game's user interface: text, images and rectangles placed on the screen by gameplay, every
// frame, in immediate mode. See docs/RuntimeUI.md for the design, and why it is immediate mode.
//
// Immediate mode
// --------------
// Nothing is created and kept. Each frame, gameplay calls Text, Image and Rect for whatever should
// be on screen now, and they add quads to the frame's draw list; whatever is not called this frame
// is not shown. A timer is a Text call with the time in it, every frame. There is no label object
// to keep up to date, so the UI cannot show stale state, and there is nothing to destroy.
//
// Units and anchors
// -----------------
// The UI is laid out in units of a reference height (1080 by default): whatever the view's size in
// pixels, it is referenceHeight units tall, and as many wide as its aspect ratio makes it. A HUD
// laid out for 1920 x 1080 then looks the same at 4K and in a small editor viewport. Height rather
// than width, so that a wider screen gives more room at the sides rather than shrinking everything.
//
// Each element is placed relative to one of nine anchors: the corners, the middles of the edges, and
// the centre. The anchor is both the point of the screen and the point of the element that the
// offset joins: a TopRight element with an offset of (-40, 40) has its top right corner 40 units in
// from the screen's top right corner. Offsets are +x right and +y down, in units.
//
// The frame
// ---------
// The World begins the UI's frame before gameplay, which clears the draw list, and the host draws
// the list after the world's update (see "Where it runs in the frame" in docs/RuntimeUI.md). While
// the game is paused, gameplay does not run and the frame does not begin, so the last frame's UI
// stays on screen.
//
// Fonts are loaded by id through the asset manager the first time text uses them. Until one has
// loaded, text in it is not drawn; a font that fails to load is reported once. Text with no font
// given uses the engine's default font (see DefaultFont.h), which the program must have added to
// the asset manager.
//
// The UI needs no graphics device: the draw list is plain data, which a headless game builds and
// ignores, and tests inspect.
namespace Pikzel {

enum class UiAnchor : uint8_t {
   TopLeft,
   Top,
   TopRight,
   Left,
   Center,
   Right,
   BottomLeft,
   Bottom,
   BottomRight,
};

struct UiTextStyle {
   // A font asset, or the default font if null.
   AssetId font;
   // The font's em, in units.
   float size = 32.0f;
   Color color = {1.0f, 1.0f, 1.0f, 1.0f};
   TextAlign align = TextAlign::Left;
   // In units; 0 for no wrapping.
   float maxWidth = 0.0f;
   // Width in ems, at most the font's distanceRange.
   TextOutline outline;
};

class UiContext {
public:
   static constexpr float DefaultReferenceHeight = 1080.0f;

   explicit UiContext(AssetManager& assets);

   UiContext(const UiContext&) = delete;
   UiContext& operator=(const UiContext&) = delete;
   UiContext(UiContext&&) = delete;
   UiContext& operator=(UiContext&&) = delete;

   // The view the UI is drawn over, in pixels, as of the next BeginFrame. The host sets it from
   // where it draws the game: the window, or an editor's viewport. A view with no area draws
   // nothing.
   void SetViewSize(float width, float height);
   // How many units tall the view is (see "Units and anchors" above).
   void SetReferenceHeight(float height);
   float GetReferenceHeight() const;

   // Starts a frame: clears the draw list, and takes up the view size.
   void BeginFrame();
   // Clears the draw list, for when the game stops.
   void Clear();

   // The view's size in units, and how many pixels a unit is.
   rtm::float2f GetScreenSize() const;
   float GetScale() const;

   // Text, with its block's anchor point offset from the screen's.
   void Text(std::string_view text, UiAnchor anchor, rtm::float2f offset, const UiTextStyle& style = {});
   // The size text would take, in units, without drawing it. Zero until the font has loaded.
   rtm::float2f MeasureText(std::string_view text, const UiTextStyle& style = {});
   // A solid rectangle of size units.
   void Rect(UiAnchor anchor, rtm::float2f offset, rtm::float2f size, const Color& color);
   // A texture asset stretched over a rectangle of size units, multiplied by tint. Drawn once the
   // renderer has loaded the texture.
   void Image(AssetId texture, UiAnchor anchor, rtm::float2f offset, rtm::float2f size, const Color& tint = {1.0f, 1.0f, 1.0f, 1.0f});

   const UiDrawList& GetDrawList() const;

   // Forgets the loaded copies of these assets, for when they have been compiled again: text in a
   // forgotten font is drawn again once it has reloaded.
   void InvalidateAssets(std::span<const AssetId> ids);

private:
   // The font, or null while it loads or if it failed to.
   const Font* FindFont(AssetId id);
   // The top left corner, in units, of an element of size units placed at anchor and offset.
   rtm::float2f Place(UiAnchor anchor, rtm::float2f offset, rtm::float2f size) const;

   AssetManager& m_Assets;
   float m_ReferenceHeight = DefaultReferenceHeight;
   float m_PendingWidth = 0.0f;
   float m_PendingHeight = 0.0f;
   float m_ViewWidth = 0.0f;
   float m_ViewHeight = 0.0f;
   UiDrawList m_DrawList;
   std::unordered_map<AssetId, AssetHandle<FontAsset>> m_Fonts;
   std::unordered_set<AssetId> m_ReportedFonts;
};

}
