#include "Pikzel/UI/UiContext.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/UI/DefaultFont.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Pikzel {

namespace {

// FNV-1a, 64-bit: simple, and good enough to keep the IDs of a screen's few dozen widgets apart.
constexpr uint64_t FnvOffsetBasis = 14695981039346656037ull;
constexpr uint64_t FnvPrime = 1099511628211ull;


UiId
HashBytes(UiId seed, const unsigned char* bytes, const size_t count) {
   for (size_t i = 0; i < count; ++i) {
      seed ^= bytes[i];
      seed *= FnvPrime;
   }
   // 0 means no widget.
   return seed == 0 ? 1 : seed;
}


UiId
HashString(const UiId seed, const std::string_view text) {
   return HashBytes(seed, reinterpret_cast<const unsigned char*>(text.data()), text.size());
}


UiId
HashIndex(const UiId seed, const uint32_t index) {
   // A separator no label can start with, so that the stacks' IDs cannot collide with a widget's.
   const unsigned char bytes[] = {0xFF, static_cast<unsigned char>(index), static_cast<unsigned char>(index >> 8), static_cast<unsigned char>(index >> 16), static_cast<unsigned char>(index >> 24)};
   return HashBytes(seed, bytes, sizeof(bytes));
}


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


float
GetAlignFraction(const TextAlign align) {
   switch (align) {
      case TextAlign::Left:
         return 0.0f;
      case TextAlign::Center:
         return 0.5f;
      case TextAlign::Right:
         return 1.0f;
   }
   return 0.0f;
}


TextLayoutSettings
GetLayoutSettings(const UiTextStyle& style) {
   return {.size = style.size, .maxWidth = style.maxWidth, .align = style.align};
}


rtm::float2f
GetCenter(const rtm::float2f min, const rtm::float2f max) {
   return {0.5f * (min.x + max.x), 0.5f * (min.y + max.y)};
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
UiContext::SetViewport(const UiViewport& viewport) {
   m_PendingViewport = viewport;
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
UiContext::BeginFrame(const UiInput& input, const float deltaTime) {
   m_ViewWidth = m_PendingWidth;
   m_ViewHeight = m_PendingHeight;
   m_Viewport = m_PendingViewport;
   m_DrawList.Clear();
   m_Input = input;

   // The pointer, from window coordinates into units.
   const bool hadPointer = m_HasPointer;
   m_HasPointer = m_Viewport.hasPointer && m_Viewport.width > 0.0f && m_Viewport.height > 0.0f && GetScale() > 0.0f;
   if (m_HasPointer) {
      const rtm::float2f screen = GetScreenSize();
      m_Pointer = {(input.cursor.x - m_Viewport.x) / m_Viewport.width * screen.x, (input.cursor.y - m_Viewport.y) / m_Viewport.height * screen.y};
      const bool hasMoved = hadPointer && (input.cursor.x != m_LastCursor.x || input.cursor.y != m_LastCursor.y);
      if (hasMoved || input.isPointerPressed) {
         m_IsUsingPointer = true;
      }
   } else {
      // With no pointer, only the keys and gamepads can be in use.
      m_IsUsingPointer = false;
      m_Hot = 0;
      m_Input.isPointerDown = false;
      m_Input.isPointerPressed = false;
      m_Input.isPointerReleased = false;
   }
   m_LastCursor = input.cursor;
   // A button held when the pointer went away, or released where no widget saw it, is not held.
   if (!m_Input.isPointerDown && !m_Input.isPointerReleased) {
      m_Active = 0;
   }

   // Navigation: the direction pushed furthest, once past the threshold, pressed when it is first
   // pushed and repeated while it is held.
   NavigateDirection direction = NavigateDirection::None;
   const rtm::float2f navigate = input.navigate;
   if (std::max(std::abs(navigate.x), std::abs(navigate.y)) >= NavigateThreshold) {
      if (std::abs(navigate.x) >= std::abs(navigate.y)) {
         direction = navigate.x > 0.0f ? NavigateDirection::Right : NavigateDirection::Left;
      } else {
         direction = navigate.y > 0.0f ? NavigateDirection::Up : NavigateDirection::Down;
      }
   }
   m_Navigate = NavigateDirection::None;
   if (direction == NavigateDirection::None) {
      m_HeldDirection = NavigateDirection::None;
   } else if (direction != m_HeldDirection) {
      m_HeldDirection = direction;
      m_RepeatTimer = NavigateRepeatDelay;
      m_Navigate = direction;
   } else {
      m_RepeatTimer -= std::max(deltaTime, 0.0f);
      if (m_RepeatTimer <= 0.0f) {
         m_RepeatTimer = std::max(m_RepeatTimer + NavigateRepeatInterval, 0.0f);
         m_Navigate = direction;
      }
   }
   // Submit clicks the focused widget only if its focus ring was showing. While the pointer is in
   // use the ring is hidden, and a key should not press a button that does not look selected: the
   // first press shows the ring instead, and the next one clicks.
   m_IsSubmitAccepted = !m_IsUsingPointer;
   if (m_Navigate != NavigateDirection::None || input.isSubmitPressed) {
      m_IsUsingPointer = false;
   }

   m_NextHot = 0;
   m_IsActiveSeen = false;
   m_Focusables.clear();
   m_SeenLayouts.clear();
   m_LayoutCount = 0;
}


void
UiContext::EndFrame() {
   if (!m_Layouts.empty() || !m_IdStack.empty()) {
      PKZL_CORE_LOG_ERROR("The UI's frame ended with {} layout stacks and {} IDs still pushed", m_Layouts.size(), m_IdStack.size());
      m_Layouts.clear();
      m_IdStack.clear();
   }
   m_Hot = m_HasPointer ? m_NextHot : 0;
   if (!m_IsActiveSeen) {
      m_Active = 0;
   }
   const bool isFocusedSeen = std::ranges::any_of(m_Focusables, [this](const Focusable& focusable) {
      return focusable.id == m_Focused;
   });
   if (!isFocusedSeen) {
      m_Focused = 0;
   }
   MoveFocus();
   std::erase_if(m_LayoutSizes, [this](const auto& entry) {
      return !m_SeenLayouts.contains(entry.first);
   });
}


void
UiContext::Clear() {
   m_DrawList.Clear();
   m_HasPointer = false;
   m_IsUsingPointer = false;
   m_Hot = 0;
   m_NextHot = 0;
   m_Active = 0;
   m_Focused = 0;
   m_Focusables.clear();
   m_Navigate = NavigateDirection::None;
   m_HeldDirection = NavigateDirection::None;
   m_IdStack.clear();
   m_Layouts.clear();
   m_LayoutSizes.clear();
   m_SeenLayouts.clear();
   m_IsCursorVisible = false;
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
   rtm::float2f corner;
   if (m_Layouts.empty()) {
      corner = PlaceOnScreen(anchor, offset, {layout.width, layout.height});
   } else {
      // Within a column of a given width, the block is aligned across it as its lines are.
      const float width = std::max(layout.width, GetStretchWidth());
      corner = PlaceInLayout(m_Layouts.back(), {width, layout.height});
      corner.x += (width - layout.width) * GetAlignFraction(style.align);
   }
   DrawTextBlock(fontId, *font, layout, corner, style);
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
   if (GetScale() <= 0.0f) {
      return;
   }
   const rtm::float2f corner = Place(anchor, offset, size);
   AddRectUnits(corner, {corner.x + size.x, corner.y + size.y}, color);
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


bool
UiContext::Button(const std::string_view label, const UiAnchor anchor, const rtm::float2f offset, const UiButtonStyle& style, const bool isDefaultFocus) {
   const UiId id = GetId(label);
   const std::string_view shown = label.substr(0, label.find("##"));

   // Sized to the label and padding, stretched to a column's width.
   const AssetId fontId = style.text.font == AssetId{} ? GetDefaultFontId() : style.text.font;
   const Font* font = FindFont(fontId);
   TextLayout layout;
   if (font != nullptr && !shown.empty()) {
      layout = LayoutText(*font, shown, GetLayoutSettings(style.text));
   }
   // Until the font has loaded, a button is as tall as a line would be, so that it does not jump.
   const float labelHeight = font != nullptr && !shown.empty() ? layout.height : style.text.size;
   rtm::float2f size = {std::max(layout.width + 2.0f * style.padding.x, style.minSize.x), std::max(labelHeight + 2.0f * style.padding.y, style.minSize.y)};
   size.x = std::max(size.x, GetStretchWidth());
   const rtm::float2f min = Place(anchor, offset, size);
   const rtm::float2f max = {min.x + size.x, min.y + size.y};

   m_Focusables.push_back({.id = id, .min = min, .max = max});
   if (isDefaultFocus && m_Focused == 0) {
      m_Focused = id;
   }

   // The click: pressed over the button, then released over it. A tap within one frame is both.
   const bool isHovered = IsHovered(id, min, max);
   bool isClicked = false;
   if (isHovered && m_Input.isPointerPressed) {
      m_Active = id;
      m_Focused = id;
   }
   if (m_Active == id) {
      m_IsActiveSeen = true;
      if (m_Input.isPointerReleased) {
         isClicked = isHovered;
         m_Active = 0;
      }
   }
   const bool isFocused = m_Focused == id;
   const bool showsFocus = isFocused && !m_IsUsingPointer;
   if (isFocused && m_Input.isSubmitPressed && m_IsSubmitAccepted) {
      isClicked = true;
   }

   if (GetScale() <= 0.0f) {
      return isClicked;
   }
   const bool isPressed = (m_Active == id && isHovered) || (showsFocus && m_Input.isSubmitDown);
   Color background = style.background;
   if (isPressed) {
      background = style.pressedBackground;
   } else if (isHovered || showsFocus) {
      background = style.hoveredBackground;
   }
   AddRectUnits(min, max, background);
   if (showsFocus && style.focusWidth > 0.0f) {
      const float w = style.focusWidth;
      AddRectUnits({min.x - w, min.y - w}, {max.x + w, min.y}, style.focusColor);
      AddRectUnits({min.x - w, max.y}, {max.x + w, max.y + w}, style.focusColor);
      AddRectUnits({min.x - w, min.y}, {min.x, max.y}, style.focusColor);
      AddRectUnits({max.x, min.y}, {max.x + w, max.y}, style.focusColor);
   }
   if (font != nullptr && !shown.empty()) {
      const float innerWidth = size.x - 2.0f * style.padding.x;
      const rtm::float2f corner = {min.x + style.padding.x + (innerWidth - layout.width) * GetAlignFraction(style.text.align), min.y + 0.5f * (size.y - layout.height)};
      DrawTextBlock(fontId, *font, layout, corner, style.text);
   }
   return isClicked;
}


void
UiContext::BeginLayout(const UiLayoutDirection direction, const UiAnchor anchor, const rtm::float2f offset, const float size, const float spacing) {
   const UiId id = HashIndex(m_IdStack.empty() ? FnvOffsetBasis : m_IdStack.back(), m_LayoutCount++);
   m_SeenLayouts.insert(id);
   Layout layout{
      .id = id,
      .direction = direction,
      .crossSize = std::isfinite(size) ? std::max(size, 0.0f) : 0.0f,
      .spacing = std::isfinite(spacing) ? std::max(spacing, 0.0f) : 0.0f,
   };
   if (!m_Layouts.empty()) {
      layout.origin = PeekInLayout(m_Layouts.back());
   } else {
      // Placed by the size it had last frame, or as if empty on its first.
      const auto remembered = m_LayoutSizes.find(id);
      rtm::float2f lastSize = direction == UiLayoutDirection::Column ? rtm::float2f{layout.crossSize, 0.0f} : rtm::float2f{0.0f, layout.crossSize};
      if (remembered != m_LayoutSizes.end()) {
         lastSize = remembered->second;
      }
      layout.origin = PlaceOnScreen(anchor, offset, lastSize);
   }
   m_Layouts.push_back(layout);
}


void
UiContext::EndLayout() {
   if (m_Layouts.empty()) {
      PKZL_CORE_LOG_ERROR("The UI's EndLayout was called with no layout stack begun");
      return;
   }
   const Layout layout = m_Layouts.back();
   m_Layouts.pop_back();
   const float cross = std::max(layout.crossExtent, layout.crossSize);
   const rtm::float2f size = layout.direction == UiLayoutDirection::Column ? rtm::float2f{cross, layout.mainExtent} : rtm::float2f{layout.mainExtent, cross};
   m_LayoutSizes[layout.id] = size;
   // A stack inside another takes its place there, as any element does.
   if (!m_Layouts.empty()) {
      PlaceInLayout(m_Layouts.back(), size);
   }
}


void
UiContext::PushId(const std::string_view id) {
   m_IdStack.push_back(GetId(id));
}


void
UiContext::PopId() {
   if (m_IdStack.empty()) {
      PKZL_CORE_LOG_ERROR("The UI's PopId was called with no ID pushed");
      return;
   }
   m_IdStack.pop_back();
}


UiId
UiContext::GetId(const std::string_view label) const {
   // After "###", only what follows is hashed, so the shown part can change without the widget
   // losing its state (see "Widget IDs" in UiContext.h).
   const size_t idStart = label.find("###");
   const std::string_view hashed = idStart == std::string_view::npos ? label : label.substr(idStart);
   return HashString(m_IdStack.empty() ? FnvOffsetBasis : m_IdStack.back(), hashed);
}


void
UiContext::SetFocusIfNone(const std::string_view label) {
   if (m_Focused == 0) {
      m_Focused = GetId(label);
   }
}


bool
UiContext::WantsInput() const {
   return m_Hot != 0 || m_Active != 0 || m_Focused != 0;
}


bool
UiContext::IsCancelPressed() const {
   return m_Input.isCancelPressed;
}


void
UiContext::SetCursorVisible(const bool isVisible) {
   m_IsCursorVisible = isVisible;
}


bool
UiContext::IsCursorVisible() const {
   return m_IsCursorVisible;
}


UiId
UiContext::GetHotId() const {
   return m_Hot;
}


UiId
UiContext::GetActiveId() const {
   return m_Active;
}


UiId
UiContext::GetFocusedId() const {
   return m_Focused;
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


void
UiContext::DrawTextBlock(const AssetId fontId, const Font& font, const TextLayout& layout, const rtm::float2f corner, const UiTextStyle& style) {
   const float scale = GetScale();
   // The block's corner is put on a whole pixel, so that a glyph falls on the atlas's texels the
   // same way wherever the text is, and small text does not shimmer as it moves by fractions.
   const float x = std::round(corner.x * scale);
   const float y = std::round(corner.y * scale);
   // An outline is limited by how far the font's field reaches.
   TextOutline outline = style.outline;
   outline.width = std::clamp(outline.width, 0.0f, font.distanceRange);
   m_DrawList.AddText(fontId, font, layout, x, y, scale, style.color, outline);
}


rtm::float2f
UiContext::Place(const UiAnchor anchor, const rtm::float2f offset, const rtm::float2f size) {
   return m_Layouts.empty() ? PlaceOnScreen(anchor, offset, size) : PlaceInLayout(m_Layouts.back(), size);
}


rtm::float2f
UiContext::PlaceOnScreen(const UiAnchor anchor, const rtm::float2f offset, const rtm::float2f size) const {
   const rtm::float2f fraction = GetAnchorFraction(anchor);
   const rtm::float2f screen = GetScreenSize();
   return {fraction.x * (screen.x - size.x) + offset.x, fraction.y * (screen.y - size.y) + offset.y};
}


rtm::float2f
UiContext::PeekInLayout(const Layout& layout) const {
   const float gap = layout.count > 0 ? layout.spacing : 0.0f;
   if (layout.direction == UiLayoutDirection::Column) {
      return {layout.origin.x, layout.origin.y + layout.mainExtent + gap};
   }
   return {layout.origin.x + layout.mainExtent + gap, layout.origin.y};
}


rtm::float2f
UiContext::PlaceInLayout(Layout& layout, const rtm::float2f size) {
   const rtm::float2f corner = PeekInLayout(layout);
   const float gap = layout.count > 0 ? layout.spacing : 0.0f;
   const bool isColumn = layout.direction == UiLayoutDirection::Column;
   layout.mainExtent += gap + (isColumn ? size.y : size.x);
   layout.crossExtent = std::max(layout.crossExtent, isColumn ? size.x : size.y);
   ++layout.count;
   return corner;
}


float
UiContext::GetStretchWidth() const {
   if (m_Layouts.empty() || m_Layouts.back().direction != UiLayoutDirection::Column) {
      return 0.0f;
   }
   return m_Layouts.back().crossSize;
}


bool
UiContext::IsHovered(const UiId id, const rtm::float2f min, const rtm::float2f max) {
   if (!m_HasPointer) {
      return false;
   }
   const bool isInside = m_Pointer.x >= min.x && m_Pointer.x < max.x && m_Pointer.y >= min.y && m_Pointer.y < max.y;
   if (isInside) {
      // Later widgets are drawn on top, so the last one called under the pointer is the hot one.
      m_NextHot = id;
   }
   return isInside && m_Hot == id;
}


void
UiContext::AddRectUnits(const rtm::float2f min, const rtm::float2f max, const Color& color) {
   const float scale = GetScale();
   m_DrawList.AddRect(min.x * scale, min.y * scale, max.x * scale, max.y * scale, color);
}


// Scored by the distance along the direction, plus twice the distance across it, between the
// widgets' centres. Only widgets that are some way along the direction count, so that pressing
// past the last widget in a row leaves the focus where it is.
void
UiContext::MoveFocus() {
   if (m_Navigate == NavigateDirection::None || m_Focusables.empty()) {
      return;
   }
   const auto current = std::ranges::find(m_Focusables, m_Focused, &Focusable::id);
   if (current == m_Focusables.end()) {
      m_Focused = m_Focusables.front().id;
      return;
   }
   rtm::float2f direction = {0.0f, 0.0f};
   switch (m_Navigate) {
      case NavigateDirection::Left:
         direction = {-1.0f, 0.0f};
         break;
      case NavigateDirection::Right:
         direction = {1.0f, 0.0f};
         break;
      case NavigateDirection::Up:
         direction = {0.0f, -1.0f};
         break;
      case NavigateDirection::Down:
         direction = {0.0f, 1.0f};
         break;
      case NavigateDirection::None:
         return;
   }
   const rtm::float2f from = GetCenter(current->min, current->max);
   float bestScore = std::numeric_limits<float>::max();
   UiId best = 0;
   for (const Focusable& candidate : m_Focusables) {
      if (candidate.id == m_Focused) {
         continue;
      }
      const rtm::float2f to = GetCenter(candidate.min, candidate.max);
      const float dx = to.x - from.x;
      const float dy = to.y - from.y;
      const float along = dx * direction.x + dy * direction.y;
      const float across = std::abs(dx * direction.y - dy * direction.x);
      if (along < 1.0f) {
         continue;
      }
      const float score = along + 2.0f * across;
      if (score < bestScore) {
         bestScore = score;
         best = candidate.id;
      }
   }
   if (best != 0) {
      m_Focused = best;
   }
}

}
