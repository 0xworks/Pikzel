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
#include <vector>

// The game's user interface: text, images, rectangles and buttons placed on the screen by
// gameplay, every frame, in immediate mode. See docs/RuntimeUI.md for the design, and why it is
// immediate mode.
//
// Immediate mode
// --------------
// Nothing is created and kept. Each frame, gameplay calls Text, Image, Rect and Button for
// whatever should be on screen now, and they add quads to the frame's draw list; whatever is not
// called this frame is not shown. A timer is a Text call with the time in it, every frame. A
// button is a function that draws the button and returns whether it was clicked. There is no
// widget object to keep up to date, so the UI cannot show stale state, and there is nothing to
// destroy.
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
// Layout stacks
// -------------
// Between BeginLayout and EndLayout, elements are not placed by their anchor and offset but one
// after another: down a column, or across a row. Stacks nest. A column of a given width stretches
// buttons to it, and aligns text within it by the text's alignment.
//
// A stack is placed by its own anchor, which needs its size, and its size is known only once
// everything in it has been called. So the size used is the one the stack had last frame,
// remembered by its ID: a stack whose contents change size settles one frame later.
//
// Widget IDs
// ----------
// A button keeps state between frames (whether it is held, whether it has the focus), and with no
// object to keep it in, the context keeps it, by an ID hashed from the button's label and the ID
// stack (PushId). Two buttons with the same label need different IDs: either push an ID around
// one, or give it a suffix after "##", which is hashed but not shown ("Delete##slot2"). A label
// whose text changes, such as a setting's current value, would change its ID with it, and lose the
// focus when pressed: after "###" only the suffix is hashed, so "Windowed###display" and
// "Full Screen###display" are the same button. State for an ID that is not called in a frame is
// dropped when the frame ends.
//
// Interaction
// -----------
// The context tracks three widgets by ID. Hot is the one under the pointer; active is the one the
// pointer button went down on, until it comes up; focused is the one keyboard and gamepad input acts
// on. A button is clicked when the pointer is released over the button it went down on (dragging
// off cancels it), or when Submit is pressed while it has the focus.
//
// Which widget is hot is decided by the frame before: of the widgets the pointer was over, the
// last one called, which is the one drawn on top. A button can therefore be clicked only from the
// second frame the pointer is over it.
//
// Focus navigation
// ----------------
// A navigation press moves the focus to the nearest focusable widget in that direction: scored by
// the distance along the direction, with the distance across it counting twice, so that pressing
// right in a grid stays in the row. In immediate mode a widget exists only while it is called, so
// every focusable widget's rectangle is recorded as it is called, and the move is worked out in
// EndFrame, against all of them. The focus therefore moves one frame after the press. Holding a
// direction repeats it, after a delay. With nothing focused, a navigation press focuses the first
// focusable widget called.
//
// The pointer does not move the focus, but clicking a widget focuses it. Whichever was used last,
// the pointer or navigation, shows its highlight: hover for the pointer, a focus ring for the keys
// and gamepad. Submit clicks the focused widget only while its ring shows: after the pointer has
// been used, the first press of Submit shows the ring, and the next clicks. Without a pointer (the
// cursor hidden for a camera), the keys are taken to be in use.
//
// The frame
// ---------
// The World begins the UI's frame before gameplay, with the frame's input, and ends it after late
// gameplay; the host draws the draw list after the world's update (see "Where it runs in the frame"
// in docs/RuntimeUI.md). While the game is paused, gameplay does not run and the frame does not
// begin, so the last frame's UI stays on screen, and its state stays as it was.
//
// Fonts are loaded by id through the asset manager the first time text uses them. Until one has
// loaded, text in it is not drawn; a font that fails to load is reported once. Text with no font
// given uses the engine's default font (see DefaultFont.h), which the program must have added to
// the asset manager.
//
// The UI needs no graphics device: the draw list is plain data, which a headless game builds and
// ignores, and tests inspect. Tests drive it with UiInput they make up.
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

enum class UiLayoutDirection : uint8_t {
   Column,
   Row,
};

// A widget's ID: its label hashed with the ID stack. 0 is no widget.
using UiId = uint64_t;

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

struct UiButtonStyle {
   // The label's style. Its alignment places the label within the button.
   UiTextStyle text = {.align = TextAlign::Center};
   Color background = {0.02f, 0.02f, 0.03f, 0.8f};
   Color hoveredBackground = {0.08f, 0.08f, 0.1f, 0.9f};
   Color pressedBackground = {0.2f, 0.2f, 0.25f, 0.95f};
   // The ring drawn around the focused button while the keys or a gamepad are in use.
   Color focusColor = {1.0f, 0.6f, 0.05f, 1.0f};
   float focusWidth = 4.0f;
   // Between the label and the button's edges, in units.
   rtm::float2f padding = {32.0f, 14.0f};
   // The smallest the button is, in units, whatever its label.
   rtm::float2f minSize = {0.0f, 0.0f};
};

// Where the view the UI is drawn over is, in the window, for the pointer: the cursor's position
// is in window coordinates, and the game may be drawn in only part of the window (an editor's
// viewport). In the same coordinates as InputFrame::cursorPosition. A viewport with no area, or
// without hasPointer (the cursor is hidden, captured for turning a camera), gives the UI no pointer.
struct UiViewport {
   float x = 0.0f;
   float y = 0.0f;
   float width = 0.0f;
   float height = 0.0f;
   bool hasPointer = true;
};

// The input the UI reads in a frame. The World makes it from the frame's input and the UI's input
// actions (see UiInputActions.h); tests make it up.
struct UiInput {
   // In window coordinates (see UiViewport).
   rtm::float2f cursor = {0.0f, 0.0f};
   bool isPointerDown = false;
   bool isPointerPressed = false;
   bool isPointerReleased = false;
   // The navigation direction, +x right and +y up, as a stick reads.
   rtm::float2f navigate = {0.0f, 0.0f};
   bool isSubmitDown = false;
   bool isSubmitPressed = false;
   bool isCancelPressed = false;
};

class UiContext {
public:
   static constexpr float DefaultReferenceHeight = 1080.0f;
   // How far navigation must be pushed to count, and how long a held direction waits before it
   // repeats, and then between repeats, in seconds.
   static constexpr float NavigateThreshold = 0.5f;
   static constexpr float NavigateRepeatDelay = 0.4f;
   static constexpr float NavigateRepeatInterval = 0.12f;

   explicit UiContext(AssetManager& assets);

   UiContext(const UiContext&) = delete;
   UiContext& operator=(const UiContext&) = delete;
   UiContext(UiContext&&) = delete;
   UiContext& operator=(UiContext&&) = delete;

   // The view the UI is drawn over, in pixels, as of the next BeginFrame. The host sets it from
   // where it draws the game: the window, or an editor's viewport. A view with no area draws
   // nothing.
   void SetViewSize(float width, float height);
   // Where the view is in the window, for the pointer, as of the next BeginFrame. The host sets it
   // with the view's size.
   void SetViewport(const UiViewport& viewport);
   // How many units tall the view is (see "Units and anchors" above).
   void SetReferenceHeight(float height);
   float GetReferenceHeight() const;

   // Starts a frame: clears the draw list, takes up the view size and viewport, and reads input.
   // deltaTime is the frame's real length, for repeating navigation.
   void BeginFrame(const UiInput& input = {}, float deltaTime = 0.0f);
   // Ends a frame: moves the focus for navigation, and drops the state of widgets that were not
   // called. Stacks and IDs left pushed are reported and popped.
   void EndFrame();
   // Clears the draw list and every widget's state, for when the game stops.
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

   // A button labelled label (up to any "##"), sized to its label and padding. Returns whether it
   // was clicked this frame. With isDefaultFocus, it takes the focus if nothing has it, so that a
   // gamepad player has something focused when a menu opens.
   bool Button(std::string_view label, UiAnchor anchor, rtm::float2f offset, const UiButtonStyle& style = {}, bool isDefaultFocus = false);

   // Starts a layout stack (see "Layout stacks" above), placed by anchor and offset unless it is
   // inside another. size is a column's width or a row's height, which buttons are stretched to;
   // 0 to fit what is in it. spacing is the gap between elements, in units.
   void BeginLayout(UiLayoutDirection direction, UiAnchor anchor, rtm::float2f offset, float size = 0.0f, float spacing = 0.0f);
   void EndLayout();

   // Pushes id onto the ID stack, so that the widgets called until PopId have IDs of their own.
   void PushId(std::string_view id);
   void PopId();
   // The ID a widget labelled label would have here.
   UiId GetId(std::string_view label) const;

   // Gives the widget labelled label (here, in the ID stack) the focus, if nothing has it.
   void SetFocusIfNone(std::string_view label);

   // Whether the UI is using the input: the pointer is over a widget, a widget is held, or a widget
   // has the focus. Gameplay checks it to ignore input meant for the UI. A query rather than a
   // filter: only gameplay knows what to ignore.
   bool WantsInput() const;
   // Whether Cancel was pressed this frame, for a menu to go back or close.
   bool IsCancelPressed() const;

   // Whether the game wants the cursor shown, for a menu: the host shows it, and lets it move
   // freely, rather than capturing it. Hidden by default. Clear hides it again.
   void SetCursorVisible(bool isVisible);
   bool IsCursorVisible() const;

   UiId GetHotId() const;
   UiId GetActiveId() const;
   UiId GetFocusedId() const;

   const UiDrawList& GetDrawList() const;

   // Forgets the loaded copies of these assets, for when they have been compiled again: text in a
   // forgotten font is drawn again once it has reloaded.
   void InvalidateAssets(std::span<const AssetId> ids);

private:
   enum class NavigateDirection : uint8_t {
      None,
      Left,
      Right,
      Up,
      Down,
   };

   struct Layout {
      UiId id = 0;
      UiLayoutDirection direction = UiLayoutDirection::Column;
      // The top left corner, in units.
      rtm::float2f origin = {0.0f, 0.0f};
      float crossSize = 0.0f;
      float spacing = 0.0f;
      // How far the elements so far reach along the stack, and across it.
      float mainExtent = 0.0f;
      float crossExtent = 0.0f;
      uint32_t count = 0;
   };

   struct Focusable {
      UiId id = 0;
      // Top left and bottom right, in units.
      rtm::float2f min = {0.0f, 0.0f};
      rtm::float2f max = {0.0f, 0.0f};
   };

   // The font, or null while it loads or if it failed to.
   const Font* FindFont(AssetId id);
   // Draws laid-out text with its block's top left corner at corner, in units.
   void DrawTextBlock(AssetId fontId, const Font& font, const TextLayout& layout, rtm::float2f corner, const UiTextStyle& style);
   // The top left corner, in units, of an element of size units placed at anchor and offset, or by
   // the layout stack it is in.
   rtm::float2f Place(UiAnchor anchor, rtm::float2f offset, rtm::float2f size);
   rtm::float2f PlaceOnScreen(UiAnchor anchor, rtm::float2f offset, rtm::float2f size) const;
   // Where the next element of the innermost stack goes, and taking that place for one of size.
   rtm::float2f PeekInLayout(const Layout& layout) const;
   rtm::float2f PlaceInLayout(Layout& layout, rtm::float2f size);
   // The width elements in the innermost stack stretch to, or 0.
   float GetStretchWidth() const;
   // Whether the pointer is over a rectangle, in units, and remembers it as the widget on top.
   bool IsHovered(UiId id, rtm::float2f min, rtm::float2f max);
   void AddRectUnits(rtm::float2f min, rtm::float2f max, const Color& color);
   void MoveFocus();

   AssetManager& m_Assets;
   float m_ReferenceHeight = DefaultReferenceHeight;
   float m_PendingWidth = 0.0f;
   float m_PendingHeight = 0.0f;
   UiViewport m_PendingViewport;
   float m_ViewWidth = 0.0f;
   float m_ViewHeight = 0.0f;
   UiViewport m_Viewport;
   UiDrawList m_DrawList;
   std::unordered_map<AssetId, AssetHandle<FontAsset>> m_Fonts;
   std::unordered_set<AssetId> m_ReportedFonts;

   // This frame's input, with the pointer in units.
   UiInput m_Input;
   bool m_HasPointer = false;
   rtm::float2f m_Pointer = {0.0f, 0.0f};
   rtm::float2f m_LastCursor = {0.0f, 0.0f};
   // Whether the pointer was used more recently than navigation (see "Focus navigation" above).
   bool m_IsUsingPointer = false;
   // Whether Submit may click this frame: the focus ring was showing when it was pressed.
   bool m_IsSubmitAccepted = false;

   UiId m_Hot = 0;
   UiId m_NextHot = 0;
   UiId m_Active = 0;
   bool m_IsActiveSeen = false;
   UiId m_Focused = 0;
   std::vector<Focusable> m_Focusables;

   NavigateDirection m_Navigate = NavigateDirection::None;
   NavigateDirection m_HeldDirection = NavigateDirection::None;
   float m_RepeatTimer = 0.0f;

   std::vector<UiId> m_IdStack;
   std::vector<Layout> m_Layouts;
   uint32_t m_LayoutCount = 0;
   // Each stack's size, from the last frame it was called in (see "Layout stacks" above).
   std::unordered_map<UiId, rtm::float2f> m_LayoutSizes;
   std::unordered_set<UiId> m_SeenLayouts;

   bool m_IsCursorVisible = false;
};

}
